#include "formats/asset_locator.hpp"
#include <chrono>
#include <fstream>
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
}
}
