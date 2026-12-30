#include "modules/ReDesign/camo/camo_design.hpp"
#include <cstring>
namespace rsr
{
namespace
{
void check(bool value, const char *text)
{
    if (!value)
        throw Error(std::string("Camo design test: ") + text);
}
}
void test_camo_design()
{
    const auto folder = path_utf8("C:/designs/camos");
    CamoDesign d;
    d.name = "Field camos";
    d.author = "Test";
    d.id = camo_mod_id(d.author, d.name);
    check(d.id == "Test.Fieldcamos" && camo_mod_id_error(d.id).empty(), "mod id from author and name");
    check(!camo_mod_id_error("abc").empty() && !camo_mod_id_error("camo2").empty(), "a wrong mod id is accepted");
    for (const char *name : {"Forest", "forest!", "", "???"})
        d.patterns.push_back({camo_pattern_name(d, name), folder / "forest.dds", 0});
    check(d.patterns[1].name == "forest! 2" && d.patterns[2].name == "Camo" && d.patterns[3].name == "Camo ??? 2",
          "names of the patterns");
    d.patterns[2].layer = 3;
    d.patterns[3].file = path_utf8("D:/other/night.png");
    d.worn = {{"mdl/a.rmdl", "Forest", {}}, {"mdl/b.rmdl", "camos/stock", {0x1234, 0xffffffffffffffffull}}};
    const auto text = write_camo_design(d, folder);
    check(text.find("\"forest.dds\"") != std::string::npos, "a picture beside the design is not written relative to it");
    const auto moved = path_utf8("E:/moved");
    const auto r = read_camo_design(text, moved);
    check(r.id == d.id && r.name == d.name && r.author == d.author && r.version == d.version, "the mod differs");
    check(r.patterns.size() == 4 && r.patterns[0].file == (moved / "forest.dds").lexically_normal() &&
              r.patterns[2].layer == 3 && path_text(r.patterns[3].file) == path_text(d.patterns[3].file) &&
              r.patterns[1].name == d.patterns[1].name,
          "the patterns differ");
    check(r.worn.size() == 2 && r.worn[0].camo == "Forest" && r.worn[0].mask.empty() && r.worn[1].mask == d.worn[1].mask,
          "the worn camos differ");
    rename_camo_pattern(d, 0, "Deep forest");
    check(d.worn[0].camo == "Deep forest" && d.pattern("Deep forest"), "a renamed camo is not worn any more");
    remove_camo_pattern(d, 0);
    check(d.worn.size() == 1 && d.patterns.size() == 3 && !d.worn_by("mdl/a.rmdl"), "a removed camo is still worn");
    bool refused = false;
    try
    {
        (void)read_camo_design("{\"schema\":\"resource-material-design-v1\"}", {});
    }
    catch (const Error &)
    {
        refused = true;
    }
    check(refused, "another kind of file is accepted");
    check(camo_list_name("texture\\Camos/Set/Forest.rpak") == "camos/set/forest", "name in the camo list");
    std::vector<std::uint8_t> rgba(5 * 2 * 4, 100);
    rgba[0] = 200;
    const auto dds = camo_pattern_dds(5, 2, rgba);
    std::uint32_t mips = 0;
    std::memcpy(&mips, dds.data() + 28, 4);
    check(mips == 3 && dds.size() == 148 + (5 * 2 + 2 * 1 + 1) * 4u, "mips of the texture");
    const auto at = [&](std::size_t i) { return unsigned(static_cast<unsigned char>(dds[i])); };
    check(at(148) == 200 && at(149) == 100 && at(148 + 40) == 125 && at(148 + 41) == 100, "pixels of the texture");
}
}
