#include "modules/ReWire/convar_catalog.hpp"
#include <algorithm>
#include <stdexcept>

namespace rsr
{
namespace
{
void check(bool ok, const std::string &reason)
{
    if (!ok)
        throw std::runtime_error("ConVar catalog selftest: " + reason);
}
constexpr char kGame[] = R"({"format":"resource-console-table-v1","origin":"game","entries":[
 {"name":"dev_speed","kind":"convar","flags":["DEVELOPMENTONLY","CHEAT"],"default":"1","readers":["client"]},
 {"name":"dev_open","kind":"convar","flags":["DEVELOPMENTONLY"],"default":"0"},
 {"name":"volume","kind":"convar","flags":[],"default":"0.5","min":"0","max":"1"},
 {"name":"exec","kind":"command","flags":[]}]})";
constexpr char kSdk[] = R"({"format":"resource-console-table-v1","origin":"sdk","entries":[
 {"name":"sdk_only","kind":"convar","flags":[],"default":"0"},
 {"name":"dev_open","kind":"change","flags_removed":[{"flag":"DEVELOPMENTONLY"}]}]})";
}
void test_convar_catalog()
{
    using namespace console;
    Catalog c;
    check(c.add_table(kGame).empty() && c.add_table(kSdk).empty(), "tables are read");
    check(!c.add_table("{}").empty(), "another format is refused");
    check(c.add_mod("\"mod\"\n{\n\t\"ConVars\"\n\t{\n\t\t\"my_mod_var\"\n\t\t{\n\t\t\t\"Values\"\n\t\t\t{\n\t\t\t\t\"default\" \"3\"\n\t\t\t}\n\t\t}\n\t}\n}\n",
                    "mod.vdf").empty(),
          "a mod file is read");
    c.finish();
    check(std::ranges::is_sorted(c.rows, {}, &Row::name), "rows are sorted");
    check(c.named("VOLUME").size() == 1, "names ignore case");
    const auto mod = c.named("my_mod_var");
    check(mod.size() == 1 && c.rows[mod[0]].value == "3" && c.rows[mod[0]].origin == "mod", "the mod's default is read");

    const std::string cfg = "// a \"note\"; volume 9\r\nvolume  \"0.25\" // keep ; this\r\n\tdev_open\t1; exec \"a // b\"";
    const auto list = commands(cfg);
    check(list.size() == 3, "comments, quotes and ; split commands");
    check(list[0].line == 1 && list[1].line == 2 && list[2].line == 2, "lines are counted");
    const auto &path = list[2].arguments.at(1);
    check(path.quoted && cfg.substr(path.first, path.last - path.first) == "a // b", "// inside quotes is text");

    const auto apply = [](std::string text, const Edit &e) { return text.replace(e.first, e.last - e.first, e.text); };
    const auto edit = set_value(cfg, list[0], "0.75");
    check(edit && apply(cfg, *edit) == "// a \"note\"; volume 9\r\nvolume  \"0.75\" // keep ; this\r\n\tdev_open\t1; exec \"a // b\"",
          "only the value changes");
    check(!set_value(cfg, list[0], "a\"b") && !set_value(cfg, list[0], "a\nb"), "text a line cannot hold is refused");
    const auto added = apply(cfg, add_line(cfg, cfg.size(), c.rows[c.named("volume").front()], {}));
    check(added.starts_with(cfg) && commands(added).size() == 4, "a line is added after a last line without an end");
    check(std::ranges::count(added, '\n') == std::ranges::count(cfg, '\n') + 1 + added.ends_with('\n') &&
              added.find("\r\n", cfg.size()) != added.npos,
          "the added line keeps the line ending of the file");

    const auto warned = [&](const std::string &text, Options options) {
        const auto all = hints(text, c, options);
        return std::ranges::count(all, Severity::Warning, &Hint::severity);
    };
    check(warned("dev_speed 2", {true, false}) == 1, "DEVELOPMENTONLY is reported");
    check(warned("dev_speed 2", {true, true}) == 0, "-devsdk lifts it");
    check(warned("dev_open 1", {true, false}) == 0 && warned("dev_open 1", {false, false}) == 1,
          "the SDK change counts only with the SDK");
    check(warned("volume 2", {}) == 1 && warned("volume 1", {}) == 0, "bounds are checked");
    check(hints("dev_speed 2", c, {true, true}).size() == 1, "CHEAT is a note");
    check(hints("sdk_only 1", c, {true, false}).empty() && hints("sdk_only 1", c, {false, false}).size() == 1,
          "an SDK name is unknown without the SDK");
}
}
