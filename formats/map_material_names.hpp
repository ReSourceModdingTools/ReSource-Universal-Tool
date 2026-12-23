#pragma once
// Material path forms from foundation/profiles/rebuild/material-names.json (resource-material-names-v1):
// RPAK asset prefixes/suffixes, BSP/VPK source prefixes/suffixes and the world-surface families.
#include "foundation/rb_profile.hpp"
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
namespace rsr::map
{
struct MapMaterialNames
{
    std::vector<std::string> prefixes, suffixes, source_prefixes, source_suffixes;
    std::string packed, world_family, legacy_world_family;
    std::string asset_prefix() const { return prefixes.empty() ? std::string{} : prefixes.front(); }
    std::string world_suffix() const { return "_" + world_family; }
    std::string legacy_world_suffix() const { return "_" + legacy_world_family; }
    // "material/<key>_<family>.rpak"
    std::string packed_path(std::string_view key, std::string_view family) const
    {
        return asset_prefix() + std::string(key) + "_" + std::string(family) + packed;
    }
    static bool strip_front(std::string &s, const std::vector<std::string> &list)
    {
        for (const auto &p : list)
            if (!p.empty() && s.starts_with(p))
            {
                s.erase(0, p.size());
                return true;
            }
        return false;
    }
    static bool strip_back(std::string &s, std::string_view x)
    {
        if (x.empty() || !s.ends_with(x))
            return false;
        s.resize(s.size() - x.size());
        return true;
    }
    // Removes every leading BSP/VPK source prefix (textures/, materials/) and then an RPAK asset prefix.
    std::string source_key(std::string s) const
    {
        while (strip_front(s, source_prefixes))
        {
        }
        strip_front(s, prefixes);
        for (const auto &x : source_suffixes)
            if (strip_back(s, x))
                break;
        return s;
    }
};
inline const MapMaterialNames &map_material_names()
{
    static const MapMaterialNames names = [] {
        namespace P = rb_profile;
        const auto *root = rb_profile_json("rebuild/material-names.json");
        if (!root || P::text(*root, "schema") != "resource-material-names-v1")
            throw std::runtime_error("rebuild/material-names.json is missing or has the wrong schema");
        MapMaterialNames n;
        n.prefixes = P::strings(P::member(root, "strip_prefixes"));
        n.suffixes = P::strings(P::member(root, "strip_suffixes"));
        n.source_prefixes = P::strings(P::member(root, "source_prefixes"));
        n.source_suffixes = P::strings(P::member(root, "source_suffixes"));
        n.packed = std::string(P::text(*root, "packed_suffix"));
        n.world_family = std::string(P::text(*root, "world_family"));
        n.legacy_world_family = std::string(P::text(*root, "legacy_world_family"));
        if (n.prefixes.empty() || n.packed.empty() || n.world_family.empty() || n.legacy_world_family.empty())
            throw std::runtime_error(
                "rebuild/material-names.json lacks asset prefixes, packed suffix or world families");
        return n;
    }();
    return names;
}
}
