// Original source-derived renderer intervals; no third-party implementation.
#include "modules/ReBuild/map_bsp_source_categories.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <set>
#include <stdexcept>
namespace rsr::map
{
namespace
{
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
std::uint32_t word(std::span<const std::uint8_t> b, std::size_t p)
{
    need(p <= b.size() && 4 <= b.size() - p, "Truncated source render category record");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
std::span<const std::uint8_t> lump(std::span<const std::uint8_t> b, unsigned id)
{
    const auto at = 16 + id * 16, offset = word(b, at), size = word(b, at + 4);
    need(!word(b, at + 12) && offset <= b.size() && size <= b.size() - offset,
         "Compressed or out-of-range source category lump");
    return b.subspan(offset, size);
}
unsigned category(std::uint32_t mesh, const SourceWorldRenderCategories &c)
{
    unsigned out = 0;
    while (out < 3 && mesh >= c.source_boundaries[out])
        ++out;
    return out;
}
}
bool read_source_world_render_categories(std::span<const std::uint8_t> bytes, const BspSourceRenderBindings &bindings,
                                         SourceWorldRenderCategories &output, std::string &error)
{
    error.clear();
    try
    {
        need(bindings.ready() && bool(bindings.source_attributes()) && bytes.size() >= 2064 &&
                 bytes.size() <= 0x7fffffffu,
             "Source category input/binding invalid");
        const auto &attrs = *bindings.source_attributes();
        need(word(bytes, 0) == 0x50534272 && word(bytes, 4) == 37 && word(bytes, 12) == 127 &&
                 attrs.source_version == 37 && bytes.size() == attrs.source_bytes &&
                 sha256_hex(bytes) == attrs.source_sha256,
             "Source category BSP differs from exact imported source identity");
        const auto level = lump(bytes, 123), models = lump(bytes, 14);
        need(level.size() == 28 && models.size() >= 32 && models.size() % 32 == 0,
             "Unsupported Source37 LevelInfo/model extent");
        SourceWorldRenderCategories out;
        out.source_sha256 = attrs.source_sha256;
        out.level_info_sha256 = sha256_hex(level);
        out.source_first_mesh = word(models, 24);
        out.source_mesh_count = word(models, 28);
        need(out.source_first_mesh <= 65535 && out.source_mesh_count &&
                 out.source_mesh_count <= 65535 - out.source_first_mesh,
             "Source world mesh interval exceeds bounded admission");
        for (unsigned i = 0; i < 3; ++i)
            out.source_boundaries[i] = word(level, i * 4);
        need(out.source_first_mesh <= out.source_boundaries[0] &&
                 out.source_boundaries[0] <= out.source_boundaries[1] &&
                 out.source_boundaries[1] <= out.source_boundaries[2] &&
                 out.source_boundaries[2] <= out.source_first_mesh + out.source_mesh_count,
             "Source renderer intervals are nonmonotone or exceed world model");
        std::set<std::uint32_t> seen;
        for (const auto &mesh : attrs.meshes)
            need(mesh.source_mesh >= out.source_first_mesh &&
                     mesh.source_mesh < out.source_first_mesh + out.source_mesh_count &&
                     seen.insert(mesh.source_mesh).second,
                 "Source category mesh association is duplicate/outside world model");
        need(seen.size() == out.source_mesh_count, "Source category admission requires complete world-mesh coverage");
        output = std::move(out);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool map_source_world_render_categories(const BspSourceRenderBindings &bindings, const bsp::GeometryInfo &geometry,
                                        const SourceWorldRenderCategories &source, SourceWorldRenderCategories &output,
                                        std::string &error)
{
    error.clear();
    try
    {
        need(bindings.ready() && bindings.source_attributes() &&
                 bindings.source_attributes()->source_sha256 == source.source_sha256 && !geometry.meshes.empty() &&
                 geometry.meshes.size() <= 65535,
             "Source target category binding invalid");
        auto out = source;
        out.target_categories.clear();
        out.target_boundaries = {};
        std::array<std::uint32_t, 4> counts{};
        std::size_t cursor = 0;
        unsigned previous = 0;
        for (const auto &mesh : geometry.meshes)
        {
            need(mesh.first_triangle == cursor && mesh.triangle_count && cursor < bindings.triangles_view().size() &&
                     mesh.triangle_count <= bindings.triangles_view().size() - cursor,
                 "Target category mesh triangle interval differs from binding");
            const auto owner = bindings.triangles_view()[cursor].mesh_binding;
            need(owner < bindings.meshes_view().size(), "Invalid source category object owner");
            const auto &associated = bindings.meshes_view()[owner];
            need(associated.attribute_mesh < bindings.source_attributes()->meshes.size(),
                 "Invalid source category attribute owner");
            const auto &attrs = bindings.source_attributes()->meshes[associated.attribute_mesh];
            const auto current = category(attrs.source_mesh, source);
            need(current >= previous,
                 "Target object order crosses source renderer categories; explicit stable source order required");
            previous = current;
            for (std::size_t t = 0; t < mesh.triangle_count; ++t)
                need(bindings.triangles_view()[cursor + t].mesh_binding == owner,
                     "Target render batch merges independent source objects");
            out.target_categories.push_back(std::uint8_t(current));
            ++counts[current];
            cursor += mesh.triangle_count;
        }
        need(cursor == bindings.triangles_view().size(), "Source category mapping omitted triangle bindings");
        for (unsigned i = 0; i < 3; ++i)
            out.target_boundaries[i] = counts[i] + (i ? out.target_boundaries[i - 1] : 0);
        output = std::move(out);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_source_world_render_categories(const SourceWorldRenderCategories &c, const bsp::Container &image,
                                             std::string &error)
{
    error.clear();
    try
    {
        const auto &level = image.lumps[123].bytes;
        const auto &model = image.lumps[14].bytes;
        need(level.size() == 36 && model.size() == 64 &&
                 image.lumps[80].bytes.size() == c.target_categories.size() * 28 && word(model, 24) == 0 &&
                 word(model, 28) == c.target_categories.size(),
             "Target category/model extent invalid");
        for (unsigned i = 0; i < 3; ++i)
            need(word(level, i * 4) == c.target_boundaries[i],
                 "Target LevelInfo renderer interval differs from source-derived categories");
        need(word(level, 12) == ((c.target_boundaries[2] + 63u) & ~63u),
             "Target prop namespace does not use cell-visible render prefix");
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
