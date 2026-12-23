#include "modules/ReWire/script_api.hpp"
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
    check(side_hints(text, {no, unsure, no}, side_client, c).empty(), "an undecided condition is not judged");
    check(side_hints("void function SpawnIt()\n{\n}\nvoid function B()\n{\n\tSpawnIt()\n}\n", {no, yes, no}, side_client, c)
              .empty(),
          "a function the file declares itself is not judged");
}
}
