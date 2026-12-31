#include "formats/settings.hpp"
#include <chrono>
#include <fstream>

namespace rsr
{
namespace
{
void check(bool ok, std::string_view reason)
{
    if (!ok)
        throw Error("Settings selftest: " + std::string(reason));
}
template <class F> void rejects(F action, std::string_view reason)
{
    bool failed = false;
    try
    {
        action();
    }
    catch (const Error &)
    {
        failed = true;
    }
    check(failed, reason);
}
}
void test_settings()
{
    const Preferences defaults;
    check(defaults.theme == Theme::dark, "dark default");
    check(defaults.free_roam_button == 1 && !defaults.free_roam_button_chosen, "right mouse default");
    check(parse_preferences("[general]\nversion=1\n").free_roam_button == 1,
          "older preferences without binding use the default");
    check(parse_preferences("[general]\nfree_roam_button=0\n").free_roam_button == 1,
          "unchosen saved left mouse follows the default");
    check(parse_preferences("[general]\nfree_roam_button=0\nfree_roam_button_chosen=1\n").free_roam_button == 0,
          "explicit left-mouse choice preserved");
    check(parse_preferences("[general]\nfree_roam_button=1\n").free_roam_button == 1,
          "explicit right-mouse choice preserved");
    check(parse_preferences(serialize_preferences(defaults)) == defaults, "default serialization round trip");
    // Every option: a value that is not the default is still there after saving, and moves no other option.
    for (const auto &option : settings_table())
    {
        auto changed = defaults;
        if (const auto *tick = std::get_if<bool Preferences::*>(&option.field))
            changed.*(*tick) = !(defaults.*(*tick));
        else
        {
            const auto choice = std::get<int Preferences::*>(option.field);
            check(option.choice_count() > 1, std::string("choices of ") + option.key);
            changed.*choice = (defaults.*choice + 1) % option.choice_count();
            auto wrong = defaults;
            wrong.*choice = option.choice_count();
            rejects([&] { serialize_preferences(wrong); }, std::string("choice out of range in ") + option.key);
        }
        check(changed != defaults, std::string("option is part of the preferences: ") + option.key);
        check(parse_preferences(serialize_preferences(changed)) == changed, std::string("option is saved: ") + option.key);
        for (const auto &other : settings_table())
            check(&other == &option || (std::string_view(other.key) != option.key && other.field != option.field),
                  std::string("option has 1 row: ") + option.key);
    }
    Preferences custom;
    custom.theme = Theme::custom;
    custom.custom.background = 0x123456;
    custom.custom.types[5] = 0xab12ef;
    custom.free_roam_button = 0;
    custom.free_roam_button_chosen = true;
    custom.split_permille = 630;
    custom.text_height = 530;
    custom.animation_volume = 35;
    custom.column_order = {2, 3, 0, 4, 1};
    custom.column_widths = {91, 73, 503, 182, 207};
    check(parse_preferences(serialize_preferences(custom)) == custom, "full custom preference round trip");
    check(palette_for(custom) == custom.custom, "custom palette selection");
    auto light = defaults;
    light.theme = Theme::light;
    check(palette_for(light) != palette_for(defaults), "distinct light palette");
    check(parse_preferences("\xef\xbb\xbf; comment\r\n[general]\r\n version = 1\r\n theme = light\r\n").theme ==
              Theme::light,
          "BOM/comments/CRLF/whitespace");
    check(parse_preferences("[custom]\ntext=0xAABBCC\n").custom.text == 0xaabbcc, "six-digit RGB input");
    for (auto type : {"wrap", "nut", "gnut", "WRAP", "GNUT"})
    {
        check(friendly_asset_type(type) == "VScript" && asset_family(type) == AssetFamily::scripts,
              "friendly script grouping");
    }
    check(friendly_asset_type("matl") == "matl" && asset_family("vmt") == AssetFamily::materials,
          "raw non-script label");
    for (auto invalid :
         {"[general]\nfree_roam_button=2\n", "[oops]\na=1\n", "[general]\nversion=2\n",
          "[general]\ntheme=dark\ntheme=light\n", "[general]\ntheme=\n", "[general]\ntheme=unknown\n",
          "[layout]\ntext_height=-1\n", "[layout]\nsplit_permille=851\n", "[layout]\ntext_height=4001\n",
          "[options]\nstatus_bar=2\n", "[options]\nno_such_option=1\n",
          "[columns]\norder=0,1,2,3,3\n", "[columns]\norder=0,1,2,3,5\n", "[columns]\nwidths=1,100,100,100,100\n",
          "[columns]\nwidths=50,50,50,50\n", "[columns]\nwidths=50,50,50,50,50,50\n", "[custom]\ntext=#12345\n",
          "[custom]\ntext=#gg0000\n", "[custom]\nunknown=#000000\n", "[layout\ntext_height=100\n", "theme=dark\n"})
        rejects([&] { parse_preferences(invalid); }, "malformed or out-of-range preference accepted");
    // No size cap: long but valid preference files (e.g. 32767-character tool paths) must parse.
    (void)parse_preferences(std::string(65537, '\n'));
    rejects([&] { parse_preferences(std::string("[general]\ntheme=dark\0hidden", 28)); }, "NUL file accepted");
    rejects(
        [&] {
            auto p = custom;
            p.column_order = {0, 0, 1, 2, 3};
            serialize_preferences(p);
        },
        "invalid in-memory column order serialized");
    const auto folder =
        fs::temp_directory_path() /
        ("rsr-settings-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(folder);
    struct Cleanup
    {
        fs::path path;
        ~Cleanup()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } cleanup{folder};
    const auto path = folder / L"preferences.ini";
    check(load_preferences(path) == defaults, "missing file defaults");
    save_preferences(path, custom);
    check(load_preferences(path) == custom, "save/load custom file");
    save_preferences(path, light);
    check(load_preferences(path) == light, "atomic replacement of existing preferences");
    auto stale = light;
    stale.free_roam_button = 1;
    auto newest = light;
    newest.free_roam_button = 0;
    newest.free_roam_button_chosen = true;
    save_preferences(path, newest);
    stale.theme = Theme::custom;
    save_preferences_preserving_roam(path, stale);
    check(stale.free_roam_button == 0 && load_preferences(path).free_roam_button == 0,
          "stale session save cannot restore old right-mouse choice");
    newest.free_roam_button = 1;
    save_preferences(path, newest);
    stale.free_roam_button = 0;
    save_preferences_preserving_roam(path, stale);
    check(load_preferences(path).free_roam_button == 1, "unrelated save preserves explicit newer right-mouse choice");

    unsigned count = 0;
    for (const auto &entry : fs::directory_iterator(folder))
    {
        ++count;
        check(entry.path() == path, "staging file leaked");
    }
    check(count == 1, "unexpected preference outputs");
    const auto directory = folder / "directory";
    fs::create_directory(directory);
    rejects([&] { save_preferences(directory, defaults); }, "directory was replaced by preference file");
    check(fs::is_directory(directory), "existing directory was modified");
}
}
