// Hides the console lines the user's rules name. A hidden line only loses the console: it is handed on as a line for
// the log files, and whatever printed it runs as before.
#include "sdk.hpp"

#include "plugin.hpp"
#include "rules.hpp"
#include "sink.hpp"

#include <charconv>
#include <mutex>

namespace
{
void on_file_changed(IConVar* variable, const char* old_text, float old_value, ChangeUserData_t data);

ConVar g_enabled("console_filter_enabled", "1", FCVAR_RELEASE, "Hides the console lines the filter rules name",
                 "bool");
ConVar g_keep_log("console_filter_keep_log", "1", FCVAR_RELEASE, "Writes hidden console lines to the log files",
                  "bool");
ConVar g_notice("console_filter_notice", "60", FCVAR_RELEASE,
                "Seconds between lines that say how many lines were hidden, 0 for never", "float");
ConVar g_file("console_filter_file", "platform/" SDK_USER_CFG_PATH "console_filter.txt", FCVAR_RELEASE,
              "File with the filter rules, from the game folder", on_file_changed, "string");

std::mutex g_edit; // guards g_rules_file
rules::File g_rules_file;
std::atomic<std::shared_ptr<const rules::Rules>> g_rules;

std::atomic<sink::Function> g_next{nullptr};
sink::Function* g_slot = nullptr;

std::atomic<std::uint64_t> g_hidden{0};  // since the plugin loaded
std::atomic<std::uint64_t> g_pending{0}; // since the last notice
std::atomic<std::uint64_t> g_pending_since{0};

// Lines this plugin prints name the rules, so the rules would hide them.
thread_local bool t_own = false;
thread_local bool* t_probe = nullptr;

template <class... Args> void say(void (*print)(const char*, ...), const char* format, Args... args)
{
    const bool before = t_own;
    t_own = true;
    print(format, args...);
    t_own = before;
}

// The part of the line between the time and the message, such as "Native(A):", from the SDK's own tables.
const char* source_name(eDLL_T context)
{
    const char* name = nullptr;
    if (context >= eDLL_T::SCRIPT_SERVER && context <= eDLL_T::SCRIPT_UI)
        name = s_ScriptAnsiColor[static_cast<int>(context) - static_cast<int>(eDLL_T::SCRIPT_SERVER)];
    else if (context >= eDLL_T::SERVER && context < eDLL_T::COMMON)
        name = s_DllAnsiColor[static_cast<int>(context)];
    return name ? name + s_AnsiColorTextSize : "";
}

std::string line_text(eDLL_T context, const char* format, va_list args)
{
    std::string out = source_name(context);
    va_list copy;
    va_copy(copy, args);
    const int size = std::vsnprintf(nullptr, 0, format, copy);
    va_end(copy);
    if (size <= 0)
        return out;
    const std::size_t start = out.size();
    out.resize(start + static_cast<std::size_t>(size) + 1);
    va_copy(copy, args);
    std::vsnprintf(out.data() + start, static_cast<std::size_t>(size) + 1, format, copy);
    va_end(copy);
    out.pop_back();
    return out;
}

void give_notice()
{
    const float seconds = g_notice.GetFloat();
    if (!(seconds > 0.0f) || !g_pending.load(std::memory_order_relaxed))
        return;
    const double passed = static_cast<double>(GetTickCount64() - g_pending_since.load()) / 1000.0;
    if (passed < seconds)
        return;
    if (const std::uint64_t count = g_pending.exchange(0))
        say(plugin::log, "%llu console lines hidden in %.0f seconds. console_filter_list shows the rules", count,
            passed);
}

void on_message(int type, int level, int context, const char* logger, const char* format, va_list args,
                UINT exit_code, const char* uptime)
{
    if (t_probe)
    {
        *t_probe = true;
        return;
    }
    const sink::Function next = g_next.load();
    // A line that ends the game is always shown.
    if (!t_own && plugin::active() && !exit_code && level > static_cast<int>(LogLevel_t::LEVEL_DISK_ONLY) &&
        g_enabled.GetBool())
    {
        const std::shared_ptr<const rules::Rules> rules = g_rules.load();
        if (rules && !rules->empty() && rules::hides(*rules, line_text(static_cast<eDLL_T>(context), format, args)))
        {
            g_hidden.fetch_add(1, std::memory_order_relaxed);
            if (g_pending.fetch_add(1) == 0)
                g_pending_since = GetTickCount64();
            if (g_keep_log.GetBool())
                next(type, static_cast<int>(LogLevel_t::LEVEL_DISK_ONLY), context, logger, format, args, exit_code,
                     uptime);
            give_notice();
            return;
        }
        give_notice();
    }
    next(type, level, context, logger, format, args, exit_code, uptime);
}

void print_probe(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    plugin::host().plugins->CoreMsgV(static_cast<int>(LogType_t::LOG_INFO),
                                     static_cast<int>(LogLevel_t::LEVEL_DISK_ONLY), static_cast<int>(eDLL_T::COMMON),
                                     "sdk", format, args, 0, nullptr);
    va_end(args);
}

// Whether a line sent through the SDK's plugin interface arrives here. The line itself is not printed.
bool messages_arrive()
{
    bool arrived = false;
    t_probe = &arrived;
    print_probe("%s", "");
    t_probe = nullptr;
    return arrived;
}

std::filesystem::path rules_path()
{
    std::wstring game(MAX_PATH, L'\0');
    for (;;)
    {
        const DWORD size = GetModuleFileNameW(plugin::host().game, game.data(), static_cast<DWORD>(game.size()));
        if (size < game.size())
        {
            game.resize(size);
            break;
        }
        game.resize(game.size() * 2);
    }
    const std::string_view name = g_file.GetString();
    std::filesystem::path path =
        std::filesystem::path(game).parent_path() / std::filesystem::path(std::u8string(name.begin(), name.end()));
    return path.make_preferred();
}

std::string shown(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

void use(rules::File file)
{
    g_rules_file = std::move(file);
    g_rules = std::make_shared<const rules::Rules>(g_rules_file.rules());
}

bool read(rules::File& file)
{
    std::string error;
    if (!file.load(rules_path(), error))
    {
        say(plugin::warn, "%s: %s", shown(file.path()).c_str(), error.c_str());
        return false;
    }
    file.take_counts(g_rules_file);
    return true;
}

void reload()
{
    const std::lock_guard lock(g_edit);
    rules::File file;
    if (!read(file))
        return;
    for (const std::size_t line : file.problems())
        say(plugin::warn, "%s line %zu is not a rule. Write hide or keep and then the text",
            shown(file.path()).c_str(), line);
    use(std::move(file));
    say(plugin::log, "%zu rules from %s", g_rules.load()->size(), shown(g_rules_file.path()).c_str());
}

// Changes the rules file on disk first, so what the game uses is always what the file says.
template <class Change> void edit(bool by_number, Change change)
{
    const std::lock_guard lock(g_edit);
    rules::File file;
    if (!read(file))
        return;
    if (by_number && !file.same_text(g_rules_file))
    {
        use(std::move(file));
        say(plugin::warn, "The rules file was changed by hand, so the numbers may be different. It is loaded now. "
                          "Run console_filter_list and try again");
        return;
    }
    const std::string done = change(file);
    if (done.empty())
        return;
    std::string error;
    if (!file.save(error))
    {
        say(plugin::warn, "%s could not be written: %s. Nothing changed", shown(file.path()).c_str(), error.c_str());
        return;
    }
    use(std::move(file));
    say(plugin::log, "%s", done.c_str());
}

std::string described(const rules::Rule& rule)
{
    return std::string(rule.on ? "on " : "off ") + (rule.keep ? "keep " : "hide ") + rule.text;
}

void add(const CCommand& args, bool keep)
{
    const std::string text(rules::typed_text(args.ArgC() > 1 ? args.ArgS() : ""));
    if (text.empty())
    {
        say(plugin::log, "Usage: %s <text>. * stands for any text", args.Arg(0));
        return;
    }
    edit(false, [&](rules::File& file) { return "Rule set: " + described(*file.add(keep, text)); });
}

template <class Change> void with_number(const CCommand& args, Change change)
{
    const std::string_view text = rules::typed_text(args.ArgC() > 1 ? args.ArgS() : "");
    std::size_t number = 0;
    const auto [end, code] = std::from_chars(text.data(), text.data() + text.size(), number);
    if (code != std::errc{} || end != text.data() + text.size() || !number)
    {
        say(plugin::log, "Usage: %s <number>. console_filter_list shows the numbers", args.Arg(0));
        return;
    }
    edit(true, [&](rules::File& file) {
        const rules::Rules before = file.rules();
        if (number > before.size())
        {
            say(plugin::warn, "There is no rule %zu", number);
            return std::string();
        }
        return change(file, number, before[number - 1]);
    });
}

void on_hide(const CCommand& args)
{
    add(args, false);
}

void on_keep(const CCommand& args)
{
    add(args, true);
}

void on_remove(const CCommand& args)
{
    with_number(args, [](rules::File& file, std::size_t number, const rules::Rule& rule) {
        file.remove(number);
        return "Rule removed: " + described(rule);
    });
}

void on_toggle(const CCommand& args)
{
    with_number(args, [](rules::File& file, std::size_t number, const rules::Rule&) {
        return "Rule set: " + described(*file.toggle(number));
    });
}

void on_list(const CCommand&)
{
    const std::lock_guard lock(g_edit);
    const std::shared_ptr<const rules::Rules> rules = g_rules.load();
    say(plugin::log, "The filter is %s. %zu rules in %s", g_enabled.GetBool() ? "on" : "off",
        rules ? rules->size() : 0, shown(g_rules_file.path()).c_str());
    if (rules)
        for (std::size_t i = 0; i < rules->size(); ++i)
            say(plugin::log, "%zu: %s (%llu lines %s)", i + 1, described((*rules)[i]).c_str(),
                (*rules)[i].count->load(), (*rules)[i].keep ? "kept" : "hidden");
    say(plugin::log, "%llu lines hidden since the game started. %s", g_hidden.load(),
        g_keep_log.GetBool() ? "The log files have them" : "The log files do not have them");
}

void on_reload(const CCommand&)
{
    reload();
}

void on_file_changed(IConVar*, const char*, float, ChangeUserData_t)
{
    // Before the plugin runs, the load reads the file.
    if (g_slot)
        reload();
}

ConCommand g_hide_command("console_filter_hide", on_hide, "Hides console lines that contain this text", FCVAR_RELEASE);
ConCommand g_keep_command("console_filter_keep", on_keep,
                          "Shows console lines that contain this text even when another rule hides them",
                          FCVAR_RELEASE);
ConCommand g_remove_command("console_filter_remove", on_remove, "Removes the filter rule with this number",
                            FCVAR_RELEASE);
ConCommand g_toggle_command("console_filter_toggle", on_toggle, "Turns the filter rule with this number on or off",
                            FCVAR_RELEASE);
ConCommand g_list_command("console_filter_list", on_list, "Shows the filter rules and how many lines each one hid",
                          FCVAR_RELEASE);
ConCommand g_reload_command("console_filter_reload", on_reload, "Reads the rules file again", FCVAR_RELEASE);
} // namespace

bool filter_load()
{
    if (!g_slot)
    {
        std::string reason;
        void* const* const functions = *reinterpret_cast<void* const* const*>(plugin::host().plugins);
        // CoreMsgV is the second function of VPluginSystem002, see plugin.hpp.
        sink::Function* const slot = sink::find(plugin::host().sdk, functions[1], reason);
        if (!slot)
        {
            plugin::warn("Nothing is filtered: %s", reason.c_str());
            return false;
        }
        const sink::Function next = *slot;
        g_next = next;
        InterlockedExchangePointer(reinterpret_cast<void* volatile*>(slot), reinterpret_cast<void*>(&on_message));
        if (!messages_arrive())
        {
            InterlockedCompareExchangePointer(reinterpret_cast<void* volatile*>(slot), reinterpret_cast<void*>(next),
                                              reinterpret_cast<void*>(&on_message));
            plugin::keep_loaded();
            plugin::warn("Nothing is filtered: a test line did not arrive");
            return false;
        }
        g_slot = slot;
    }
    reload();
    return true;
}

void filter_unload()
{
    // A line can be on its way through this DLL on another thread, so the code has to stay.
    plugin::keep_loaded();
    // When another plugin stands in front now, taking this one out would cut that plugin off. It then only passes
    // lines on, and a later load uses it again.
    if (InterlockedCompareExchangePointer(reinterpret_cast<void* volatile*>(g_slot),
                                          reinterpret_cast<void*>(g_next.load()),
                                          reinterpret_cast<void*>(&on_message)) == reinterpret_cast<void*>(&on_message))
        g_slot = nullptr;
}
