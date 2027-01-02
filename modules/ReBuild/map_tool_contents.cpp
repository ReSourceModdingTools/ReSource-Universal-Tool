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
    std::map<std::string, std::string, std::less<>> about;
    std::string about_other;
    StairRules stairs;
    WorldShell shell;
};
bool hexadecimal(const rapidjson::Value &row, const char *key, std::uint32_t &out)
{
    if (!row.HasMember(key) || !row[key].IsString())
        return false;
    const std::string_view text(row[key].GetString(), row[key].GetStringLength());
    const auto digits = text.starts_with("0x") ? text.substr(2) : text;
    const auto r = std::from_chars(digits.data(), digits.data() + digits.size(), out, 16);
    return r.ec == std::errc{} && r.ptr == digits.data() + digits.size() && out;
}
const Profile &profile()
{
    static const Profile loaded = [] {
        Profile p;
        rapidjson::Document doc;
        constexpr const char *file = "rebuild/tool-surface-contents.json";
        if (!data_profile::load(file, "resource-tool-surface-contents-v1", doc) || !doc.HasMember("surfaces") ||
            !doc["surfaces"].IsArray())
        {
            load_trace(std::string("clip surfaces collide as solids, stairs get no ramp and worlds stay open: ") + file +
                       " is missing or unreadable");
            return p;
        }
        for (const auto &row : doc["surfaces"].GetArray())
        {
            ToolContents tool;
            if (!row.IsObject() || !row.HasMember("material") || !row["material"].IsString() ||
                !hexadecimal(row, "contents", tool.contents))
            {
                load_trace(std::string(file) + ": a surface without a material or a hexadecimal contents mask was "
                                               "skipped");
                continue;
            }
            tool.surface_from_below = row.HasMember("surface_from_below") && row["surface_from_below"].IsBool() &&
                                      row["surface_from_below"].GetBool();
            p.surfaces.insert_or_assign(row["material"].GetString(), tool);
        }
        if (doc.HasMember("about") && doc["about"].IsArray())
            for (const auto &row : doc["about"].GetArray())
                if (row.IsObject() && row.HasMember("material") && row["material"].IsString() &&
                    row.HasMember("about") && row["about"].IsString())
                    p.about.insert_or_assign(row["material"].GetString(), row["about"].GetString());
        if (doc.HasMember("about_other") && doc["about_other"].IsString())
            p.about_other = doc["about_other"].GetString();
        if (doc.HasMember("stairs") && doc["stairs"].IsObject())
        {
            const auto &s = doc["stairs"];
            if (s.HasMember("ramp_material") && s["ramp_material"].IsString() &&
                p.surfaces.contains(std::string_view(s["ramp_material"].GetString())))
                p.stairs.ramp_material = s["ramp_material"].GetString();
            if (s.HasMember("step_height") && s["step_height"].IsNumber())
                p.stairs.step_height = s["step_height"].GetDouble();
        }
        if (doc.HasMember("world_shell") && doc["world_shell"].IsObject())
        {
            const auto &s = doc["world_shell"];
            WorldShell shell;
            std::uint32_t flags = 0;
            if (s.HasMember("material") && s["material"].IsString() && hexadecimal(s, "contents", shell.contents) &&
                hexadecimal(s, "surface_flags", flags) && flags <= 0xffff && s.HasMember("surface_id") &&
                s["surface_id"].IsUint() && s["surface_id"].GetUint() <= 0xff && s.HasMember("coordinate_limit") &&
                s["coordinate_limit"].IsNumber() && s["coordinate_limit"].GetDouble() > 0)
            {
                shell.material = s["material"].GetString();
                shell.surface_flags = static_cast<std::uint16_t>(flags);
                shell.surface_id = static_cast<std::uint8_t>(s["surface_id"].GetUint());
                shell.coordinate_limit = s["coordinate_limit"].GetDouble();
                p.shell = std::move(shell);
            }
        }
        if (p.shell.material.empty())
            load_trace(std::string("worlds stay open: ") + file + " has no complete world_shell");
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
const std::string &tool_about(std::string_view material)
{
    const auto &p = profile();
    if (const auto own = p.about.find(material); own != p.about.end())
        return own->second;
    const auto found = p.about.find(world_material_tool_name(material));
    return found == p.about.end() ? p.about_other : found->second;
}
const StairRules &stair_rules()
{
    return profile().stairs;
}
const WorldShell &world_shell()
{
    return profile().shell;
}
} // namespace rsr::map
