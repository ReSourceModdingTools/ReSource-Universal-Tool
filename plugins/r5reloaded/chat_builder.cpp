// Chat lines that a mod builds itself, as R5 Valkyrie's SDK has them: BroadcastChatBuilder and the player's ChatBuilder and
// ChatBuilderRainbow on the server (game/server/vscript_server.cpp), and the reading of the commands on the client
// (game/client/hud_basechat.cpp). They travel in the SDK's own message svc_SystemSayText behind a mark, the same on both games.
#include "fixes.hpp"
#include "sdk_link.hpp"

#include <algorithm>
#include <cstdio>

namespace
{
namespace sdk = fixes::sdk;
constexpr char kMark[] = "~~~CB~~~";

struct Message // SVC_SystemSayText
{
    void **functions = nullptr;
    std::int32_t group = 2; // NoReplay
    bool reliable = true;
    void *channel = nullptr, *handler = nullptr;
    char prefix[32] = {}, text[128] = {};
    bool admin = true;
};
static_assert(offsetof(Message, prefix) == 0x20 && offsetof(Message, admin) == 0xc0);

void **message_functions = nullptr;
unsigned char *server = nullptr, *first_client = nullptr;
std::int32_t client_size = 0;
using Send = bool(void *client, Message *message, bool local, bool force_reliable, bool voice);
using Broadcast = void(void *server, Message *message, bool only_active, bool reliable);
using Entity = bool(void *stack, unsigned char **entity);
Send *send = nullptr;
Broadcast *broadcast = nullptr;
Entity *entity_of = nullptr;

Message message(const char *commands)
{
    Message made;
    made.functions = message_functions;
    if (std::snprintf(made.text, sizeof(made.text), "%s%s", kMark, commands) >= static_cast<int>(sizeof(made.text)))
        plugin_output::event("chat_builder_cut", {{"room", sizeof(made.text) - sizeof(kMark)}, {"length", std::strlen(commands)}},
                             "the message has no room for all commands, the end is missing");
    return made;
}

int failed(void *stack, const char *text)
{
    return sdk::error(sdk::Scripts::server, stack, text);
}

int to_all(void *stack)
{
    const char *commands = nullptr;
    sdk::scripts().StackGetString(stack, 2, &commands);
    if (!commands || !*commands)
        return failed(stack, "Null commands string");
    auto made = message(commands);
    broadcast(server, &made, true, false);
    return sdk::kNothing;
}

int to_player(void *stack, unsigned char *player, const char *commands)
{
    const auto number = fixes::read<std::uint16_t>(player + 0x58); // CBaseEntity::m_Network.m_edict
    if (number == 0 || number == 0xffff)
        return sdk::kError;
    auto made = message(commands);
    sdk::scripts().StackPushBool(stack, send(first_client + std::ptrdiff_t(client_size) * (number - 1), &made, false, false, false));
    return sdk::kValue;
}

int build(void *stack)
{
    unsigned char *player = nullptr;
    if (!entity_of(stack, &player) || !player)
        return sdk::kError;
    const char *commands = nullptr;
    sdk::scripts().StackGetString(stack, 2, &commands);
    return commands && *commands ? to_player(stack, player, commands) : failed(stack, "Null commands string");
}

int rainbow(void *stack)
{
    unsigned char *player = nullptr;
    if (!entity_of(stack, &player) || !player)
        return sdk::kError;
    const char *text = nullptr;
    float duration = 5, fade = 1;
    sdk::scripts().StackGetString(stack, 2, &text);
    sdk::scripts().StackGetFloat(stack, 3, &duration);
    sdk::scripts().StackGetFloat(stack, 4, &fade);
    if (!text || !*text)
        return failed(stack, "Null text string");
    char commands[512];
    const int length = std::snprintf(commands, sizeof(commands), "N|F|%.1f,%.1f|R|%s|", duration, fade, text);
    if (length < 0 || length >= static_cast<int>(sizeof(commands)))
        return failed(stack, "Command buffer overflow - text too long");
    return to_player(stack, player, commands);
}

// The player's functions: the game lists them once, before the plugins start, and makes each script machine from that list.
struct List
{
    npci::NativeBinding *rows;
    std::int64_t room, grow;
    std::int32_t count;
};
struct Class // ScriptClassDescriptor_t
{
    const char *script_name, *name, *about;
    Class *base;
    List by_number, by_text; // how the types are given
};
static_assert(offsetof(Class, by_text) == 0x40);
using Register = void();
Class *player_class = nullptr;
std::int32_t listed = 0, own = 0; // the length of the list with the plugin's rows, and how many they are
int (*add_row)(List *list) = nullptr;

void player_functions()
{
    auto &list = player_class->by_text;
    const auto has = [&](const char *name) {
        return std::any_of(list.rows, list.rows + list.count, [&](const auto &row) { return row.script_name && !std::strcmp(row.script_name, name); });
    };
    const sdk::Function functions[] = {
        {"ChatBuilder", "ScriptChatBuilder",
         "Advanced chat builder API. Send commands as: 'N|' (newline), 'T|text|' (text), 'C|r,g,b|' (color), 'F|dur,fade|' (fade). Example: 'N|F|5,1|C|255,0,0|T|Red text!|'",
         "bool", "string commands", build},
        {"ChatBuilderRainbow", "ScriptChatBuilderRainbow",
         "Sends a rainbow-colored message (cycles through colors per character). Keep text SHORT (under 20 chars recommended)", "bool",
         "string text, float duration, float fadeTime", rainbow}};
    for (const auto &function : functions)
    {
        if (has(function.name))
            continue;
        npci::NativeBinding row;
        row.script_name = function.name;
        row.native_name = function.native;
        row.help = function.help;
        row.returns = function.returns;
        row.parameters = function.parameters;
        row.return_type = 0;
        row.function = reinterpret_cast<void *>(function.call);
        const auto at = add_row(&list);
        std::memcpy(static_cast<void *>(list.rows + at), &row, sizeof(row));
        listed = list.count;
        ++own;
        plugin_output::line("script_functions", {{"scripts", "server"}, {"class", player_class->script_name}, {"added", function.name}});
    }
}

// The client's side.
void *const *chat = nullptr; // CBaseHudChat
const unsigned char *shown = nullptr, *faded = nullptr;
using Process = bool(Message *message);
Process *process = nullptr;

float number(const unsigned char *variable) // ConVar: the value of its parent
{
    return fixes::read<float>(fixes::read<const unsigned char *>(variable + 0x48) + 0x68);
}

class History // the RichText of the chat
{
public:
    explicit History(unsigned char *from)
        : panel_(fixes::read<void *>(from + 0x328)), plain_(fixes::read<std::uint32_t>(from + 0x308))
    {
    }
    explicit operator bool() const { return panel_ != nullptr; }
    void letter(wchar_t value) { call(250, value); }
    void text(const char *value) { call(252, value); }
    void color(std::uint32_t value) { call(268, value); }
    void fade(float sustain, float length) { call(270, sustain, length); }
    void standard()
    {
        color(plain_);
        fade(number(shown), number(faded));
    }

private:
    template <class... Arguments> void call(std::size_t slot, Arguments... arguments)
    {
        reinterpret_cast<void (*)(void *, Arguments...)>((*static_cast<void ***>(panel_))[slot])(panel_, arguments...);
    }
    void *panel_;
    std::uint32_t plain_;
};

std::uint32_t color(int r, int g, int b)
{
    const auto part = [](int value) { return static_cast<std::uint32_t>(std::clamp(value, 0, 255)); };
    return part(r) | part(g) << 8 | part(b) << 16 | 0xff000000u;
}

int write(History &history, std::string_view commands)
{
    static const std::uint32_t colors[] = {color(255, 0, 0), color(255, 127, 0), color(255, 255, 0), color(0, 255, 0),
                                           color(0, 0, 255), color(75, 0, 130),  color(148, 0, 211)};
    int done = 0;
    bool first = true, fresh = false; // fresh: a new line that has no color and fade of its own yet
    while (true)
    {
        commands.remove_prefix((std::min)(commands.find_first_not_of(" \t"), commands.size()));
        if (commands.size() < 2 || commands[1] != '|')
            return done;
        const char command = commands[0];
        commands.remove_prefix(2);
        ++done;
        if (command == 'N') // the only one without a part behind it
        {
            if (first)
                history.standard(); // closes what stands before, so that the new line does not inherit its fade
            first = false;
            history.letter(L'\n');
            fresh = true;
            continue;
        }
        const auto end = (std::min)(commands.find('|'), commands.size());
        const std::string part(commands.substr(0, end));
        commands.remove_prefix((std::min)(end + 1, commands.size()));
        if (command == 'T' || command == 'R')
        {
            if (fresh)
                history.standard();
            fresh = false;
            if (command == 'T')
                history.text(part.c_str());
            else
                for (std::size_t i = 0; i < part.size() && i < 50; ++i)
                {
                    history.color(colors[i % std::size(colors)]);
                    history.text(std::string(1, part[i]).c_str());
                }
        }
        else if (command == 'C')
        {
            int r = 255, g = 255, b = 255;
            std::sscanf(part.c_str(), "%d,%d,%d", &r, &g, &b);
            history.color(color(r, g, b));
            fresh = false;
        }
        else if (command == 'F')
        {
            float duration = 5, fade = 1;
            std::sscanf(part.c_str(), "%f,%f", &duration, &fade);
            if (fresh)
                history.color(fixes::read<std::uint32_t>(static_cast<unsigned char *>(*chat) + 0x308));
            fresh = false;
            history.fade(duration, (std::max)(fade, 0.1f));
        }
    }
}

bool received(Message *message)
{
    constexpr std::size_t mark = sizeof(kMark) - 1;
    const std::string_view text(message->text, strnlen(message->text, sizeof(message->text)));
    if (!text.starts_with(kMark))
        return process(message);
    if (*chat)
        if (History history(static_cast<unsigned char *>(*chat)); history)
        {
            const int done = write(history, text.substr(mark));
            plugin_output::event("chat_builder", {{"commands", done}, {"text", text.substr(mark)}});
        }
    return true;
}

fixes::Result set(const fixes::Game &game)
{
    if (const auto owner = fixes::module_with("ScriptChatBuilderRainbow"); !owner.empty())
        return {fixes::Outcome::notNeeded, owner + " has it"};
    message_functions = sdk::class_functions(sdk::module(), ".?AVSVC_SystemSayText@@");
    // The SDK's own patterns, engine/client/client.h, engine/server/server.h and vscript/languages/squirrel_re/include/squirrel.h.
    send = reinterpret_cast<Send *>(game.find("CClient::SendNetMsgEx", "40 53 55 56 57 41 56 48 83 EC 40 48 8B 05 ?? ?? ?? ??"));
    broadcast = reinterpret_cast<Broadcast *>(game.find("CServer::BroadcastMessage", "4C 8B DC 45 88 43 18 56"));
    entity_of = reinterpret_cast<Entity *>(game.find("sq_getentity", "48 89 5C 24 ?? 57 48 81 EC ?? ?? ?? ?? 48 8B 41 ?? 48 8B FA 48 8B D9 F7 00"));
    server = fixes::target(game.find("the server", "48 89 5C 24 ?? 57 48 83 EC 20 48 0F BF D1 48 8D 3D ?? ?? ?? ??") + 17);
    auto *count = game.find("the count of players", "8B 0D ?? ?? ?? ?? 33 C0 85 C9 7E ?? 48 8D 15 ?? ?? ?? ?? 44 8B C1 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 83 3A 02 8D 48 01 48 8D 92 ?? ?? ?? ??");
    first_client = fixes::target(count + 15) - 0x3b0; // the loop reads CClient::m_nSignonState
    client_size = fixes::read<std::int32_t>(count + 41);
    auto *function = game.find("the script functions of the player", "48 83 EC ?? 80 3D ?? ?? ?? ?? ?? 0F 85 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 48 89 5C 24 ?? 48 89 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? C6 05 ?? ?? ?? ?? ?? 48 89 05 ?? ?? ?? ?? 33 D2 48 8D 05 ?? ?? ?? ?? 48 89 05 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 48 89 05 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 48 89 05 ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B C8 48 8D 15 ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 63 C8 48 6B C1 68");
    player_class = reinterpret_cast<Class *>(fixes::target(function + 0x77));
    add_row = reinterpret_cast<int (*)(List *)>(fixes::target(function + 0x88));
    if (fixes::target(function + 0x83) != reinterpret_cast<unsigned char *>(&player_class->by_number))
        throw std::runtime_error("the list of the player's script functions is built differently in this game");
    if (sdk::draws())
    {
        chat = reinterpret_cast<void *const *>(fixes::target(game.find("the chat", "48 8B 1D ?? ?? ?? ?? 8B 70") + 3));
        auto *console = sdk::interface_of("VEngineCvar007");
        const auto variable = [&](const char *name) {
            const auto *found = reinterpret_cast<const unsigned char *(*)(void *, const char *)>((*static_cast<void ***>(console))[14])(console, name);
            if (!found)
                throw std::runtime_error(std::string("the game has no variable ") + name);
            return found;
        };
        shown = variable("hudchat_new_message_shown_duration");
        faded = variable("hudchat_new_message_fade_duration");
    }
    reinterpret_cast<Register *>(function)(); // makes the list when the game has not done it yet, else it does nothing
    player_functions();
    if (sdk::draws())
    {
        process = reinterpret_cast<Process *>(message_functions[3]);
        auto *at = message_functions[3];
        fixes::attach(reinterpret_cast<void **>(&process), reinterpret_cast<void *>(received));
        plugin_output::hook_set("SVC_SystemSayText::Process", at);
    }
    sdk::add(sdk::Scripts::server, {"BroadcastChatBuilder", "Server_Script_BroadcastChatBuilder",
                                    "Broadcasts a ChatBuilder message to all clients", "void", "string commands", to_all});
    return {fixes::Outcome::set, std::string("BroadcastChatBuilder and the player's ChatBuilder and ChatBuilderRainbow") +
                                     (process ? "; this game shows them" : "; a dedicated server only sends them")};
}

void remove()
{
    if (process)
        fixes::detach(reinterpret_cast<void **>(&process), reinterpret_cast<void *>(received));
    if (own && player_class->by_text.count == listed)
        player_class->by_text.count -= own;
    own = 0;
}
}

const fixes::Fix fixes::chatBuilder{"chat_builder", set, remove};
