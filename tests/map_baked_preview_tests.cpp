// Original regression checks sample the actual authored native BSP bytes.
#include "modules/ReBuild/map_baked_preview.hpp"
#include "formats/map_baked_lighting.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>
namespace rsr::map
{
namespace
{
void need(bool good, const std::string &why)
{
    if (!good)
        throw std::runtime_error(why);
}
std::uint16_t word(const std::vector<std::uint8_t> &b, std::size_t at)
{
    return std::uint16_t(b.at(at)) | std::uint16_t(b.at(at + 1)) << 8;
}
void untouched(const BakedLightingPreview &p)
{
    need(p.source_sha256 == "last-good" && p.map_revision == 999 && p.pages.size() == 1 &&
             p.pages[0].linear == std::vector<std::array<float, 3>>{{{.1f, .2f, .3f}}},
         "Refused preview replaced last-good output");
}
}
void test_map_baked_preview()
{
    Editor editor;
    editor.add_box({-64, -64, -16}, {64, 64, 0}, "world/stone");
    auto id = editor.add_point_entity("light", {-32, 0, 96});
    editor.set_entity_property(id, "_light", "255 128 64 510");
    CompileOptions compile;
    compile.plan_lightmap_charts = false;
    const auto scene = compile_scene(editor.document(), compile);
    need(scene.success, "Baked-preview fixture did not compile");
    std::string error;
    bsp::Container base, baked;
    bsp::GeometryInfo geometry, baked_geometry;
    need(bsp::emit_geometry(scene, base, geometry, error) && bsp::emit_single_cell_world(geometry, base, error), error);
    std::vector<bsp::EntitySidecar> entities;
    need(bsp::emit_entities(editor.document(), base, entities, error), error);
    BakedLightingOptions options;
    options.workers = 1;
    options.luxel_size = 16;
    BakedLightingInfo info;
    need(bake_native_lighting(scene, base, geometry, baked, baked_geometry, info, error, options), error);
    BakedLightingPreview preview;
    need(decode_baked_lighting_preview(baked, preview, error), error);
    std::vector<std::uint8_t> bytes;
    need(bsp::encode_container(baked, bytes, error), error);
    need(preview.structural_ready && !preview.engine_ready && preview.source_sha256 == sha256_hex(bytes) &&
             preview.source_bytes == bytes.size() && preview.map_revision == 30 && preview.charts.size() == 12 &&
             preview.pages.size() == info.added_pages,
         "Preview receipt/counts do not bind the actual compiled bytes");
    std::size_t offset = 0, texels = 0;
    const auto &pixels = baked.lumps[0x62].bytes;
    for (std::size_t page = 0; page < preview.pages.size(); ++page)
    {
        const auto &p = preview.pages[page];
        need(p.width == word(baked.lumps[0x53].bytes, page * 8 + 4) &&
                 p.height == word(baked.lumps[0x53].bytes, page * 8 + 6) && p.baked_surface,
             "Preview dimensions/page classification changed");
        for (std::size_t i = 0; i < p.linear.size(); ++i)
        {
            const auto at = offset + i * 4;
            const auto expected =
                decode_native_lightmap_color({pixels[at], pixels[at + 1], pixels[at + 2], pixels[at + 3]});
            for (unsigned c = 0; c < 3; ++c)
                need(std::abs(p.linear[i][c] - expected[c]) < 1e-6,
                     "Preview lost the native sRGB or alpha HDR multiplier");
        }
        texels += p.linear.size();
        offset += p.linear.size() * 8;
    }
    need(texels == preview.texels, "Preview texel receipt differs");
    const auto &native = baked.lumps[0x49].bytes;
    // A chart corner is the vertex the engine draws: sort first vertex plus the mesh's index.
    std::vector<std::size_t> corners;
    const auto &meshes = baked.lumps[0x50].bytes;
    for (std::size_t mesh = 0; mesh < meshes.size() && corners.size() < preview.charts.size() * 3; mesh += 28)
    {
        const auto first = word(meshes, mesh) | std::size_t(word(meshes, mesh + 2)) << 16;
        const auto sort = std::size_t(word(meshes, mesh + 22)) * 12;
        const auto base = word(baked.lumps[0x52].bytes, sort + 8) |
                          std::size_t(word(baked.lumps[0x52].bytes, sort + 10)) << 16;
        for (std::size_t k = 0; k < std::size_t(word(meshes, mesh + 4)) * 3; ++k)
            corners.push_back(base + word(baked.lumps[0x4f].bytes, (first + k) * 2));
    }
    need(corners.size() == preview.charts.size() * 3, "Chart preview does not hold every baked triangle");
    for (std::size_t i = 0; i < preview.charts.size(); ++i)
        for (unsigned j = 0; j < 3; ++j)
            for (unsigned axis = 0; axis < 2; ++axis)
            {
                const auto at = corners[i * 3 + j] * 32 + 20 + axis * 4;
                const auto raw = std::uint32_t(native[at]) | std::uint32_t(native[at + 1]) << 8 |
                                 std::uint32_t(native[at + 2]) << 16 | std::uint32_t(native[at + 3]) << 24;
                need(preview.charts[i].uv[j][axis] == std::bit_cast<float>(raw),
                     "Chart preview does not use native secondary lightmap UVs");
            }
    BakedLightingPreview known;
    known.structural_ready = true;
    known.pages.push_back({2, 1, true, {{{1, .25f, 4}}, {{0, 0, 0}}}});
    std::vector<std::uint8_t> rgba;
    need(make_baked_preview_rgba(known, 0, 0, false, rgba, error) &&
             rgba == std::vector<std::uint8_t>{255, 137, 255, 255, 0, 0, 0, 255},
         "Linear-to-sRGB display conversion differs from known lightmap values");
    need(make_baked_preview_rgba(known, 0, 0, true, rgba, error) && rgba[0] == 188 && rgba[1] == 124 && rgba[2] == 231,
         "HDR tone mapping did not preserve channel contrast");
    const auto saved_rgba = rgba;
    need(!make_baked_preview_rgba(known, 1, 0, true, rgba, error) && rgba == saved_rgba,
         "Invalid preview page partially replaced display bytes");
    need(!make_baked_preview_rgba(known, 0, std::numeric_limits<double>::quiet_NaN(), true, rgba, error) &&
             rgba == saved_rgba,
         "Nonfinite exposure modified display bytes");
    known.pages[0].linear[0][0] = std::numeric_limits<float>::infinity();
    need(!make_baked_preview_rgba(known, 0, 0, true, rgba, error) && rgba == saved_rgba,
         "Invalid irradiance partially replaced display bytes");
    BakedLightingPreview sentinel;
    sentinel.source_sha256 = "last-good";
    sentinel.map_revision = 999;
    sentinel.pages.push_back({1, 1, false, {{{.1f, .2f, .3f}}}});
    auto corrupt = baked;
    corrupt.lumps[0x69].bytes.clear();
    need(!decode_baked_lighting_preview(corrupt, sentinel, error) && !error.empty(),
         "Preview accepted missing native realtime atlas");
    untouched(sentinel);
    need(!decode_baked_lighting_preview(base, sentinel, error), "Preview accepted an unbaked BSP as baked lighting");
    untouched(sentinel);
    BakedPreviewOptions limited;
    limited.max_triangles = 1;
    need(!decode_baked_lighting_preview(baked, sentinel, error, limited), "Preview ignored a caller triangle budget");
    untouched(sentinel);
    limited = {};
    limited.max_texels = 1;
    need(!decode_baked_lighting_preview(baked, sentinel, error, limited), "Preview ignored a caller texel budget");
    untouched(sentinel);
    std::atomic_bool cancelled{true};
    limited = {};
    limited.cancel = &cancelled;
    need(!decode_baked_lighting_preview(baked, sentinel, error, limited), "Cancelled preview published output");
    untouched(sentinel);
    const auto directory =
        std::filesystem::current_path() / "build" /
        ("baked-preview-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    need(std::filesystem::create_directories(directory), "Cannot create owned baked-preview fixture directory");
    const auto path = directory / "authored-baked.bsp";
    {
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
        need(bool(file), "Cannot save owned baked-preview fixture");
    }
    BakedLightingPreview disk;
    need(load_baked_lighting_preview(path, disk, error) && disk.source_sha256 == preview.source_sha256 &&
             disk.source_bytes == bytes.size() && !disk.source_path.empty() &&
             disk.charts.size() == preview.charts.size(),
         error);
    need(!load_baked_lighting_preview(directory / "missing.bsp", sentinel, error), "Missing preview file succeeded");
    untouched(sentinel);
    {
        std::ofstream truncated(directory / "truncated.bsp", std::ios::binary);
        truncated.write(reinterpret_cast<const char *>(bytes.data()), 64);
    }
    need(!load_baked_lighting_preview(directory / "truncated.bsp", sentinel, error),
         "Truncated preview file succeeded");
    untouched(sentinel);
}
}
