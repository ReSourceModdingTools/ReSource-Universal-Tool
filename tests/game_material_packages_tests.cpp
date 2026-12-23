#include "formats/game_material_packages.hpp"
#include <fstream>
#include <chrono>
#include <algorithm>
namespace rsr
{
void test_game_material_packages()
{
    auto root = fs::temp_directory_path() /
                path_utf8("resource-material-packages-" +
                          std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "vpk");
    fs::create_directories(root / "r2/paks/Win64");
    struct Cleanup
    {
        fs::path path;
        ~Cleanup()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } cleanup{root};
    auto require = [](bool value) {
        if (!value)
            throw Error("Material companion package selection failed");
    };
    auto directory = root / "r2/paks/Win64";
    for (auto name : {"common.rpak", "common(01).rpak", "common(11).rpak", "common_mp(11).rpak", "common_sp(11).rpak"})
    {
        std::ofstream stream(directory / name, std::ios::binary);
        const char header[] = {'R', 'P', 'a', 'k', 7, 0, 0, 0};
        stream.write(header, 8);
    }
    std::vector<fs::path> input{root / "vpk/englishclient_mp_common.bsp.pak000_dir.vpk", directory / "common.rpak"};
    auto result = discover_vpk_material_packages(input);
    require(result.size() == 4);
    require(std::find(result.begin(), result.end(), directory / "common(11).rpak") != result.end());
    require(std::find(result.begin(), result.end(), directory / "common.rpak") == result.end());
    std::vector<Package> loaded(2);
    loaded[0].path = directory / "common.rpak";
    loaded[1].path = root / "other-game/common.rpak";
    remove_shadowed_material_packages(loaded, result);
    require(loaded.size() == 1 && loaded.front().path == root / "other-game/common.rpak");
}
}
