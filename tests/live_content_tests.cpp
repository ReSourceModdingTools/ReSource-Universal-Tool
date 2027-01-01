// Tests of plugins/live_content without the game.
// live_content_tests.exe EMPTY_FOLDER [RePackage.exe [GAME.exe [LOOSE_ASSETS]]]
// LOOSE_ASSETS is a mod folder to pack; every asset in it has to come out as the type it was found as.
#include "../plugins/live_content/live_content_core.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
#include "foundation/guid.hpp"

namespace fs = std::filesystem;
namespace
{
int failures = 0;
void check(bool ok, const std::string &what)
{
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    failures += !ok;
}
void write(const fs::path &path, std::string_view text)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}
std::vector<std::string> messages;
void note(const std::string &message)
{
    std::printf("     log: %s\n", message.c_str());
    messages.push_back(message);
}
bool logged(std::string_view part)
{
    for (const auto &message : messages)
        if (message.find(part) != message.npos)
            return true;
    return false;
}
constexpr std::uint32_t type(const char (&name)[5])
{
    return std::uint32_t(name[0]) | std::uint32_t(name[1]) << 8 | std::uint32_t(name[2]) << 16 |
           std::uint32_t(name[3]) << 24;
}

live::Config testNames(const fs::path &config)
{
    check(live::gameName("//GAME/Scripts\\VScripts//A.nut") == "scripts/vscripts/a.nut", "path ID and case");
    check(live::gameName("./cfg/a.cfg") == "cfg/a.cfg", "leading ./");
    check(live::matches("paks/*", "paks/win64/a.rpak") && !live::matches("paks/*", "scripts/paks/a") &&
              live::matches("*.b*k", "x.bank") && !live::matches("mod.vdf", "mod.vdf2"),
          "wildcards");
    auto out = live::readConfig(config);
    std::vector<live::Root> mods;
    const auto shipped = config.parent_path().parent_path().parent_path() / "modules/ReDeploy/bundled";
    for (const auto *mod : {"loose-assets/payload/mods/ReSourceLooseAssets",
                            "on-disk-datatables/payload/mods/ReSourceOnDiskDatatables"})
        mods.push_back({mod, shipped / mod, {}});
    live::readFeatures(out, {mods[1]}, note);
    check(!out.files && out.types.size() == 1 && out.types[0].type == "dtbl", "datatables are turned on alone");
    live::readFeatures(out, {mods[0]}, note);
    check(out.files && std::none_of(out.types.begin(), out.types.end(), [](auto &rule) { return rule.type == "dtbl"; }),
          "loose assets are turned on without datatables");
    live::readFeatures(out, {}, note);
    check(!out.files && out.types.empty(), "nothing is on without a mod that asks for it");
    live::readFeatures(out, mods, note);
    check(out.types.size() > 1 && out.isManaged("scripts/vscripts/scripts.rson"), "shipped settings are read");
    return out;
}

std::vector<live::Root> testRoots(const fs::path &game, live::Config config)
{
    write(game / "mods/mods.vdf", "\"ModList\"\n{\n \"Test.Off\" \"0\" // off\n \"Test.One\" \"1\"\n}\n");
    write(game / "mods/a/mod.vdf", "\"Mod\" { \"id\" \"Test.One\" \"ConVars\" { \"id\" \"nested\" } }");
    write(game / "mods/b/mod.vdf", "Mod { id Test.Off }");
    write(game / "mods/c/mod.vdf", "\xEF\xBB\xBF\"Mod\" { \"id\" \"Test.New\" }");
    write(game / "mods/d/mod.vdf", "\"Mod\" { \"id\" \"test_one\" }");
    write(game / "mods/e/mod.vdf", "\"Mod\" { \"id\" \"broken");
    write(game / "mods/a/.parts/f/mod.vdf", "\"Mod\" { \"id\" \"Test.Part\" }");
    write(game / "mods/a/.parts/f/cfg/part.cfg", "x");
    write(game / "extra/cfg/x.cfg", "x");
    config.roots = {"extra", "absent"};
    auto roots = live::findRoots(game, config.roots, note);
    check(roots.size() == 3 && roots[0].id == "Test.One" && roots[1].id == "Test.New" && roots[2].id == "extra",
          "enabled mods, then extra folders");
    check(logged("id of another mod") && logged("closing quote") && logged("absent does not exist"),
          "unusable folders are explained");
    check(logged("start with a dot"), "the parts of a pack are no mods");
    live::scan(roots[0], note);
    check(roots[0].files.contains("mod.vdf") && !roots[0].files.contains(".parts/f/cfg/part.cfg"), "a pack has no files of its parts twice");
    return roots;
}

void testAssets(const live::Config &config, live::Root &root)
{
    write(root.path / "datatable/Sub/one.csv", "a\r\n\"1\"\r\n\"int\"\r\n");
    write(root.path / "ui_image/hud.asset.json", R"({"images":["rui/hud_a"],"$guid":"0x5"})");
    write(root.path / "anywhere/thing.asset.json", R"({"_type":"wrap","_path":"scripts/thing.txt"})");
    write(root.path / "anywhere/nothing.asset.json", R"({"x":1})");
    write(root.path / "ui/menu.rpak", "x");
    write(root.path / "paks/win64/level.rpak", "x");
    live::scan(root, note);
    const auto assets = live::findAssets(config, root, note);
    std::map<std::string, live::LooseAsset> by;
    for (const auto &asset : assets)
        by[asset.key] = asset;
    check(by.size() == 4, "4 loose assets");
    check(by["datatable/sub/one"].type == "dtbl" && by["datatable/sub/one"].path == "datatable/Sub/one.rpak",
          "a source file becomes the asset of its folder");
    check(by["ui_image/hud"].type == "uimg" && by["ui_image/hud"].path == "ui_image/hud.rpak",
          "a sidecar alone describes an asset");
    check(by["anywhere/thing"].type == "wrap" && by["anywhere/thing"].path == "scripts/thing.txt",
          "a sidecar names any type and path");
    check(by["ui/menu"].package && !by.contains("paks/win64/level"), "packages, without those the SDK loads itself");
    check(logged("has no \"_type\""), "an unknown sidecar is explained");
    auto only = config;
    only.files = false;
    std::erase_if(only.types, [](const live::TypeRule &rule) { return rule.type != "dtbl"; });
    const auto tables = live::findAssets(only, root, note);
    check(tables.size() == 1 && tables[0].type == "dtbl", "with only datatables on, no other asset is taken");
    check(live::affected(assets, root, {"rui/hud_a.dds"}).size() == 1, "a file named in a sidecar rebuilds its asset");
    check(live::affected(assets, root, {"datatable/sub/one.csv"}).size() == 1 &&
              live::affected(assets, root, {"datatable/sub/one2.csv"}).empty(),
          "a source file rebuilds its asset only");
}

void testPlan()
{
    const auto dtbl = type("dtbl"), ui = type("ui\0\0"), matl = type("matl"), none = type("none");
    const auto typeOf = [&](std::uint32_t t) -> live::EngineType {
        if (t == none)
            return {};
        return {true, t == matl ? 15u : 1u, t != dtbl, t == matl};
    };
    const auto isLive = [](std::uint64_t guid) { return guid >= 100; };
    using Kind = live::Problem::Kind;
    const auto run = [&](std::vector<live::PakInfo> paks, bool nothingInUse) {
        std::vector<const live::PakInfo *> list;
        for (const auto &pak : paks)
            list.push_back(&pak);
        return live::plan(list, typeOf, isLive, nothingInUse);
    };
    const auto pak = [](std::vector<live::PakAsset> assets) {
        live::PakInfo out;
        out.assets = std::move(assets);
        return out;
    };
    auto result = run({pak({{1, matl, 15, {2, 100}}}), pak({{2, dtbl, 1, {}}})}, false);
    check(result.order == std::vector<std::size_t>{1, 0}, "a package waits for what it uses");
    result = run({pak({{1, matl, 15, {3}}, {2, matl, 15, {1}}, {4, dtbl, 1, {}}})}, false);
    check(result.order.empty() && result.problems[0].size() == 2 && result.problems[0][0].kind == Kind::missing,
          "a missing asset rejects all that need it and nothing else");
    result = run({pak({{1, matl, 15, {2}}}), pak({{2, matl, 15, {1}}})}, false);
    check(result.order.empty() && !result.problems[0].empty() && !result.problems[1].empty(), "a circle is rejected");
    result = run({pak({{100, ui, 1, {}}})}, false);
    check(result.problems[0].size() == 1 && result.problems[0][0].kind == Kind::later,
          "a loaded asset without a replace callback waits");
    check(run({pak({{100, ui, 1, {}}})}, true).order.size() == 1, "at a map change it does not wait");
    check(run({pak({{100, dtbl, 1, {}}, {101, matl, 15, {}}})}, false).order.size() == 1, "others swap live");
    check(run({pak({{1, none, 1, {}}})}, false).problems[0].size() == 1 &&
              run({pak({{1, matl, 12, {}}})}, false).problems[0].size() == 1,
          "unknown types and other versions are rejected");
}

std::uint64_t checksum(const fs::path &path)
{
    std::ifstream in(path, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(in)), {});
    // 1 datatable and nothing else: its header is the first page.
    std::uint16_t slabs, pages;
    std::uint32_t pointers, assets, uses, dependents;
    std::memcpy(&slabs, bytes.data() + 0x4c, 2);
    std::memcpy(&pages, bytes.data() + 0x4e, 2);
    std::memcpy(&pointers, bytes.data() + 0x54, 4);
    std::memcpy(&assets, bytes.data() + 0x58, 4);
    std::memcpy(&uses, bytes.data() + 0x5c, 4);
    std::memcpy(&dependents, bytes.data() + 0x60, 4);
    const auto at = 0x80ull + slabs * 16 + pages * 12 + pointers * 8ull + assets * 0x50ull + uses * 8ull +
                    dependents * 4ull;
    std::uint64_t out = 0;
    std::memcpy(&out, bytes.data() + at + 0x18, 8);
    return out;
}

void testPacking(const live::Config &config, const fs::path &work, const fs::path &packer)
{
    const auto table = [](std::string_view cell) {
        return "name,value,pos\r\n\"alpha\",\"" + std::string(cell) +
               "\",\"<1,2,3>\"\r\n\"string\",\"int\",\"vector\"\r\n";
    };
    live::Root root{"pack", work / "pack", {}};
    write(root.path / "datatable/good.csv", table("1"));
    live::scan(root, note);
    live::Stager stager(config, packer, work / "cache", "platform/live_content/cache", note), other(config, packer, work / "cache2", "platform/live_content/cache", note);
    const auto stage = [&](live::Stager &with) {
        live::scan(root, note);
        return with.stage(root, live::findAssets(config, root, note), false);
    };
    const auto first = stage(stager), same = stage(other);
    if (first.size() != 1 || same.size() != 1)
        return check(false, "a datatable is packed");
    check(first[0].info.assets.size() == 1 && first[0].info.assets[0].type == type("dtbl") &&
              first[0].info.assets[0].guid == rsr::string_to_guid("datatable/good.rpak"),
          "a datatable is packed under its own GUID");
    check(checksum(first[0].path) && checksum(first[0].path) == checksum(same[0].path),
          "server and client give the same table the same checksum");
    write(root.path / "datatable/good.csv", table("2"));
    const auto edited = stage(stager);
    check(edited.size() == 1 && edited[0].path != first[0].path && checksum(edited[0].path) != checksum(first[0].path),
          "an edit changes the checksum");
    messages.clear();
    check(stage(stager).size() == 1 && messages.empty(), "an unchanged mod is not packed again");

    write(root.path / "datatable/bad.csv", "a,b\r\n\"x\"\r\n\"nonsense\",\"int\"\r\n");
    for (const auto name : {"x1", "x2", "x3"})
        write(root.path / ("datatable/" + std::string(name) + ".csv"), table("7"));
    const auto rest = stage(stager);
    check(rest.size() == 1 && rest[0].info.assets.size() == 4 && rest[0].assets.size() == 4 && logged("bad.rpak"),
          "a broken file is named and the others are packed");
    if (!rest.empty())
    {
        const auto owners = stager.owners(root, rest[0], {rsr::string_to_guid("datatable/x2.rpak")});
        check(owners.size() == 1 && owners[0].key == "datatable/x2", "an asset leads back to its file");
    }
    // A finished package, compressed, in the place of a source file.
    fs::copy_file(first[0].path, root.path / "datatable/good.rpak");
    write(root.path / "datatable/broken.rpak", "not a package");
    fs::remove(root.path / "datatable/bad.csv");
    std::system(("\"\"" + live::text(packer) + "\" -compress \"" + live::text(root.path / "datatable/good.rpak") +
                 "\" >nul\"").c_str());
    check(live::readPak(root.path / "datatable/good.rpak", false).compressed(), "the sample package is compressed");
    const auto mixed = stage(stager);
    bool package = false;
    for (const auto &pak : mixed)
        package = package || (pak.package && pak.info.assets.size() == 1 && checksum(pak.path) == checksum(first[0].path));
    check(mixed.size() == 2 && package && logged("it ends before"), "a compressed package is used, a broken one is explained");
    live::setCreated(first[0].path, 77);
    check(live::readPak(first[0].path, false).created == 77, "the time of a package can be set");
    live::Stager(config, packer, work / "cache", "platform/live_content/cache", note).clean({mixed[0].path});
    std::size_t left = 0;
    for (const auto &entry : fs::directory_iterator(work / "cache"))
        left += entry.path().extension() == ".rpak";
    check(left == 1, "unused packages are deleted");
}

void testFolder(const live::Config &config, const fs::path &work, const fs::path &packer, const fs::path &folder)
{
    live::Root root{"folder", folder, {}};
    live::scan(root, note);
    live::Stager stager(config, packer, work / "cache3", "platform/live_content/cache", note);
    const auto assets = live::findAssets(config, root, note);
    std::set<std::string> packed;
    for (const auto &pak : stager.stage(root, assets, false))
    {
        for (const auto &stream : pak.info.streams)
            check(fs::path(stream).stem() == pak.path.stem() &&
                      fs::is_regular_file(fs::path(pak.path).replace_extension(".starpak")),
                  "the stream file " + stream + " is beside its package");
        for (const auto &asset : pak.assets)
            packed.insert(asset.key);
        std::map<std::string, std::size_t> types;
        for (const auto &asset : pak.info.assets)
            ++types[live::fourcc(asset.type) + " version " + std::to_string(asset.version)];
        for (const auto &[name, number] : types)
            std::printf("     %s: %zu\n", name.c_str(), number);
    }
    for (const auto &asset : assets)
        check(packed.contains(asset.key), asset.type + " " + asset.path);
}
}

int main(int count, char **arguments)
{
    if (count < 2 || !fs::is_empty(fs::absolute(arguments[1])))
    {
        std::puts("Give an empty folder, then optionally RePackage.exe and the game.");
        return 2;
    }
    try
    {
        const auto work = fs::absolute(arguments[1]);
        const auto settings =
            fs::path(__FILE__).parent_path().parent_path() / "plugins/live_content/live_content.json";
        const auto config = testNames(settings);
        auto roots = testRoots(work / "game", config);
        testAssets(config, roots.at(0));
        testPlan();
        if (count > 2)
            testPacking(config, work, fs::absolute(arguments[2]));
        if (count > 4)
            testFolder(config, work, fs::absolute(arguments[2]), fs::absolute(arguments[4]));
        if (count > 3)
        {
            const live::Code code(arguments[3]);
            for (const auto &pattern : live::patterns)
                check(code.find(pattern.bytes).has_value(), std::string("the game has exactly 1 ") + pattern.name);
        }
    }
    catch (const std::exception &error)
    {
        check(false, error.what());
    }
    std::printf("%d failed\n", failures);
    return failures != 0;
}
