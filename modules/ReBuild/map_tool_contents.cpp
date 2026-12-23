#include "modules/ReBuild/map_tool_contents.hpp"
#include "formats/map_material_audit.hpp"
#include "foundation/load_trace.hpp"
#include "foundation/map_data_profile.hpp"
#include <charconv>
#include <map>

namespace rsr::map
{
namespace
{
struct Profile
{
    std::map<std::string, ToolContents, std::less<>> surfaces;
    StairRules stairs;
};
const Profile &profile()
{
    static const Profile loaded = [] {
        Profile p;
        rapidjson::Document doc;
        constexpr const char *file = "rebuild/tool-surface-contents.json";
        if (!data_profile::load(file, "resource-tool-surface-contents-v1", doc) || !doc.HasMember("surfaces") ||
            !doc["surfaces"].IsArray())
        {
            load_trace(std::string("clip surfaces collide as solids and stairs get no ramp: ") + file +
                       " is missing or unreadable");
            return p;
        }
        for (const auto &row : doc["surfaces"].GetArray())
        {
            ToolContents tool;
            bool ok = row.IsObject() && row.HasMember("material") && row["material"].IsString() &&
                      row.HasMember("contents") && row["contents"].IsString();
            if (ok)
            {
                const std::string_view text(row["contents"].GetString(), row["contents"].GetStringLength());
                const auto digits = text.starts_with("0x") ? text.substr(2) : text;
                const auto r = std::from_chars(digits.data(), digits.data() + digits.size(), tool.contents, 16);
                ok = r.ec == std::errc{} && r.ptr == digits.data() + digits.size() && tool.contents;
            }
            if (!ok)
            {
                load_trace(std::string(file) + ": a surface without a material or a hexadecimal contents mask was "
                                               "skipped");
                continue;
            }
            tool.surface_from_below = row.HasMember("surface_from_below") && row["surface_from_below"].IsBool() &&
                                      row["surface_from_below"].GetBool();
            p.surfaces.insert_or_assign(row["material"].GetString(), tool);
        }
        if (doc.HasMember("stairs") && doc["stairs"].IsObject())
        {
            const auto &s = doc["stairs"];
            if (s.HasMember("ramp_material") && s["ramp_material"].IsString() &&
                p.surfaces.contains(std::string_view(s["ramp_material"].GetString())))
                p.stairs.ramp_material = s["ramp_material"].GetString();
            if (s.HasMember("step_height") && s["step_height"].IsNumber())
                p.stairs.step_height = s["step_height"].GetDouble();
        }
        if (p.stairs.ramp_material.empty())
            load_trace(std::string("stairs get no ramp: ") + file + " names no clip surface for it");
        return p;
    }();
    return loaded;
}
} // namespace
const ToolContents *tool_contents(std::string_view material)
{
    const auto name = world_material_tool_name(material);
    if (name.empty())
        return nullptr;
    const auto &surfaces = profile().surfaces;
    const auto found = surfaces.find(name);
    return found == surfaces.end() ? nullptr : &found->second;
}
const StairRules &stair_rules()
{
    return profile().stairs;
}
} // namespace rsr::map
