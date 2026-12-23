// Planner for the S3 material lookup.
#include "foundation/map_material_binding.hpp"
#include "foundation/guid.hpp"
#include "formats/map_material_names.hpp"
#include <algorithm>
#include <stdexcept>
#include <unordered_map>

namespace rsr::map
{
namespace
{
std::string required_key(std::string_view input)
{
    if (input.empty() || input.size() > 4096)
        throw std::runtime_error("Material name must contain 1..4096 bytes");
    const auto name = world_material_name(input);
    std::string path;
    path.reserve(name.size());
    for (unsigned char c : name)
    {
        if (c == '\\')
            c = '/';
        if (c >= 'A' && c <= 'Z')
            c = static_cast<unsigned char>(c - 'A' + 'a');
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '/'))
            throw std::runtime_error(
                "Material binding admits ASCII letters, digits, underscore, hyphen and path separators; use a clean "
                "extension-free material name");
        path.push_back(static_cast<char>(c));
    }
    if (path.front() == '/' || path.back() == '/' || path.find("//") != std::string::npos)
        throw std::runtime_error("Material binding rejects absolute, empty-component and special // paths");
    if (path.starts_with("material/") || path.starts_with("materials/"))
        throw std::runtime_error("BSP texture names must omit the material/ or materials/ asset prefix");
    constexpr std::string_view suffixes[] = {"_rgdu", "_rgdp", "_rgdc", "_sknu", "_sknp",
                                             "_sknc", "_wldu", "_wldc", "_ptcu", "_ptcs"};
    for (auto suffix : suffixes)
        if (path.ends_with(suffix) && suffix != "_wldc")
            throw std::runtime_error(
                "it is a " + std::string(suffix) +
                " type material, but world surfaces (brushes, terrain, water) load only world (_wldc) materials. Select "
                "the surfaces that use it in ReBuild and choose a world material");
    if (!path.ends_with("_wldc"))
        path += "_wldc";
    path = "material/" + path + ".rpak";
    if (path.size() > 1023)
        throw std::runtime_error("World material asset key exceeds the native 1023-byte lookup limit");
    return path;
}
}
std::string world_material_name(std::string_view input)
{
    std::string name(input);
    for (auto &c : name)
        c = c == '\\' ? '/' : (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    const auto &forms = map_material_names();
    if (!MapMaterialNames::strip_back(name, forms.packed))
        return std::string(input);
    MapMaterialNames::strip_front(name, forms.prefixes);
    MapMaterialNames::strip_back(name, forms.world_suffix());
    return name;
}
bool plan_world_material_bindings(std::span<const std::string> names, WorldMaterialBindingPlan &out, std::string &error)
{
    error.clear();
    try
    {
        if (names.empty() || names.size() > 2048)
            throw std::runtime_error("World material plan requires 1..2048 texture names");
        WorldMaterialBindingPlan staged;
        staged.requirements.reserve(names.size());
        std::unordered_map<std::uint64_t, std::string> identities;
        for (std::size_t index = 0; index < names.size(); ++index)
        {
            std::string path;
            try
            {
                path = required_key(names[index]);
            }
            catch (const std::exception &e)
            {
                throw std::runtime_error("Material \"" + names[index] + "\": " + e.what());
            }
            auto guid = string_to_guid(path);
            auto [prior, inserted] = identities.emplace(guid, path);
            if (!inserted && prior->second != path)
                throw std::runtime_error("Different world material asset paths produce the same GUID");
            staged.requirements.push_back({index, names[index], std::move(path), guid, false});
        }
        staged.warnings.push_back(
            "Native world loading requests type7 (_wldc), even for the unlit vertex route; unlit vertex layout alone "
            "does not establish shader compatibility.");
        staged.warnings.push_back(
            "A package containing this GUID is offline provider evidence only; runtime residency, dependency "
            "completion and intended rendering remain unverified.");
        out = std::move(staged);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
void test_map_material_binding()
{
    auto need = [](bool pass, const char *why) {
        if (!pass)
            throw std::runtime_error(why);
    };
    std::string error;
    WorldMaterialBindingPlan plan;
    std::vector<std::string> names = {"WORLD\\STONE", "world/stone_wldc", "tools/toolsclip"};
    need(plan_world_material_bindings(names, plan, error), "World material normal-route plan failed");
    need(plan.requirements.size() == 3 && plan.requirements[0].asset_path == "material/world/stone_wldc.rpak" &&
             plan.requirements[0].guid == string_to_guid("material\\world\\stone_wldc.rpak"),
         "World material key or native GUID mismatch");
    need(plan.requirements[0].guid == plan.requirements[1].guid && plan.requirements[2].texture_index == 2 &&
             !plan.requirements[0].qualified,
         "World material suffix reuse or texture routing failed");
    need(world_material_name("Material\\World\\Stone_wldc.rpak") == "world/stone" &&
             world_material_name("tools/toolsclip") == "tools/toolsclip",
         "Packed material name reduction failed");
    auto previous = plan.requirements[0].asset_path;
    for (auto bad : {"", "//material/world/stone_wldu.rpak", "/world/stone", "world//stone", "../stone",
                     "material/world/stone_rgdu.rpak", "world/stone_wldu", "materials/world/stone", "world/stone "})
    {
        std::vector<std::string> invalid = {"world/valid", bad};
        need(!plan_world_material_bindings(invalid, plan, error) && !error.empty() && plan.requirements.size() == 3 &&
                 plan.requirements[0].asset_path == previous,
             "World material rejection was not atomic");
    }
    std::vector<std::string> boundary = {std::string(1004, 'a')};
    need(plan_world_material_bindings(boundary, plan, error) && plan.requirements[0].asset_path.size() == 1023,
         "Native world key boundary incorrectly rejected");
    boundary[0] += 'a';
    need(!plan_world_material_bindings(boundary, plan, error), "Native world key truncation was admitted");
    need(!plan_world_material_bindings(std::vector<std::string>(2049, "world/stone"), plan, error),
         "World texture-count overflow admitted");
}
}
