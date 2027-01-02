#include "foundation/map_vpk_source.hpp"
#include "modules/ReWire/convar_catalog.hpp"
#include "modules/ReWire/script_api.hpp"
#include <iostream>
#include <set>
#include <stdexcept>

namespace rsr
{
namespace
{
void check(bool ok, const std::string &reason)
{
    if (!ok)
        throw std::runtime_error("Script API selftest: " + reason);
}
constexpr char kTable[] = R"({"format":"resource-script-api-v1","origin":"game","entries":[
 {"name":"SpawnIt","kind":"function","sides":["server"],"returns":"entity",
  "params":[{"type":"vector","name":"origin"},{"type":"int","name":"count","default":"1"}]},
 {"name":"DrawIt","kind":"function","sides":["client","ui"],"returns":"void","params":[],"help":"Paints a spawn"},
 {"name":"Spawn","kind":"method","class":"CThing","sides":["server"],"returns":"void","params":[]}]})";
// With a game chosen, the tables hold what its own SDK registers. What is left out is named, so 2 games can be compared.
void the_chosen_game_decides()
{
    using namespace script_api;
    const auto game = map::environment_game_folder();
    const auto names = game.empty() ? std::set<std::string, std::less<>>{} : dll_names(game);
    if (names.empty())
        return;
    const auto api = build({}, game);
    const std::vector<signed char> on(8, 1);
    std::size_t functions = 0;
    std::string left_out, foreign;
    for (const auto &e : api.entries)
    {
        if (e.origin != "sdk")
            continue;
        ++functions;
        if (e.absent)
            left_out += " " + e.name;
        const auto hints = e.kind == "function" ? side_hints("void function A()\n{\n\t" + e.name + "()\n}\n",
                                                             {on, on, on}, side_server, api)
                                                : std::vector<SideHint>{};
        if (e.absent && e.kind == "function")
            check(!hints.empty(), e.name + " is not in the chosen game and a call of it is not reported");
    }
    const auto all = console::build({}), here = console::build({}, game);
    std::set<std::string, std::less<>> there;
    for (const auto &r : here.rows)
    {
        there.insert(r.name);
        if (r.value_note == "The chosen game has another default")
            foreign += " " + r.name;
    }
    std::size_t gone = 0;
    for (const auto &r : all.rows)
        gone += !there.contains(r.name);
    std::cout << "PASS Script API: " << functions << " SDK names, not in the chosen game:"
              << (left_out.empty() ? " none" : left_out) << "; console " << here.rows.size() << " of " << all.rows.size()
              << ", left out " << gone << ", other default:" << (foreign.empty() ? " none" : foreign) << '\n';
}
}
void test_script_api()
{
    using namespace script_api;
    Catalog c;
    check(read_table(kTable, "", "t.json", c.entries).empty() && c.entries.size() == 3, "table is read");
    check(!read_table("{\"format\":\"other\"}", "", "t.json", c.entries).empty() && c.entries.size() == 3,
          "a refused table adds nothing");
    c.game = true;
    c.index();
    check(c.named("spawnit").size() == 1, "names ignore case");
    const auto found = c.search("spawn", side_all);
    check(found.size() == 3 && c.entries[found.back()].name == "DrawIt", "help matches come last");
    check(c.search("spawn", side_client).size() == 1, "the side filter applies");

    const auto &spawn = c.entries[c.named("SpawnIt").front()];
    const auto s = signature(spawn);
    check(s.params.size() == 2 &&
              s.text.substr(s.params[1].first, s.params[1].second - s.params[1].first) == "int count = 1",
          "signature marks each parameter");

    const std::string call = "SpawnIt( < 1, 2, 3 >, Other( 4, 5 ), \"a,b\", ";
    const auto open = call_at(call, call.size());
    check(open && call.substr(open->function.first, open->function.last - open->function.first) == "SpawnIt",
          "the innermost open call is found");

    const std::string text = "// SpawnIt()\nvoid function A()\n{\n\tSpawnIt( here, 1 )\n\tthing.SpawnIt()\n\tNotKnown()\n}\n";
    const std::vector<signed char> yes(8, 1), no(8, 0), unsure(8, -1);
    const auto client = side_hints(text, {no, yes, no}, side_client, c);
    check(client.size() == 1 && client[0].line == 3, "only the plain call on the wrong side is marked");
    check(side_hints(text, {yes, no, no}, side_server, c).empty(), "a call on its own side is fine");
    Catalog other = c; // a game whose SDK does not register SpawnIt
    other.entries[other.named("SpawnIt").front()].absent = true;
    const auto lacking = side_hints(text, {yes, no, no}, side_server, other);
    check(!lacking.empty() && lacking.front().message == "SpawnIt does not exist in the chosen game",
          "a function the game lacks is named");
    check(other.search("spawnit", side_all).empty(), "a function the game lacks is not offered");
    check(side_hints(text, {no, unsure, no}, side_client, c).empty(), "an undecided condition is not judged");
    check(side_hints("void function SpawnIt()\n{\n}\nvoid function B()\n{\n\tSpawnIt()\n}\n", {no, yes, no}, side_client, c)
              .empty(),
          "a function the file declares itself is not judged");
    the_chosen_game_decides();
}
}
