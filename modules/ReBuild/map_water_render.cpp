// Original water top-face planning. No inherited compiler code or guessed flags.
#include "modules/ReBuild/map_water_format.hpp"
#include "modules/ReBuild/map_water_render.hpp"
#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

namespace rsr::map
{
bool plan_water_render_surfaces(std::span<const WaterRenderSource> sources, std::span<const CompileMaterial> materials,
                                WaterRenderPlan &out, std::string &error, std::size_t max_surfaces)
{
    error.clear();
    try
    {
        auto need = [](bool value, const char *why) {
            if (!value)
                throw std::runtime_error(why);
        };
        need(max_surfaces > 0, "Water render surface budget must be non-zero");
        need(!sources.empty() && sources.size() <= max_surfaces,
             "Water render source count exceeds its bounded budget");
        need(!materials.empty() && materials.size() <= water_format::u16_rows,
             "Water render material catalog must be non-empty and u16-addressable");
        WaterRenderPlan staged;
        staged.surfaces.reserve(sources.size());
        std::set<std::uint32_t> rows;
        for (const auto &source : sources)
        {
            // The object is the authoring entity; one entity owns several volumes (one per brush plus the dry
            // parts of a brush overlapping earlier water). The water row is the per-surface identity.
            need(source.object != 0, "Water render sources require nonzero object IDs");
            need(source.water_row < std::uint32_t(water_format::s16_max) && rows.insert(source.water_row).second,
                 "Water render sources require unique signed16-addressable water rows");
            need(source.texture_data_index < materials.size(),
                 "Water surface texture-data index is outside the material catalog");
            const auto &material = materials[source.texture_data_index];
            need(!material.name.empty(), "Water material name is missing");
            need(material.width && material.height && true, "Water material dimensions are invalid");
            need(std::all_of(material.name.begin(), material.name.end(),
                             [](unsigned char c) { return c >= 32 && c != 127; }),
                 "Water material name contains a control character");
            const auto &a = source.bounds.minimum;
            const auto &b = source.bounds.maximum;
            const double coordinates[] = {a.x, a.y, a.z, b.x, b.y, b.z};
            for (double value : coordinates)
                need(std::isfinite(value) && std::abs(value) <= 1e7 && double(float(value)) == value,
                     "Water render bounds must be exact finite float32 values within world limits");
            need(a.x < b.x && a.y < b.y && a.z < b.z, "Water render volume must have positive extent on all axes");
            // Positive-volume overlap must not silently produce duplicated water
            // layers, mismatched cell identities, or ambiguous underwater state.
            for (std::size_t prior_index = 0; prior_index < staged.surfaces.size(); ++prior_index)
            {
                const auto &prior = sources[prior_index];
                need(!(a.x < prior.bounds.maximum.x && b.x > prior.bounds.minimum.x && a.y < prior.bounds.maximum.y &&
                       b.y > prior.bounds.minimum.y && a.z < prior.bounds.maximum.z && b.z > prior.bounds.minimum.z),
                     "Overlapping water render volumes require a verified partition policy");
            }
            WaterRenderSurface surface;
            surface.object = source.object;
            surface.water_row = source.water_row;
            surface.texture_data_index = source.texture_data_index;
            const Vec3 corners[] = {{a.x, a.y, b.z}, {b.x, a.y, b.z}, {b.x, b.y, b.z}, {a.x, b.y, b.z}};
            for (std::size_t i = 0; i < 4; ++i)
            {
                surface.vertices[i].position = corners[i];
                surface.vertices[i].normal = {0, 0, 1};
                surface.vertices[i].uv = {corners[i].x / material.width, corners[i].y / material.height};
            }
            staged.surfaces.push_back(std::move(surface));
        }
        staged.unresolved = {
            "Native water surface mesh/material vertex declaration and draw classification remain unverified",
            "Opaque/translucent LevelInfo boundaries must be established before native water mesh emission",
            "Leaf-water row DWORD+4 requires a verified or preserved source profile",
            "Material/shader/texture providers and above/below-water rendering require engine validation"};
        out = std::move(staged);
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
bool water_native_draw_indices(const WaterRenderSurface &surface, std::array<std::uint16_t, 6> &out,
                               std::string &error)
{
    error.clear();
    std::array<std::uint16_t, 6> native{};
    for (std::size_t t = 0; t < surface.indices.size(); t += 3)
    {
        const auto a = surface.indices[t], b = surface.indices[t + 1], c = surface.indices[t + 2];
        if (a >= surface.vertices.size() || b >= surface.vertices.size() || c >= surface.vertices.size())
        {
            error = "Water triangle index is outside its surface vertices";
            return false;
        }
        const auto &va = surface.vertices[a], &vb = surface.vertices[b], &vc = surface.vertices[c];
        const auto facing = dot(cross(vb.position - va.position, vc.position - va.position),
                                va.normal + vb.normal + vc.normal);
        if (!std::isfinite(facing) || facing == 0)
        {
            error = "Water triangle is degenerate or edge-on to its stored normal";
            return false;
        }
        // Positive: authored counterclockwise about the normal, so swap to the native clockwise order.
        native[t] = a;
        native[t + 1] = facing > 0 ? c : b;
        native[t + 2] = facing > 0 ? b : c;
    }
    out = native;
    return true;
}
bool plan_water_render_surfaces(const CompileResult &scene, WaterRenderPlan &out, std::string &error,
                                std::size_t max_surfaces)
{
    if (!scene.success)
    {
        error = "Cannot plan water rendering for an unsuccessful compilation";
        return false;
    }

    std::vector<WaterRenderSource> sources;
    sources.reserve(scene.water_volumes.size());
    for (const auto &volume : scene.water_volumes)
        sources.push_back({volume.object, volume.bounds, static_cast<std::uint32_t>(sources.size()), volume.material});
    return plan_water_render_surfaces(sources, scene.materials, out, error, max_surfaces);
}
}
