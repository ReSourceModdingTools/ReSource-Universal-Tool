// Original bounded atlas inspection; uses our independently validated S3 writer.
#include "modules/ReBuild/map_baked_preview.hpp"
#include "formats/map_baked_lighting.hpp"
#include "foundation/map_apex_worldlights.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>
namespace rsr::map
{
namespace
{
constexpr std::size_t mib = 1024u * 1024u;
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
void cancellation(const BakedPreviewOptions &o)
{
    need(!o.cancel || !o.cancel->load(std::memory_order_relaxed), "Baked-lighting preview cancelled");
}
void options(const BakedPreviewOptions &o)
{
    need(o.memory_budget >= mib && o.source_limit >= 4096 && o.max_triangles && o.max_texels,
         "Invalid baked-preview resource limits");
    cancellation(o);
}
std::uint16_t word(const std::vector<std::uint8_t> &b, std::size_t p)
{
    return std::uint16_t(b.at(p)) | std::uint16_t(b.at(p + 1)) << 8;
}
std::uint32_t dword(const std::vector<std::uint8_t> &b, std::size_t p)
{
    return word(b, p) | (std::uint32_t(word(b, p + 2)) << 16);
}
float scalar(const std::vector<std::uint8_t> &b, std::size_t p)
{
    return std::bit_cast<float>(dword(b, p));
}
void decode(const bsp::Container &source, BakedLightingPreview &result, const BakedPreviewOptions &o)
{
    options(o);
    std::size_t source_bytes = 16 + 128 * 16;
    for (const auto &lump : source.lumps)
    {
        need(source_bytes <= o.source_limit && lump.bytes.size() <= o.source_limit - source_bytes,
             "Baked-preview source exceeds selected byte limit");
        source_bytes += lump.bytes.size();
    }
    const auto &headers = source.lumps[0x53].bytes;
    const auto &pixels = source.lumps[0x62].bytes;
    const auto &meshes = source.lumps[0x50].bytes;
    const auto &sorts = source.lumps[0x52].bytes;
    const auto &vertices = source.lumps[0x49].bytes;
    const auto &indices = source.lumps[0x4f].bytes;
    const auto &format = lightmap_format();
    need(!headers.empty() && headers.size() % 8 == 0 && headers.size() / 8 <= format.max_pages,
         "Baked-preview page descriptor stride/count invalid");
    need(meshes.size() % 28 == 0 && sorts.size() % 12 == 0 && vertices.size() % 32 == 0,
         "Baked-preview geometry descriptor stride invalid");
    const auto first_sort = std::size_t(word(meshes, 22)) * 12;
    const auto original_pages = word(sorts, first_sort + 2);
    need(original_pages <= headers.size() / 8, "Baked first page exceeds atlas");
    // Lit solid meshes come first, as in validate_baked_candidate. Several of them can share a sort and a page.
    std::size_t baked_meshes = 0;
    while (baked_meshes < meshes.size() / 28 && (dword(meshes, baked_meshes * 28 + 24) & 0x600u) == 0x200u &&
           word(sorts, std::size_t(word(meshes, baked_meshes * 28 + 22)) * 12 + 2) >= original_pages)
        ++baked_meshes;
    std::size_t triangles = 0, texels = 0;
    for (std::size_t p = 0; p < headers.size(); p += 8)
    {
        cancellation(o);
        const auto width = word(headers, p + 4), height = word(headers, p + 6);
        need(width && height && width <= format.max_page_dimension && height <= format.max_page_dimension,
             "Baked-preview page dimensions invalid");
        const auto count = std::size_t(width) * height;
        need(count <= o.max_texels - texels, "Baked-preview texel limit exceeded");
        texels += count;
    }
    for (std::size_t p = 0; p < baked_meshes * 28; p += 28)
    {
        const auto count = word(meshes, p + 4);
        need(count <= o.max_triangles - triangles, "Baked-preview triangle limit exceeded");
        triangles += count;
    }
    need(triangles, "This BSP has no supported baked solid prefix");
    // The standalone validator reconstructs a projection of the native geometry.
    // Admit source copy, projection vertices, encoded receipt and retained output
    // conservatively before invoking it or allocating the decoded atlas.
    const auto retained = texels * sizeof(std::array<float, 3>) + triangles * sizeof(BakedPreviewChart) +
                          headers.size() / 8 * sizeof(BakedPreviewPage) + 4096;
    const std::size_t copies = source.lumps[0x6b].bytes.size() == 16 ? 6 : 4;
    need(source_bytes <= o.memory_budget / copies && retained <= o.memory_budget - source_bytes * copies &&
             triangles <= ((o.memory_budget - source_bytes * copies - retained) / 60),
         "Baked-preview validation/decode exceeds selected memory budget");
    std::string error;
    if (!bsp::validate_authored_candidate(source, error))
        throw std::runtime_error(error);
    cancellation(o);
    BakedLightingPreview staged;
    staged.map_revision = source.map_revision;
    staged.source_bytes = source_bytes;
    staged.texels = texels;
    staged.retained_bytes = retained;
    staged.pages.reserve(headers.size() / 8);
    staged.charts.reserve(triangles);
    std::size_t offset = 0;
    std::vector<std::size_t> second_planes;
    for (std::size_t p = 0; p < headers.size(); p += 8)
    {
        cancellation(o);
        BakedPreviewPage page;
        page.width = word(headers, p + 4);
        page.height = word(headers, p + 6);
        page.baked_surface = p / 8 >= original_pages;
        const auto count = std::size_t(page.width) * page.height;
        page.linear.resize(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            if ((i & 4095) == 0)
                cancellation(o);
            const auto at = offset + i * 4;
            std::array<std::uint8_t, 4> sample = {pixels.at(at), pixels.at(at + 1), pixels.at(at + 2),
                                                  pixels.at(at + 3)};
            const auto decoded = decode_native_lightmap_color(sample);
            for (unsigned c = 0; c < 3; ++c)
                page.linear[i][c] = float(decoded[c]);
        }
        second_planes.push_back(offset + count * 4);
        offset += count * 8;
        staged.pages.push_back(std::move(page));
    }
    // The engine lights the second plane with the sun and sky ambient of the world light rows.
    Vec3 sun_direction{};
    std::array<double, 3> sun{}, sky{};
    const auto &lights = source.lumps[0x36].bytes;
    if (worldlights::valid(lights))
    {
        bool has_sun = false, has_sky = false;
        for (std::size_t i = 0; i < lights.size() / sizeof(worldlights::Record); ++i)
        {
            const auto r = worldlights::read(lights, i);
            if (r.type == 3 && !has_sun)
            {
                has_sun = true;
                sun_direction = {-double(r.direction[0]), -double(r.direction[1]), -double(r.direction[2])};
                sun = {r.rgb[0], r.rgb[1], r.rgb[2]};
            }
            else if (r.type == 5 && !has_sky)
            {
                has_sky = true;
                sky = {r.rgb[0], r.rgb[1], r.rgb[2]};
            }
        }
    }
    for (std::size_t mesh = 0; mesh < baked_meshes; ++mesh)
    {
        cancellation(o);
        const auto mp = mesh * 28, sp = std::size_t(word(meshes, mp + 22)) * 12;
        // Vertex = sort vertex offset + u16 index. The engine never adds the mesh's first vertex.
        const auto base = std::size_t(dword(sorts, sp + 8)), first_index = std::size_t(dword(meshes, mp));
        const auto count = word(meshes, mp + 4);
        for (std::size_t i = 0; i < count; ++i)
        {
            if ((i & 1023) == 0)
                cancellation(o);
            BakedPreviewChart chart;
            chart.mesh = std::uint32_t(mesh);
            chart.page = word(sorts, sp + 2);
            chart.material = word(sorts, sp);
            need(chart.page < staged.pages.size(), "Baked mesh lightmap page is outside the atlas");
            for (unsigned j = 0; j < 3; ++j)
            {
                const auto vertex = base + word(indices, (first_index + i * 3 + j) * 2);
                for (unsigned axis = 0; axis < 2; ++axis)
                    chart.uv[j][axis] = scalar(vertices, vertex * 32 + 20 + axis * 4);
            }
            // Each triangle owns its chart rectangle and a 2 texel gutter, so its normal shades just those texels.
            std::array<Vec3, 3> corner, normal;
            const auto &positions = source.lumps[3].bytes, &normals = source.lumps[0x1e].bytes;
            for (unsigned j = 0; j < 3; ++j)
            {
                const auto at = (base + word(indices, (first_index + i * 3 + j) * 2)) * 32;
                const auto pi = std::size_t(dword(vertices, at)) * 12, ni = std::size_t(dword(vertices, at + 4)) * 12;
                corner[j] = {scalar(positions, pi), scalar(positions, pi + 4), scalar(positions, pi + 8)};
                normal[j] = {scalar(normals, ni), scalar(normals, ni + 4), scalar(normals, ni + 8)};
            }
            const auto smooth = normal[0] + normal[1] + normal[2];
            auto face = cross(corner[1] - corner[0], corner[2] - corner[0]);
            if (!(length(face) > 0))
                face = smooth;
            else if (dot(face, smooth) < 0)
                face = face * -1;
            if (length(face) > 0)
            {
                face = normalized(face);
                auto &page = staged.pages[chart.page];
                const int size[2]{page.width, page.height};
                int lo[2], hi[2];
                for (unsigned axis = 0; axis < 2; ++axis)
                {
                    const auto [low, high] =
                        std::minmax({chart.uv[0][axis], chart.uv[1][axis], chart.uv[2][axis]});
                    // Chart corners sit on texel centers up to float32 rounding of uv * size.
                    const double slack = double(size[axis]) * std::numeric_limits<float>::epsilon();
                    lo[axis] = std::max(0, int(std::floor(low * double(size[axis]) - .5 + slack)) - 2);
                    hi[axis] = std::min(size[axis] - 1, int(std::ceil(high * double(size[axis]) - .5 - slack)) + 2);
                }
                for (int y = lo[1]; y <= hi[1]; ++y)
                    for (int x = lo[0]; x <= hi[0]; ++x)
                    {
                        const auto texel = std::size_t(y) * page.width + std::size_t(x);
                        const auto at = second_planes[chart.page] + texel * 4;
                        const auto light = native_lightmap_sky_irradiance(
                            {pixels.at(at), pixels.at(at + 1), pixels.at(at + 2), pixels.at(at + 3)}, face,
                            sun_direction, sun, sky);
                        for (unsigned c = 0; c < 3; ++c)
                            page.linear[texel][c] += float(light[c]);
                    }
            }
            staged.charts.push_back(chart);
        }
    }
    staged.structural_ready = true;
    result = std::move(staged);
}
double srgb(double value)
{
    return value <= .0031308 ? 12.92 * value : 1.055 * std::pow(value, 1 / 2.4) - .055;
}
}
bool decode_baked_lighting_preview(const bsp::Container &source, BakedLightingPreview &output, std::string &error,
                                   BakedPreviewOptions o)
{
    error.clear();
    try
    {
        o = resolve_baked_preview_options(o);
        BakedLightingPreview staged;
        decode(source, staged, o);
        std::vector<std::uint8_t> bytes;
        if (!bsp::encode_container(source, bytes, error))
            return false;
        need(bytes.size() <= o.source_limit, "Encoded baked-preview source exceeds selected byte limit");
        cancellation(o);
        staged.source_bytes = bytes.size();
        staged.source_sha256 = sha256_hex(bytes);
        output = std::move(staged);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool load_baked_lighting_preview(const std::filesystem::path &path, BakedLightingPreview &output, std::string &error,
                                 BakedPreviewOptions o)
{
    error.clear();
    try
    {
        o = resolve_baked_preview_options(o);
        options(o);
        need(!path.empty(), "Choose a compiled baked BSP file");
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        need(bool(input), "Cannot open the baked BSP for read-only inspection");
        const auto end = input.tellg();
        need(end >= 0 && std::uint64_t(end) <= o.source_limit && std::uint64_t(end) >= 16,
             "Baked BSP size is outside the selected source limit");
        const auto size = std::size_t(end);
        need(size <= o.memory_budget / 4, "Baked BSP input exceeds preview memory admission");
        std::vector<std::uint8_t> bytes(size);
        input.seekg(0);
        for (std::size_t at = 0; at < size;)
        {
            cancellation(o);
            const auto count = std::min<std::size_t>(65536, size - at);
            input.read(reinterpret_cast<char *>(bytes.data() + at), std::streamsize(count));
            need(std::size_t(input.gcount()) == count, "Baked BSP was truncated during reading");
            at += count;
        }
        need(input.peek() == std::ifstream::traits_type::eof(), "Baked BSP changed size while being read");
        bsp::Container source;
        if (!bsp::parse_container(bytes, source, error))
            return false;
        BakedLightingPreview staged;
        decode(source, staged, o);
        cancellation(o);
        staged.source_bytes = bytes.size();
        staged.source_sha256 = sha256_hex(bytes);
        staged.source_path = path_text(path);
        output = std::move(staged);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool make_baked_preview_rgba(const BakedLightingPreview &source, std::size_t selected, double exposure, bool tonemap,
                             std::vector<std::uint8_t> &output, std::string &error)
{
    error.clear();
    try
    {
        need(source.structural_ready && selected < source.pages.size(), "Choose a validated baked atlas page");
        need(std::isfinite(exposure) && exposure >= -8 && exposure <= 8, "Baked-preview exposure must be -8..8 stops");
        const auto &page = source.pages[selected];
        const auto count = std::size_t(page.width) * page.height;
        const auto edge = lightmap_format().max_page_dimension;
        need(page.width && page.height && page.width <= edge && page.height <= edge && page.linear.size() == count,
             "Baked-preview selected page has invalid extent");
        std::vector<std::uint8_t> staged(count * 4);
        const auto gain = std::exp2(exposure);
        for (std::size_t i = 0; i < count; ++i)
        {
            for (unsigned c = 0; c < 3; ++c)
            {
                double value = page.linear[i][c];
                need(std::isfinite(value) && value >= 0,
                     "Baked-preview irradiance is not a finite, non-negative value");
                value *= gain;
                if (tonemap)
                    value = value / (1 + value);
                staged[i * 4 + c] = std::uint8_t(std::lround(srgb(std::clamp(value, 0., 1.)) * 255));
            }
            staged[i * 4 + 3] = 255;
        }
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
