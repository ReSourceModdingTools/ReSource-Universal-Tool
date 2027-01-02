#include "formats/settings.hpp"
#include "foundation/spawn.hpp"
#include "foundation/map_parallel.hpp"
#include "rapidjson/document.h"
#include "rapidjson/prettywriter.h"
#include <array>
#include <cmath>
#include <cstdio>
#include <optional>
#include <cstdlib>
#include <map>
#include <charconv>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace rsr
{
namespace
{
std::string_view trim(std::string_view value)
{
    const auto first = value.find_first_not_of(" \t\r");
    if (first == std::string_view::npos)
        return {};
    return value.substr(first, value.find_last_not_of(" \t\r") - first + 1);
}
unsigned number(std::string_view value, unsigned minimum, unsigned maximum)
{
    value = trim(value);
    unsigned parsed = 0;
    const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed, 10);
    if (value.empty() || result.ec != std::errc() || result.ptr != value.data() + value.size() || parsed < minimum ||
        parsed > maximum)
        throw Error("Invalid preference number: " + std::string(value));
    return parsed;
}
std::uint32_t color(std::string_view value)
{
    value = trim(value);
    if (value.starts_with('#'))
        value.remove_prefix(1);
    else if (value.starts_with("0x"))
        value.remove_prefix(2);
    std::uint32_t parsed = 0;
    const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed, 16);
    if (value.size() != 6 || result.ec != std::errc() || result.ptr != value.data() + value.size())
        throw Error("Preference color must be six RGB hexadecimal digits");
    return parsed;
}
std::array<unsigned, 5> list(std::string_view value, bool order)
{
    std::array<unsigned, 5> result{};
    for (std::size_t i = 0; i < result.size(); ++i)
    {
        const auto comma = value.find(',');
        if ((i < 4 && comma == std::string_view::npos) || (i == 4 && comma != std::string_view::npos))
            throw Error("Column preference requires exactly five values");
        result[i] = number(value.substr(0, comma), order ? 0 : 32, order ? 4 : std::numeric_limits<unsigned>::max());
        if (comma != std::string_view::npos)
            value.remove_prefix(comma + 1);
    }
    if (order)
    {
        std::set<unsigned> unique(result.begin(), result.end());
        if (unique.size() != 5)
            throw Error("Column order must be a permutation of 0..4");
    }
    return result;
}
void validate(const Preferences &p)
{
    if (p.split_permille < 150 || p.split_permille > 850 || p.text_height < 80 || p.text_height > 4000 ||
        p.window_width < 640 || p.window_height < 400 ||
        p.asset_thumbnail < 44 || p.animation_volume > 100)
        throw Error("Preference layout dimensions exceed supported bounds");
    if (p.free_roam_button > 1)
        throw Error("Invalid free-roam mouse button preference");
    if (p.theme != Theme::dark && p.theme != Theme::light && p.theme != Theme::custom)
        throw Error("Invalid preference theme");
    if (p.scene_background > 0xffffff)
        throw Error("Scene background preference exceeds RGB width");
    if (p.texture_background > 0xffffff)
        throw Error("Texture background preference exceeds RGB width");
    for (const auto &s : settings_table())
        if (const auto *choice = std::get_if<int Preferences::*>(&s.field);
            choice && (p.*(*choice) < 0 || p.*(*choice) >= s.choice_count()))
            throw Error("Invalid choice in preference " + std::string(s.key));
    for (auto width : p.column_widths)
        if (width < 32)
            throw Error("Invalid preference column width");
    std::set<unsigned> order(p.column_order.begin(), p.column_order.end());
    if (order.size() != 5 || *order.rbegin() != 4)
        throw Error("Invalid preference column order");
    for (auto value :
         {p.custom.background, p.custom.pane, p.custom.text, p.custom.editor, p.custom.editor_text, p.custom.splitter})
        if (value > 0xffffff)
            throw Error("Preference color exceeds RGB width");
    for (auto value : p.custom.types)
        if (value > 0xffffff)
            throw Error("Preference type color exceeds RGB width");
}
}
int Setting::choice_count() const
{
    int count = 0;
    for (const char *name = choices; name && *name; name += std::char_traits<char>::length(name) + 1)
        ++count;
    return count;
}
std::span<const Setting> settings_table()
{
    static constexpr Setting table[]{
        {"full_paths", "Show full asset paths in the browser", &Preferences::full_paths},
        {"rui_package_copies", "Show RUI package copies", &Preferences::rui_package_copies},
        {"status_bar", "Status bar", &Preferences::status_bar},
        {"details_table", "Asset list as a details table", &Preferences::details_table},
        {"hide_silent_events", "Hide silent events", &Preferences::hide_silent_events},
        {"asset_info", "Asset info", &Preferences::asset_info},
        {"animation_audio", "Animation audio", &Preferences::animation_audio},
        {"animation_simulation", "Simulate autolayers and IK", &Preferences::animation_simulation},
        {"texture_alpha", "Alpha", &Preferences::texture_alpha},
        {"texture_invert", "Invert alpha", &Preferences::texture_invert},
        {"texture_checker", "Checkerboard", &Preferences::texture_checker},
        {"export_scope", "Export scope", &Preferences::export_scope,
         "Automatic\0Selected assets only\0Rig + animations\0All referenced assets\0"},
        {"export_raw", "Export files unconverted", &Preferences::export_raw},
        {"texture_format", "Format", &Preferences::texture_format,
         "Native files\0DDS + metadata\0PNG + metadata\0Metadata JSON\0"},
        {"export_all_mips", "Export all texture mips", &Preferences::export_all_mips},
        {"model_format", "Output format", &Preferences::model_format,
         "Native files\0SMD only (all blends)\0CAST\0RMAX\0QC + SMD (all blends)\0QCI + SMD (rig QC "
         "included)\0Collision OBJ\0Collision STL\0"},
    };
    return table;
}
const Setting &setting(std::string_view key)
{
    for (const auto &s : settings_table())
        if (key == s.key)
            return s;
    throw Error("No setting is called " + std::string(key));
}
Palette palette_for(const Preferences &p)
{
    if (p.theme == Theme::custom)
        return p.custom;
    Palette result;
    if (p.theme == Theme::dark)
        return result;
    result.background = 0xf2f4f7;
    result.pane = 0xffffff;
    result.text = 0x202a36;
    result.editor = 0xffffff;
    result.editor_text = 0x26313d;
    result.splitter = 0x8193a6;
    result.types = {0x34465c, 0x194baa, 0x006946, 0x6e2d8c, 0x755c13, 0x8c410a, 0x962364};
    return result;
}
AssetFamily asset_family(std::string_view value)
{
    const auto type = lower(std::string(value));
    if (type == "mdl_" || type == "mdl")
        return AssetFamily::models;
    if (type == "txtr" || type == "vtf" || type == "dds")
        return AssetFamily::textures;
    if (type == "arig" || type == "aseq" || type == "rrig" || type == "rseq")
        return AssetFamily::animations;
    if (type == "matl" || type == "vmt" || type == "shdr" || type == "shds")
        return AssetFamily::materials;
    if (type == "wrap" || type == "nut" || type == "gnut")
        return AssetFamily::scripts;
    if (type == "efct" || type == "pcf")
        return AssetFamily::effects;
    return AssetFamily::other;
}
std::string friendly_asset_type(std::string_view raw_type)
{
    return asset_family(raw_type) == AssetFamily::scripts ? "VScript" : std::string(raw_type);
}
Preferences parse_preferences(std::string_view text)
{
    // No size cap: three tool paths may each reach the 32767-character Windows path limit.
    if (text.starts_with("\xef\xbb\xbf"))
        text.remove_prefix(3);
    if (text.find('\0') != std::string_view::npos)
        throw Error("Preferences contain a NUL byte");
    Preferences p;
    std::set<std::string> seen;
    std::string section;
    while (!text.empty())
    {
        const auto end = text.find('\n');
        auto line = trim(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (line.empty() || line.front() == '#' || line.front() == ';')
            continue;
        if (line.front() == '[')
        {
            if (line.back() != ']')
                throw Error("Malformed preference section");
            section = std::string(trim(line.substr(1, line.size() - 2)));
            if (section != "general" && section != "layout" && section != "columns" && section != "custom" &&
                section != "audio" && section != "wrap" && section != "tools" && section != "options")
                throw Error("Unknown preference section: " + section);
            continue;
        }
        const auto equal = line.find('=');
        if (equal == std::string_view::npos)
            throw Error("Preference line requires key=value");
        const auto key = std::string(trim(line.substr(0, equal)));
        const auto value = trim(line.substr(equal + 1));
        if (key.empty() || value.empty() || !seen.insert(section + "." + key).second)
            throw Error("Empty or duplicate preference key");
        if (section == "audio")
        {
            if (key == "codec")
                p.audio_codec = value;
            else
                throw Error("Unknown audio preference: " + key);
        }
        else if (section == "wrap")
        {
            if (key == "codec")
                p.wrap_codec = value;
            else
                throw Error("Unknown WRAP preference: " + key);
        }
        else if (section == "tools")
        {
            if (key == "porting_tool")
                p.porting_tool = value;
            else
                throw Error("Unknown tool preference: " + key);
        }
        else if (section == "general")
        {
            if (key == "version")
                number(value, 1, 1);
            else if (key == "free_roam_button")
                p.free_roam_button = number(value, 0, 1);
            else if (key == "free_roam_button_chosen")
                p.free_roam_button_chosen = number(value, 0, 1) != 0;
            else if (key == "scene_background")
                p.scene_background = color(value);
            else if (key == "texture_background")
                p.texture_background = color(value);
            else if (key == "theme")
            {
                if (value == "dark")
                    p.theme = Theme::dark;
                else if (value == "light")
                    p.theme = Theme::light;
                else if (value == "custom")
                    p.theme = Theme::custom;
                else
                    throw Error("Unknown preference theme");
            }
            else
                throw Error("Unknown general preference: " + key);
        }
        else if (section == "options")
        {
            const auto &s = setting(key);
            if (const auto *tick = std::get_if<bool Preferences::*>(&s.field))
                p.*(*tick) = number(value, 0, 1) != 0;
            else
                p.*std::get<int Preferences::*>(s.field) = int(number(value, 0, unsigned(s.choice_count() - 1)));
        }
        else if (section == "layout")
        {
            if (key == "split_permille")
                p.split_permille = number(value, 150, 850);
            else if (key == "text_height")
                p.text_height = number(value, 80, 4000);
            else if (key == "window_width")
                p.window_width = number(value, 640, std::numeric_limits<unsigned>::max());
            else if (key == "window_height")
                p.window_height = number(value, 400, std::numeric_limits<unsigned>::max());
            else if (key == "asset_thumbnail")
                p.asset_thumbnail = number(value, 44, std::numeric_limits<unsigned>::max());
            else if (key == "animation_volume")
                p.animation_volume = number(value, 0, 100);
            else
                throw Error("Unknown layout preference: " + key);
        }
        else if (section == "columns")
        {
            if (key == "widths")
                p.column_widths = list(value, false);
            else if (key == "order")
                p.column_order = list(value, true);
            else
                throw Error("Unknown column preference: " + key);
        }
        else if (section == "custom")
        {
            std::uint32_t *target = nullptr;
            if (key == "background")
                target = &p.custom.background;
            else if (key == "pane")
                target = &p.custom.pane;
            else if (key == "text")
                target = &p.custom.text;
            else if (key == "editor")
                target = &p.custom.editor;
            else if (key == "editor_text")
                target = &p.custom.editor_text;
            else if (key == "splitter")
                target = &p.custom.splitter;
            else
            {
                constexpr std::array<std::string_view, 7> keys{"type_other",      "type_models",    "type_textures",
                                                               "type_animations", "type_materials", "type_scripts",
                                                               "type_effects"};
                for (std::size_t i = 0; i < keys.size(); ++i)
                    if (key == keys[i])
                        target = &p.custom.types[i];
            }
            if (!target)
                throw Error("Unknown custom palette preference: " + key);
            *target = color(value);
        }
        else
            throw Error("Preference key is outside a named section");
    }
    if (!p.free_roam_button_chosen)
        p.free_roam_button = Preferences{}.free_roam_button; // never chosen by the user: follow the current default
    validate(p);
    return p;
}
std::string serialize_preferences(const Preferences &p)
{
    validate(p);
    std::ostringstream s;
    s << "# ReSource ReSearch original portable preferences\n[general]\nversion=1\ntheme="
      << (p.theme == Theme::dark    ? "dark"
          : p.theme == Theme::light ? "light"
                                    : "custom")
      << "\nfree_roam_button=" << p.free_roam_button
      << "\nfree_roam_button_chosen=" << (p.free_roam_button_chosen ? 1 : 0) << "\nscene_background=#" << std::hex
      << std::setw(6) << std::setfill('0') << p.scene_background << std::dec << "\ntexture_background=#" << std::hex
      << std::setw(6) << std::setfill('0') << p.texture_background << std::dec
      << "\n\n[layout]\nsplit_permille=" << p.split_permille << "\ntext_height=" << p.text_height
      << "\nwindow_width=" << p.window_width << "\nwindow_height=" << p.window_height
      << "\nasset_thumbnail=" << p.asset_thumbnail << "\nanimation_volume=" << p.animation_volume << "\n\n[columns]\nwidths=";
    for (unsigned i = 0; i < 5; ++i)
    {
        if (i)
            s << ',';
        s << p.column_widths[i];
    }
    s << "\norder=";
    for (unsigned i = 0; i < 5; ++i)
    {
        if (i)
            s << ',';
        s << p.column_order[i];
    }
    s << "\n\n[options]\n";
    for (const auto &option : settings_table())
        s << option.key << '=' << std::visit([&](auto field) { return int(p.*field); }, option.field) << '\n';
    s << "\n[custom]\n";
    const auto emit = [&](std::string_view name, std::uint32_t rgb) {
        s << name << "=#" << std::hex << std::setw(6) << std::setfill('0') << rgb << std::dec << '\n';
    };
    emit("background", p.custom.background);
    emit("pane", p.custom.pane);
    emit("text", p.custom.text);
    emit("editor", p.custom.editor);
    emit("editor_text", p.custom.editor_text);
    emit("splitter", p.custom.splitter);
    constexpr std::array<std::string_view, 7> names{"type_other",      "type_models",    "type_textures",
                                                    "type_animations", "type_materials", "type_scripts",
                                                    "type_effects"};
    for (std::size_t i = 0; i < names.size(); ++i)
        emit(names[i], p.custom.types[i]);
    if (!p.audio_codec.empty())
    {
        if (p.audio_codec.find_first_of("\r\n") != std::string::npos || p.audio_codec.size() > 32768)
            throw Error("Invalid audio codec path");
        s << "\n[audio]\ncodec=" << p.audio_codec << '\n';
    }
    if (!p.wrap_codec.empty())
    {
        if (p.wrap_codec.find_first_of("\r\n") != std::string::npos || p.wrap_codec.size() > 32768)
            throw Error("Invalid WRAP codec path");
        s << "\n[wrap]\ncodec=" << p.wrap_codec << '\n';
    }
    if (!p.porting_tool.empty())
    {
        if (p.porting_tool.find_first_of("\r\n") != std::string::npos || p.porting_tool.size() > 32768)
            throw Error("Invalid tool path");
        s << "\n[tools]\nporting_tool=" << p.porting_tool << '\n';
    }
    return s.str();
}
Preferences load_preferences(const fs::path &path)
{
    if (!fs::exists(path))
        return {};
    if (!fs::is_regular_file(path))
        throw Error("This is a folder, not a file");
    const auto bytes = read_file(path);
    return parse_preferences(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()));
}
void save_preferences(const fs::path &path, const Preferences &p)
{
    const auto text = serialize_preferences(p);
    if (path.empty() || path.filename().empty())
        throw Error("The settings have no file to be saved in.");
    if (!path.parent_path().empty())
        fs::create_directories(path.parent_path());
    auto temporary = path;
    temporary += L".partial-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                 std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count());
    if (fs::exists(temporary))
        throw Error("The settings file is being written already. Try again.");
    try
    {
        {
            std::ofstream out(temporary, std::ios::binary);
            if (!out || !out.write(text.data(), static_cast<std::streamsize>(text.size())))
                throw Error("The settings file could not be written. Check that the disk is not full and that you may write to " +
                            path_text(path.parent_path(), false));
            out.flush();
            if (!out)
                throw Error("The settings file could not be written. Check that the disk is not full.");
        }
        if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw Error("The settings file could not be replaced. Another program may be using it (Windows error " +
                        std::to_string(GetLastError()) + ")");
    }
    catch (...)
    {
        std::error_code ec;
        fs::remove(temporary, ec);
        throw;
    }
}
namespace
{
std::atomic<unsigned> published_free_roam_button{Preferences{}.free_roam_button};
std::atomic<std::uint32_t> published_scene_background{Preferences{}.scene_background};
}
unsigned free_roam_look_button()
{
    return published_free_roam_button.load(std::memory_order_relaxed);
}
void publish_free_roam_look_button(unsigned button)
{
    published_free_roam_button.store(button > 1 ? Preferences{}.free_roam_button : button, std::memory_order_relaxed);
}
std::uint32_t scene_background_color()
{
    return published_scene_background.load(std::memory_order_relaxed);
}
void publish_scene_background(std::uint32_t rgb)
{
    published_scene_background.store(rgb & 0xffffff, std::memory_order_relaxed);
}
void save_preferences_preserving_roam(const fs::path &path, Preferences &preferences)
{
    if (fs::exists(path))
    {
        const auto saved = load_preferences(path);
        preferences.free_roam_button = saved.free_roam_button;
        preferences.free_roam_button_chosen = saved.free_roam_button_chosen;
    }
    save_preferences(path, preferences);
}

namespace
{
// One immutable snapshot per process: pointers handed out by env_setting stay valid.
struct RuntimeStore
{
    std::map<std::string, double, std::less<>> numbers;
    std::map<std::string, bool, std::less<>> flags;
    std::map<std::string, std::string, std::less<>> invalid;     // key -> reason, raised on access
    std::map<std::string, std::string, std::less<>> environment; // RSR_* diagnostic switches
};
fs::path runtime_root()
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;)
    {
        const auto n = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
        if (!n)
            return {};
        if (n < path.size())
        {
            path.resize(n);
            break;
        }
        path.resize(path.size() * 2);
    }
    return fs::path(path).parent_path().parent_path(); // <root>/build/<exe>, the layout universal_worker.py HOST uses
}
std::optional<std::string> environment_utf8(const wchar_t *name)
{
    const DWORD need = GetEnvironmentVariableW(name, nullptr, 0);
    if (!need)
        return std::nullopt;
    std::wstring value(need, L'\0');
    const DWORD n = GetEnvironmentVariableW(name, value.data(), need);
    value.resize(n < need ? n : 0);
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), nullptr, 0, nullptr, nullptr);
    std::string out(std::size_t(bytes > 0 ? bytes : 0), '\0');
    if (bytes > 0)
        WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), out.data(), bytes, nullptr, nullptr);
    return out;
}
bool parse_json_file(const fs::path &path, rapidjson::Document &out)
{
    std::error_code ec;
    if (path.empty() || !fs::is_regular_file(path, ec))
        return false;
    std::ifstream in(path, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.starts_with("\xEF\xBB\xBF"))
        text.erase(0, 3);
    out.Parse(text.c_str(), text.size());
    if (out.HasParseError() || !out.IsObject())
        throw Error("The settings file is damaged: " + path_text(path, false));
    return true;
}
std::optional<std::string> switch_text(const rapidjson::Value &value)
{
    if (value.IsString())
        return std::string(value.GetString(), value.GetStringLength());
    if (value.IsBool())
        return std::string(value.GetBool() ? "1" : "0");
    if (value.IsInt64())
        return std::to_string(value.GetInt64());
    if (value.IsUint64())
        return std::to_string(value.GetUint64());
    if (value.IsNumber())
    {
        char text[64];
        std::snprintf(text, sizeof(text), "%.17g", value.GetDouble());
        return std::string(text);
    }
    return std::nullopt; // null: unset
}
// Diagnostic switches were renamed with the rsr namespace; settings files and the environment keep both spellings.
constexpr std::string_view kRenamedEnvPrefix[2] = {/*kRenamed*/ "RSE_", "RSR_"}; // legacy, current
std::string current_env_name(std::string name)
{
    if (name.starts_with(kRenamedEnvPrefix[0]))
        name.replace(0, kRenamedEnvPrefix[0].size(), kRenamedEnvPrefix[1]);
    return name;
}
std::string legacy_env_name(std::string_view name)
{
    return name.starts_with(kRenamedEnvPrefix[1])
               ? std::string(kRenamedEnvPrefix[0]) + std::string(name.substr(kRenamedEnvPrefix[1].size()))
               : std::string();
}
void apply_environment(RuntimeStore &store, const rapidjson::Value &object)
{
    if (!object.IsObject())
        return;
    for (auto it = object.MemberBegin(); it != object.MemberEnd(); ++it)
    {
        const std::string name = current_env_name(std::string(it->name.GetString(), it->name.GetStringLength()));
        if (auto text = switch_text(it->value))
            store.environment[name] = *text;
        else
            store.environment.erase(name);
    }
}
fs::path user_settings_file()
{
    const auto configured = environment_utf8(L"RUT_SETTINGS");
    return configured ? path_utf8(*configured) : rsr::workspace_root() / "universal-settings.json";
}
const RuntimeStore &runtime_store()
{
    static const RuntimeStore store = [] {
        RuntimeStore out;
        const auto root = runtime_root();
        rapidjson::Document defaults;
        if (parse_json_file(root / "foundation/profiles/universal-settings-defaults.json", defaults))
        {
            if (defaults.HasMember("settings") && defaults["settings"].IsObject())
                for (auto it = defaults["settings"].MemberBegin(); it != defaults["settings"].MemberEnd(); ++it)
                {
                    const auto &entry = it->value;
                    if (!entry.IsObject() || !entry.HasMember("default"))
                        continue;
                    if (entry["default"].IsNumber())
                        out.numbers[std::string(it->name.GetString(), it->name.GetStringLength())] =
                            entry["default"].GetDouble();
                    else if (entry["default"].IsBool())
                        out.flags[std::string(it->name.GetString(), it->name.GetStringLength())] = entry["default"].GetBool();
                }
            if (defaults.HasMember("environment"))
                apply_environment(out, defaults["environment"]);
        }
        rapidjson::Document user;
        if (parse_json_file(user_settings_file(), user))
        {
            for (auto it = user.MemberBegin(); it != user.MemberEnd(); ++it)
            {
                const std::string key(it->name.GetString(), it->name.GetStringLength());
                if (key == "environment")
                {
                    apply_environment(out, it->value);
                    continue;
                }
                if (it->value.IsBool())
                    out.flags[key] = it->value.GetBool();
                if (it->value.IsNumber())
                {
                    out.numbers[key] = it->value.GetDouble();
                    out.invalid.erase(key);
                }
                else if (it->value.IsNull())
                {
                    out.numbers.erase(key);
                    out.invalid.erase(key);
                }
                else if (out.numbers.contains(key))
                {
                    out.numbers.erase(key);
                    out.invalid[key] = "must be a number";
                }
            }
        }
        return out;
    }();
    return store;
}
}
std::optional<double> runtime_setting_number(std::string_view key)
{
    const auto &store = runtime_store();
    if (const auto bad = store.invalid.find(key); bad != store.invalid.end())
        throw Error("Setting " + std::string(key) + " " + bad->second);
    if (const auto it = store.numbers.find(key); it != store.numbers.end())
    {
        if (!std::isfinite(it->second))
            throw Error("Setting " + std::string(key) + " must be finite");
        return it->second;
    }
    return std::nullopt;
}
double runtime_setting(std::string_view key, double fallback)
{
    return runtime_setting_number(key).value_or(fallback);
}
bool save_runtime_setting(std::string_view key, double value)
{
    const auto file = user_settings_file();
    std::scoped_lock lock(user_settings_mutex);
    rapidjson::Document user;
    try
    {
        if (!parse_json_file(file, user))
            user.SetObject();
    }
    catch (const std::exception &)
    {
        return false; // a file that cannot be read is never replaced
    }
    auto &alloc = user.GetAllocator();
    rapidjson::Value name(key.data(), rapidjson::SizeType(key.size()), alloc);
    user.RemoveMember(name);
    user.AddMember(name, value, alloc);
    rapidjson::StringBuffer buffer;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
    user.Accept(writer);
    const auto part = fs::path(file).concat(L".setting-part");
    {
        std::ofstream out(part, std::ios::binary);
        out.write(buffer.GetString(), std::streamsize(buffer.GetSize()));
        if (!out)
            return false;
    }
    std::error_code ec;
    fs::rename(part, file, ec);
    return !ec;
}
bool runtime_setting_flag(std::string_view key, bool fallback)
{
    const auto &flags = runtime_store().flags;
    const auto it = flags.find(key);
    return it == flags.end() ? fallback : it->second;
}
const char *env_setting(const char *name)
{
    if (!name)
        return nullptr;
    if (const char *value = std::getenv(name))
        return value; // explicit process override
    if (const auto legacy = legacy_env_name(name); !legacy.empty())
        if (const char *value = std::getenv(legacy.c_str()))
            return value;
    const auto &store = runtime_store();
    const auto it = store.environment.find(std::string_view(name));
    return it == store.environment.end() ? nullptr : it->second.c_str();
}
unsigned long env_setting_w(const wchar_t *name, wchar_t *buffer, unsigned long size)
{
    if (!name)
        return 0;
    SetLastError(ERROR_SUCCESS);
    if (const DWORD n = GetEnvironmentVariableW(name, buffer, DWORD(size)))
        return n;
    if (GetLastError() != ERROR_ENVVAR_NOT_FOUND)
        return 0;
    const int name_bytes = WideCharToMultiByte(CP_UTF8, 0, name, -1, nullptr, 0, nullptr, nullptr);
    if (name_bytes <= 1)
        return 0;
    std::string narrow(std::size_t(name_bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, name, -1, narrow.data(), name_bytes, nullptr, nullptr);
    narrow.resize(std::size_t(name_bytes - 1));
    if (const auto legacy = legacy_env_name(narrow); !legacy.empty())
    {
        const std::wstring wide(legacy.begin(), legacy.end());
        SetLastError(ERROR_SUCCESS);
        if (const DWORD n = GetEnvironmentVariableW(wide.c_str(), buffer, DWORD(size)))
            return n;
        if (GetLastError() != ERROR_ENVVAR_NOT_FOUND)
            return 0;
    }
    const auto &store = runtime_store();
    const auto it = store.environment.find(narrow);
    if (it == store.environment.end())
    {
        SetLastError(ERROR_ENVVAR_NOT_FOUND);
        return 0;
    }
    const auto &text = it->second;
    const int chars = text.empty() ? 0 : MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    if (!buffer || size <= static_cast<unsigned long>(chars))
        return static_cast<unsigned long>(chars) + 1;
    if (chars)
        MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), buffer, chars);
    buffer[chars] = L'\0';
    return static_cast<unsigned long>(chars);
}
std::string env_setting_text(const char *name)
{
    const char *value = env_setting(name);
    return value ? std::string(value) : std::string();
}
fs::path install_root()
{
    return runtime_root();
}
namespace
{
// Every Python the installers of this PC registered, then the one on the search path.
std::vector<fs::path> installed_pythons()
{
    std::vector<fs::path> found;
    for (const auto hive : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE})
    {
        HKEY companies = nullptr;
        if (RegOpenKeyExW(hive, L"SOFTWARE\\Python", 0, KEY_READ, &companies) != ERROR_SUCCESS)
            continue;
        const auto names = [](HKEY key) {
            std::vector<std::wstring> out;
            wchar_t name[256];
            for (DWORD i = 0, size = 256; RegEnumKeyExW(key, i, name, &size, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
                 ++i, size = 256)
                out.emplace_back(name, size);
            return out;
        };
        for (const auto &company : names(companies))
        {
            HKEY versions = nullptr;
            if (RegOpenKeyExW(companies, company.c_str(), 0, KEY_READ, &versions) != ERROR_SUCCESS)
                continue;
            for (const auto &version : names(versions))
            {
                const auto key = version + L"\\InstallPath";
                DWORD bytes = 0;
                if (RegGetValueW(versions, key.c_str(), L"ExecutablePath", RRF_RT_REG_SZ, nullptr, nullptr, &bytes) !=
                    ERROR_SUCCESS)
                    continue;
                std::wstring text(bytes / sizeof(wchar_t), L'\0');
                if (RegGetValueW(versions, key.c_str(), L"ExecutablePath", RRF_RT_REG_SZ, nullptr, text.data(), &bytes) ==
                    ERROR_SUCCESS)
                    found.emplace_back(text.c_str());
            }
            RegCloseKey(versions);
        }
        RegCloseKey(companies);
    }
    std::wstring path(SearchPathW(nullptr, L"python.exe", nullptr, 0, nullptr, nullptr), L'\0');
    if (!path.empty())
    {
        path.resize(SearchPathW(nullptr, L"python.exe", nullptr, DWORD(path.size()), path.data(), nullptr));
        found.emplace_back(path);
    }
    return found;
}
}
bool python_works(const fs::path &program)
{
    std::error_code ec;
    if (!program.is_absolute() || !fs::is_regular_file(program, ec))
        return false;
    auto command = L"\"" + program.wstring() +
                   L"\" -I -c \"import sys, ctypes, sqlite3, tkinter; sys.exit(sys.version_info < (3, 12))\"";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!spawn_process(program.c_str(), command.data(), CREATE_NO_WINDOW, nullptr, si, pi))
        return false;
    {
        const rsr::map::PermitPause pause; // the core belongs to the program now
        WaitForSingleObject(pi.hProcess, INFINITE);
    }
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return !code;
}
fs::path python_program(const fs::path &chosen)
{
    if (!chosen.empty() && python_works(chosen))
        return chosen;
    // Shipped files are whole or the install is broken, so this one is not started just to look at it.
    std::error_code ec;
    if (const auto shipped = install_root() / "modules/ReAudition/audio_authoring/runtime/python.exe";
        fs::is_regular_file(shipped, ec))
        return shipped;
    for (const auto &program : installed_pythons())
        if (python_works(program))
            return program;
    return {};
}
std::string python_missing_text()
{
    return "No Python 3.12 or later was found on this PC. Choose python.exe in Settings, or run: resource_universal.exe "
           "setup --python <python.exe>";
}
fs::path workspace_root()
{
    // Everything that is not source lives beside the tool; rut_paths.WORKSPACE resolves the same folder.
    static const fs::path found = [] {
        const auto root = runtime_root();
        const auto name = root.filename().wstring() + L" Workspace";
        std::vector<fs::path> choices;
        const auto variable = [](const wchar_t *key) {
            const DWORD need = GetEnvironmentVariableW(key, nullptr, 0);
            std::wstring value(need, L'\0');
            value.resize(need ? GetEnvironmentVariableW(key, value.data(), need) : 0);
            return value;
        };
        if (auto given = variable(L"RUT_WORKSPACE"); !given.empty())
            choices.emplace_back(given);
        else
            choices.push_back(root.parent_path() / name);
        if (auto local = variable(L"LOCALAPPDATA"); !local.empty())
            choices.push_back(fs::path(local) / name);
        std::error_code ec;
        for (const auto &folder : choices)
        {
            fs::create_directories(folder, ec);
            if (fs::is_directory(folder, ec))
                return folder;
        }
        return choices.front();
    }();
    return found;
}
namespace
{
fs::path tagged_folder(const fs::path &folder)
{
    const auto tag = folder / L"CACHEDIR.TAG";
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (!fs::exists(tag, ec)) // a folder that cannot be written is reported by whoever stores in it
        std::ofstream(tag, std::ios::binary) << "Signature: 8a477f597d28d172789f06886806bc55\n";
    return folder;
}
}
fs::path cache_folder(const fs::path &name)
{
    return tagged_folder(workspace_root() / L"cache" / name);
}
fs::path shared_cache_folder(const fs::path &name)
{
    const auto variable = [](const wchar_t *key) {
        const DWORD need = GetEnvironmentVariableW(key, nullptr, 0);
        std::wstring value(need, L'\0');
        value.resize(need ? GetEnvironmentVariableW(key, value.data(), need) : 0);
        return fs::path(value);
    };
    if (const auto given = variable(L"RUT_SHARED_CACHE"); !given.empty())
        return tagged_folder(given / name);
    if (const auto local = variable(L"LOCALAPPDATA"); !local.empty())
        return tagged_folder(local / L"ReSource" / L"cache" / name);
    return cache_folder(name);
}
std::vector<fs::path> tool_folders()
{
    // Folders of a level (formats/x) and of a module or plugin (modules/Name/x).
    static const std::vector<fs::path> found = [] {
        std::vector<fs::path> out;
        std::error_code ec;
        const auto children = [&](const fs::path &parent) {
            std::vector<fs::path> list;
            for (fs::directory_iterator it(parent, ec), end; !ec && it != end; it.increment(ec))
                if (it->is_directory(ec))
                    list.push_back(it->path());
            std::sort(list.begin(), list.end());
            return list;
        };
        for (const auto &level : children(runtime_root()))
            for (const auto &a : children(level))
            {
                out.push_back(a);
                for (auto &b : children(a))
                    out.push_back(std::move(b));
            }
        return out;
    }();
    return found;
}
fs::path tool_folder(std::wstring_view name)
{
    for (const auto &folder : tool_folders())
        if (folder.filename().wstring() == name)
            return folder;
    return runtime_root() / fs::path(name);
}
fs::path script_path(std::wstring_view name)
{
    std::error_code ec;
    for (const auto &folder : tool_folders())
        if (folder.filename() == L"scripts" && fs::is_regular_file(folder / fs::path(name), ec))
            return folder / fs::path(name);
    return runtime_root() / L"scripts" / fs::path(name);
}
fs::path profile_path(const fs::path &relative)
{
    // Every level, module and plugin keeps its own profiles; the caller only knows the name inside that folder.
    std::error_code ec;
    for (const auto &folder : tool_folders())
        if (folder.filename() == L"profiles" && fs::exists(folder / relative, ec))
            return folder / relative;
    return {};
}

}
