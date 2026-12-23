// Original validated BSP-to-preview projection. Never changes the map document.
#include "modules/ReBuild/map_baked_scene.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <limits>
namespace rsr::map
{
namespace
{
void need(bool good, const char *why)
{
    if (!good)
        throw Error(why);
}
void cancel(const BakedPreviewOptions &o)
{
    need(!o.cancel || !o.cancel->load(std::memory_order_relaxed), "Baked scene loading cancelled");
}
std::uint16_t u16(const std::vector<std::uint8_t> &b, std::size_t p)
{
    return std::uint16_t(b.at(p)) | std::uint16_t(b.at(p + 1)) << 8;
}
std::uint32_t u32(const std::vector<std::uint8_t> &b, std::size_t p)
{
    return u16(b, p) | (std::uint32_t(u16(b, p + 2)) << 16);
}
float f32(const std::vector<std::uint8_t> &b, std::size_t p)
{
    return std::bit_cast<float>(u32(b, p));
}
void admit(const BakedPreviewOptions &o, std::size_t size)
{
    need(o.memory_budget >= 1024 * 1024 && o.source_limit >= 4096, "Invalid baked scene resource bounds");
    need(size >= 16 && size <= o.source_limit && size <= o.memory_budget / 8,
         "Baked scene source exceeds its bounded memory admission");
    cancel(o);
}
void project(const bsp::Container &source, BakedSceneSnapshot &out, std::string &error, BakedPreviewOptions o)
{
    std::size_t size = 16 + 128 * 16;
    for (const auto &l : source.lumps)
    {
        need(l.bytes.size() <= o.source_limit && size <= o.source_limit - l.bytes.size(),
             "Baked scene source exceeds limit");
        size += l.bytes.size();
    }
    admit(o, size);
    BakedLightingPreview lighting;
    if (!decode_baked_lighting_preview(source, lighting, error, o))
        throw Error(error);
    const auto &meshes = source.lumps[0x50].bytes;
    const auto &sorts = source.lumps[0x52].bytes;
    const auto &native = source.lumps[0x49].bytes;
    const auto &indices = source.lumps[0x4f].bytes;
    const auto &positions = source.lumps[3].bytes;
    const auto &normals = source.lumps[0x1e].bytes;
    const auto geometry_bytes = lighting.charts.size() * 3 * sizeof(BakedSceneVertex);
    // The decoded charts cover the lit solid meshes, which come first in the mesh table.
    const std::size_t baked_meshes = lighting.charts.empty() ? 0 : std::size_t(lighting.charts.back().mesh) + 1;
    need(lighting.retained_bytes + geometry_bytes + size * 6 <= o.memory_budget,
         "Baked scene decoded staging exceeds memory budget");
    const auto &names = source.lumps[0x0f].bytes;
    const auto &textures = source.lumps[2].bytes;
    need(textures.size() % 16 == 0 && textures.size() / 16 <= 2048, "Baked scene material table invalid");
    std::vector<std::string> surfaces;
    surfaces.reserve(textures.size() / 16);
    for (std::size_t p = 0; p < textures.size(); p += 16)
    {
        cancel(o);
        const auto at = u32(textures, p);
        need(at < names.size(), "Baked scene material name offset invalid");
        auto end = std::find(names.begin() + at, names.end(), std::uint8_t(0));
        need(end != names.end(), "Baked scene material name is unterminated");
        surfaces.emplace_back(names.begin() + at, end);
        for (auto &c : surfaces.back())
            if (c == '\\')
                c = '/';
    }
    BakedSceneSnapshot staged;
    staged.lighting = std::move(lighting);
    // Only the opaque world meshes drawn below bind through the world (_wldc) lookup. Decal (and other overlay)
    // texdata draw their own material family, so they are not planned as world materials; their rows keep the
    // name with no asset binding.
    {
        std::vector<bool> world(surfaces.size());
        for (std::size_t m = 0; m < baked_meshes; ++m)
        {
            const auto sp = std::size_t(u16(meshes, m * 28 + 22)) * 12;
            need(sp + 12 <= sorts.size(), "Baked scene mesh sort reference invalid");
            const auto material = std::size_t(u16(sorts, sp));
            need(material < surfaces.size(), "Baked scene mesh material reference invalid");
            world[material] = true;
        }
        std::vector<std::string> planned;
        std::vector<std::size_t> rows;
        for (std::size_t i = 0; i < surfaces.size(); ++i)
            if (world[i])
            {
                planned.push_back(surfaces[i]);
                rows.push_back(i);
            }
        WorldMaterialBindingPlan plan;
        if (!planned.empty() && !plan_world_material_bindings(planned, plan, error))
            throw Error(error);
        staged.materials.warnings = std::move(plan.warnings);
        staged.materials.requirements.resize(surfaces.size());
        for (std::size_t i = 0; i < surfaces.size(); ++i)
            staged.materials.requirements[i] = {i, surfaces[i], {}, 0, false};
        for (std::size_t k = 0; k < rows.size(); ++k)
        {
            plan.requirements[k].texture_index = rows[k];
            staged.materials.requirements[rows[k]] = std::move(plan.requirements[k]);
        }
    }
    staged.vertices.reserve(staged.lighting.charts.size() * 3);
    staged.bounds = {{INFINITY, INFINITY, INFINITY}, {-INFINITY, -INFINITY, -INFINITY}};
    for (std::size_t m = 0; m < baked_meshes; ++m)
    {
        cancel(o);
        const auto mp = m * 28, sp = std::size_t(u16(meshes, mp + 22)) * 12;
        // Vertex = sort vertex offset + u16 index. The engine never adds the mesh's first vertex.
        const auto base = std::size_t(u32(sorts, sp + 8)), first_index = std::size_t(u32(meshes, mp));
        BakedSceneRange range;
        range.first = std::uint32_t(staged.vertices.size());
        range.material = u16(sorts, sp);
        range.page = u16(sorts, sp + 2);
        range.count = std::uint32_t(u16(meshes, mp + 4)) * 3;
        need(range.material < surfaces.size() && range.page < staged.lighting.pages.size(),
             "Baked scene material/page reference invalid");
        for (std::size_t v = 0; v < range.count; ++v)
        {
            if ((v & 4095) == 0)
                cancel(o);
            const auto at = (base + u16(indices, (first_index + v) * 2)) * 32;
            const auto pi = std::size_t(u32(native, at)) * 12, ni = std::size_t(u32(native, at + 4)) * 12;
            BakedSceneVertex vertex;
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                vertex.position[axis] = f32(positions, pi + axis * 4);
                vertex.normal[axis] = f32(normals, ni + axis * 4);
            }
            for (unsigned axis = 0; axis < 2; ++axis)
            {
                vertex.uv[axis] = f32(native, at + 8 + axis * 4);
                vertex.lightmap_uv[axis] = f32(native, at + 20 + axis * 4);
            }
            const auto p = Vec3{vertex.position[0], vertex.position[1], vertex.position[2]};
            staged.bounds.minimum = {std::min(staged.bounds.minimum.x, p.x), std::min(staged.bounds.minimum.y, p.y),
                                     std::min(staged.bounds.minimum.z, p.z)};
            staged.bounds.maximum = {std::max(staged.bounds.maximum.x, p.x), std::max(staged.bounds.maximum.y, p.y),
                                     std::max(staged.bounds.maximum.z, p.z)};
            staged.vertices.push_back(vertex);
        }
        staged.ranges.push_back(range);
    }
    need(!staged.vertices.empty() && staged.vertices.size() == staged.lighting.charts.size() * 3,
         "Baked scene triangle projection differs from validated charts");
    staged.omitted_meshes = meshes.size() / 28 - staged.ranges.size();
    staged.lighting.retained_bytes += geometry_bytes + staged.ranges.size() * sizeof(BakedSceneRange);
    cancel(o);
    out = std::move(staged);
}
}
bool decode_baked_scene(const bsp::Container &source, BakedSceneSnapshot &output, std::string &error,
                        BakedPreviewOptions o)
{
    error.clear();
    try
    {
        o = resolve_baked_preview_options(o);
        BakedSceneSnapshot staged;
        project(source, staged, error, o);
        output = std::move(staged);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool load_baked_scene(const std::filesystem::path &path, BakedSceneSnapshot &output, std::string &error,
                      BakedPreviewOptions o)
{
    error.clear();
    try
    {
        o = resolve_baked_preview_options(o);
        need(!path.empty(), "Choose a baked BSP file");
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        need(bool(input), "Cannot open baked BSP source");
        const auto end = input.tellg();
        need(end >= 16, "Baked BSP is truncated");
        admit(o, std::size_t(end));
        Bytes bytes(static_cast<std::size_t>(end));
        input.seekg(0);
        for (std::size_t at = 0; at < bytes.size();)
        {
            cancel(o);
            const auto count = std::min<std::size_t>(65536, bytes.size() - at);
            input.read(reinterpret_cast<char *>(bytes.data() + at), std::streamsize(count));
            need(std::size_t(input.gcount()) == count, "Baked BSP changed or truncated during read");
            at += count;
        }
        need(input.peek() == std::char_traits<char>::eof(), "Baked BSP grew during read");
        bsp::Container source;
        if (!bsp::parse_container(bytes, source, error))
            return false;
        BakedSceneSnapshot staged;
        project(source, staged, error, o);
        staged.lighting.source_sha256 = sha256_hex(bytes);
        staged.lighting.source_path = path_text(path);
        cancel(o);
        output = std::move(staged);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
