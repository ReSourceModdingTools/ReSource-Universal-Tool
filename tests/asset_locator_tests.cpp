#include "formats/asset_locator.hpp"
#include <chrono>
#include <fstream>
#include <thread>
namespace rsr
{
// Every lookup offers the game's own copy of an asset before the copy of a mod, whatever their paths sort like.
void test_asset_locator_order()
{
    const auto root = fs::temp_directory_path() /
                      path_utf8("resource-locator-order-" +
                                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup
    {
        fs::path path;
        ~Cleanup()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } cleanup{root};
    const auto require = [](bool value, const char *what) {
        if (!value)
            throw Error(what);
    };
    const auto file = [&](const fs::path &relative) {
        const auto path = root / relative;
        fs::create_directories(path.parent_path());
        std::ofstream(path) << "x";
        return path;
    };
    file("game/game.exe");
    const auto base = file("game/paks/Win64/common.rpak"), mod = file("game/mods/a/paks/Win64/common.rpak");
    file("nested/game.exe");
    const auto nested = file("nested/r2/paks/Win64/common.rpak");
    require(base_game_package(base), "A package beside the game's program is not the game's");
    require(base_game_package(nested), "A package of a nested content folder is not the game's");
    require(!base_game_package(mod), "A mod's package counts as the game's");
    std::vector<Package> packages(2);
    for (std::size_t i = 0; i < packages.size(); ++i)
    {
        packages[i].path = i ? base : mod;
        packages[i].format = "rpak";
        Asset asset;
        asset.guid = 1;
        asset.name = "shared";
        asset.type = "txtr";
        packages[i].assets.push_back(std::move(asset));
    }
    AssetLocator locator(root / "index.cache");
    locator.index(packages);
    for (const auto &found : {locator.find_guid(1), locator.find_name("shared")})
        require(found.candidates.size() == 2 && found.candidates[0].source.package == base &&
                    found.candidates[1].source.package == mod,
                "The game's copy of an asset is not offered first");

    // Each package is read once: whoever asks later, or at the same time, gets the table that was kept.
    const auto package = [&](const fs::path &relative) {
        const auto path = file(relative);
        std::uint8_t head[128]{'R', 'P', 'a', 'k', 8}; // a package without assets
        head[24] = head[48] = sizeof head;
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(head), sizeof head);
        return path;
    };
    const fs::path roots[]{root / "tables"};
    const auto one = package("tables/one.rpak");
    package("tables/two.rpak");
    LocatorScanOptions options;
    options.kept_tables = root / "kept";
    fs::create_directories(options.kept_tables);
    const auto scan = [&](const fs::path &cache) { return AssetLocator(root / cache).scan(roots, options); };
    LocatorProgress at_once[2];
    {
        std::jthread other([&] { at_once[0] = scan("a.cache"); });
        at_once[1] = scan("b.cache");
    }
    require(at_once[0].indexed == 2 && at_once[1].indexed == 2 && at_once[0].errors.empty() && at_once[1].errors.empty(),
            "Two programs that index the same packages do not both get them");
    require(at_once[0].kept + at_once[1].kept == 2, "A package was read twice, although another program reads it");
    require(scan("c.cache").kept == 2, "A package that was read before is read again");
    // A copy of a game that is made of hard links lies in another folder and has the same files.
    fs::create_directories(root / "linked");
    for (const auto &entry : fs::directory_iterator(roots[0]))
        fs::create_hard_link(entry.path(), root / "linked" / entry.path().filename());
    AssetLocator linked(root / "linked.cache");
    const fs::path other_roots[]{root / "linked"};
    require(linked.scan(other_roots, options).kept == 2, "The same file in another folder is read again");
    fs::last_write_time(one, fs::last_write_time(one) + std::chrono::seconds(1));
    require(scan("d.cache").kept == 1, "The kept table of a changed package is used");
    for (const auto &entry : fs::directory_iterator(options.kept_tables))
        std::ofstream(entry.path(), std::ios::binary | std::ios::app) << "x";
    const auto damaged = scan("e.cache");
    require(!damaged.kept && damaged.indexed == 2, "A damaged kept table is used");
}
}
