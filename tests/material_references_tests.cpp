#include "formats/material_references.hpp"
#include <chrono>
#include <fstream>
namespace rsr
{
void test_material_references()
{
    const auto root = fs::temp_directory_path() /
                      path_utf8("resource-material-references-" +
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
    MaterialReferencePackages packages;
    packages["a.rpak"] = {10, -20, {{"one", "x", 1, 11, 2, {7}}, {"one", "z", 2, 12, 1, {}}}, {"broken: reason"}};
    packages["b.rpak"] = {30, 40, {{"one", "y", 1, 13, 3, {7, 8}}, {"two", "w", 1, 14, 1, {}}}, {}};
    const auto merged = merge_material_references(packages);
    require(merged.size() == 3, "Each shader type and shader set must give 1 material reference");
    require(merged[0].group.material == "y" && merged[0].group.materials == 5 && merged[0].package == "b.rpak" &&
                merged[1].group.material == "z" && merged[2].group.family == "two",
            "Material references are not ordered by type and use, or show the wrong material");
    const auto file = root / "cache" / "references.json";
    require(load_material_reference_packages(file).empty(), "An absent material library cache must be empty");
    save_material_reference_packages(file, packages);
    const auto loaded = load_material_reference_packages(file);
    require(loaded.size() == 2 && loaded.at("a.rpak").modified == -20 && loaded.at("a.rpak").problems.size() == 1 &&
                loaded.at("b.rpak").groups.size() == 2 && loaded.at("b.rpak").groups[0].textures.size() == 2 &&
                loaded.at("b.rpak").groups[0].guid == 13,
            "The material library cache does not give back what was saved");
    std::ofstream(file, std::ios::binary | std::ios::trunc) << "{\"schema\":";
    require(load_material_reference_packages(file).empty(), "A damaged material library cache must be read again");
}
}
