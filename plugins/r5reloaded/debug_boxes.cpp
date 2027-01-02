// CreateBox and ClearBoxes for the server's and the client's scripts, and the console commands createbox and clearboxes, as R5
// Valkyrie's SDK has them (game/shared/vscript_debug_overlay_shared.cpp, common/callback.cpp). The boxes are the engine's own debug
// overlays, so they show under the same conditions as every other one (enable_debug_overlays).
#include "fixes.hpp"
#include "sdk_link.hpp"

#include <array>
#include <cmath>
#include <cstdlib>

namespace
{
namespace sdk = fixes::sdk;
using Vector = std::array<float, 3>;
using Matrix = float[3][4];
constexpr float kForever = 999999999.0f;

plugin_output::Counter &boxes()
{
    static plugin_output::Counter counter("boxes_drawn");
    return counter;
}

void **overlay() // IVDebugOverlay
{
    return static_cast<void **>(sdk::interface_of("VDebugOverlay004"));
}

void draw(const Vector &origin, const Vector &angles, const Vector &mins, const Vector &maxs, const std::array<int, 4> &color, bool through)
{
    constexpr float degree = 3.14159265358979323846f / 180.0f;
    const float sp = std::sin(angles[0] * degree), cp = std::cos(angles[0] * degree), sy = std::sin(angles[1] * degree),
                cy = std::cos(angles[1] * degree), sr = std::sin(angles[2] * degree), cr = std::cos(angles[2] * degree);
    const Matrix matrix = {{cp * cy, sr * sp * cy - cr * sy, cr * sp * cy + sr * sy, origin[0]},
                           {cp * sy, sr * sp * sy + cr * cy, cr * sp * sy - sr * cy, origin[1]},
                           {-sp, sr * cp, cr * cp, origin[2]}};
    using Box = void(void *overlay, const Matrix &matrix, const Vector &mins, const Vector &maxs, int r, int g, int b, int a, bool no_depth_test, float duration);
    auto *to = overlay();
    reinterpret_cast<Box *>((*reinterpret_cast<void ***>(to))[1])(to, matrix, mins, maxs, color[0], color[1], color[2], color[3], through, kForever);
    boxes().hit();
}

void clear()
{
    auto *to = overlay();
    reinterpret_cast<void (*)(void *)>((*reinterpret_cast<void ***>(to))[19])(to); // ClearAllOverlays
}

template <sdk::Scripts where> int create_box(void *stack)
{
    try
    {
        auto &scripts = sdk::scripts();
        std::array<Vector, 5> value{};
        for (long i = 0; i < 5; ++i)
        {
            const float *read = nullptr;
            scripts.StackGetVector(stack, i + 2, &read);
            if (!read)
                return sdk::error(where, stack, "CreateBox needs 5 vectors and the alpha");
            value[i] = {read[0], read[1], read[2]};
        }
        float alpha = 0;
        scripts.StackGetFloat(stack, 7, &alpha);
        const auto &color = value[4];
        draw(value[0], value[1], value[2], value[3], {int(color[0]), int(color[1]), int(color[2]), int(alpha)}, false);
        return sdk::kNothing;
    }
    catch (const std::exception &error)
    {
        return sdk::error(where, stack, error.what());
    }
}

template <sdk::Scripts where> int clear_boxes(void *stack)
{
    try
    {
        clear();
        return sdk::kNothing;
    }
    catch (const std::exception &error)
    {
        return sdk::error(where, stack, error.what());
    }
}

struct Arguments // CCommand
{
    std::int32_t queued, count;
    std::int64_t first_size;
    char line[512], words[512];
    const char *word[64];
};
static_assert(offsetof(Arguments, word) == 0x410);

void box_command(const Arguments &arguments)
{
    if (arguments.count < 13)
    {
        plugin_output::log("Usage 'box': origin(x y z) rotation(p y r) mins(x y z) maxs(x y z) [r g b a]");
        return;
    }
    std::array<Vector, 4> value{};
    for (int i = 0; i < 12; ++i)
        value[i / 3][i % 3] = static_cast<float>(std::atof(arguments.word[i + 1]));
    std::array<int, 4> color{255, 255, 0, 100};
    if (arguments.count >= 17)
        for (int i = 0; i < 4; ++i)
            color[i] = std::atoi(arguments.word[i + 13]);
    try
    {
        draw(value[0], value[1], value[2], value[3], color, true);
    }
    catch (const std::exception &error)
    {
        plugin_output::warn("createbox: %s", error.what());
    }
}

void clear_command(const Arguments &)
{
    try
    {
        clear();
        plugin_output::log("Cleared all boxes and debug overlays");
    }
    catch (const std::exception &error)
    {
        plugin_output::warn("clearboxes: %s", error.what());
    }
}

struct Command // ConCommand
{
    void *functions;
    Command *next;
    bool registered;
    const char *name, *help, *usage, *custom_usage;
    std::int32_t flags;
    void *finish, *supplemental;
    void (*call)(const Arguments &);
    void *completion;
    std::uint8_t kind; // 1 completes its arguments, 2 the callback gets the arguments, 4 the callback is an object
};
static_assert(sizeof(Command) == 0x68 && offsetof(Command, flags) == 0x38 && offsetof(Command, call) == 0x50);
std::array<Command, 2> commands{};

void *console(std::size_t slot, void *argument) // ICvar
{
    auto *list = sdk::interface_of("VEngineCvar007");
    return reinterpret_cast<void *(*)(void *, void *)>((*static_cast<void ***>(list))[slot])(list, argument);
}
constexpr std::size_t kRegister = 9, kUnregister = 10, kFind = 14;

fixes::Result set(const fixes::Game &)
{
    // "Clear all debug overlays and boxes" is the help text of ClearBoxes.
    if (const auto owner = fixes::module_with("Clear all debug overlays and boxes"); !owner.empty())
        return {fixes::Outcome::notNeeded, owner + " has them"};
    const auto add = [](sdk::Scripts where, sdk::Native *create, sdk::Native *clear_all, const char *create_name, const char *clear_name) {
        sdk::add(where, {"CreateBox", create_name, "Create a permanent box for map making", "void",
                         "vector origin, vector angles, vector mins, vector maxs, vector color, float alpha", create});
        sdk::add(where, {"ClearBoxes", clear_name, "Clear all debug overlays and boxes", "void", "", clear_all});
    };
    add(sdk::Scripts::server, create_box<sdk::Scripts::server>, clear_boxes<sdk::Scripts::server>, "Server_Script_CreateBox", "Server_Script_ClearBoxes");
    if (!sdk::draws())
        return {fixes::Outcome::set, "CreateBox and ClearBoxes for the server's scripts; a dedicated server draws nothing and has no commands for it"};
    add(sdk::Scripts::client, create_box<sdk::Scripts::client>, clear_boxes<sdk::Scripts::client>, "Client_Script_CreateBox", "Client_Script_ClearBoxes");
    // Any command of the engine has the functions and the empty callbacks that a new one starts with.
    const auto *model = static_cast<const Command *>(console(kFind, const_cast<char *>("echo")));
    if (!model)
        throw std::runtime_error("the script functions are there, but no commands: the game has no command to copy");
    commands = {*model, *model};
    const auto fill = [](Command &command, const char *name, const char *help, void (*call)(const Arguments &)) {
        command.next = nullptr;
        command.registered = false;
        command.name = name;
        command.help = help;
        command.flags = 1 << 19 | 1 << 2; // FCVAR_RELEASE | FCVAR_GAMEDLL
        command.call = call;
        command.kind = 2;
        console(kRegister, &command);
        if (console(kFind, const_cast<char *>(name)) != &command)
            throw std::runtime_error(std::string("the game did not take the command ") + name);
    };
    fill(commands[0], "createbox", "Draw a permanent solid box for map making", box_command);
    fill(commands[1], "clearboxes", "Clear all boxes and debug overlays", clear_command);
    return {fixes::Outcome::set, "CreateBox and ClearBoxes for the server's and the client's scripts, the commands createbox and clearboxes"};
}

void remove()
{
    for (auto &command : commands)
        if (command.registered)
            console(kUnregister, &command);
}
}

const fixes::Fix fixes::debugBoxes{"debug_boxes", set, remove};
