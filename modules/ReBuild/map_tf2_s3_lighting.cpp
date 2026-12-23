// Direct internal-lump conversion. Targets r5apex Season 3.
#include "modules/ReBuild/map_tf2_s3_lighting.hpp"
#include "formats/map_static_props.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include <limits>
#include <unordered_map>
#include "foundation/core.hpp"
#include "formats/map_worldlight_rows.hpp"
#include "modules/ReBuild/map_bsp_source_lighting.hpp"
#include "modules/ReBuild/map_source_prop_lighting.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <iostream>
#include <utility>

namespace rsr::map
{
namespace
{
// rBSP lump offsets and lengths are signed i32, so a source map cannot exceed this many bytes.
constexpr std::size_t limit = std::size_t((std::numeric_limits<std::int32_t>::max)());
constexpr std::array<unsigned, 7> shadow_lumps{5, 99, 100, 124, 125, 126, 127};
constexpr std::array<unsigned, 13> owned{4, 42, 54, 55, 83, 85, 98, 101, 102, 103, 104, 105, 122};
void require_lighting(bool ok, const char *message)
{
    if (!ok)
        throw Error(message);
}

struct SourceLighting
{
    View file;
    std::vector<std::pair<std::size_t, std::size_t>> ranges;

    View rows(unsigned id, std::size_t stride, unsigned version = 0)
    {
        const auto h = 16 + 16 * id;
        const std::size_t start = file.u32(h), size = file.u32(h + 4);
        if (file.u32(h + 12) || (size && (file.u32(h + 8) != version || start < 2064 || start > file.size() ||
                                          size > file.size() - start || size % stride)))
            throw Error("Unsupported version, compression, stride or extent in lighting lump " + std::to_string(id));
        if (!size)
            return View{};
        for (const auto &[begin, end] : ranges)
            require_lighting(start >= end || start + size <= begin, "Overlapping lighting payloads");
        ranges.emplace_back(start, start + size);
        return file.slice(start, size);
    }
};

void copy_rows(bsp::Lump &out, View data, unsigned version = 0)
{
    if (data.size())
    {
        out.bytes.assign(data.bytes.begin(), data.bytes.end());
        out.version = version;
    }
}

void lightmaps(SourceLighting &input, bsp::Container &next, Tf2S3LightingReport &report)
{
    // TF2 map_bsp_source_lighting.cpp measure(), S3 2546F0 / 3CC750.
    const auto headers = input.rows(83, 8, 1);
    const auto sky = input.rows(98, 1);
    const auto rt = input.rows(105, 1);
    const auto tables = input.rows(122, 126);
    const auto lights = input.rows(54, 112, 3);
    require_lighting(worldlights::valid(lights.bytes), "Invalid world light count or ambient prefix");
    // Same 76-byte rows in both games. World light rows keep their order, so the absolute rows stay valid.
    // TF|2 brush models (lump 14) are 32 bytes. TF|2 lump 85 is not a tweak light table; the S3 one comes from the row flags.
    const auto parents = input.rows(55, sizeof(worldlights::ParentRecord), 3);
    const auto *parent_error = worldlights::parent_error(parents.bytes, lights.bytes, input.file.u32(16 + 16 * 14 + 4) / 32);
    require_lighting(!parent_error, parent_error);
    copy_rows(next.lumps[55], parents); // S3 rows are version 0
    require_lighting(headers.size() / 8 <= lightmap_format().max_pages && tables.size() / 126 <= lightmap_format().max_pages,
                     "Pages or light tables exceed the signed 16-bit page index");

    SourceLightmapBinding binding;
    for (std::size_t p = 0; p < headers.size(); p += 8)
    {
        SourceLightmapPage page;
        page.type = headers.u32(p);
        page.width = headers.u16(p + 4);
        page.height = headers.u16(p + 6);
        require_lighting(page.type == 1 && page.width && page.height,
                         "Direct lighting needs type 1 pages with nonzero dimensions");
        const auto n = std::size_t(page.width) * page.height;
        page.realtime_offset = report.texels * 9;
        page.realtime_bytes = rt.size() ? n * 9 : 0;
        binding.pages.push_back(page);
        report.texels += n;
    }
    // Realtime texels are 4 ID bytes + 4 visibility bytes, with an optional 9th byte (absent in mp_eden).
    const std::size_t rt_stride = report.texels && rt.size() == report.texels * 8 ? 8 : 9;
    if (rt.size())
        for (auto &page : binding.pages)
        {
            page.realtime_offset = page.realtime_offset / 9 * rt_stride;
            page.realtime_bytes = page.realtime_bytes / 9 * rt_stride;
        }
    require_lighting(sky.size() == report.texels * 8 && (!rt.size() || rt.size() == report.texels * rt_stride) &&
                         bool(rt.size()) == bool(tables.size()),
                     "Lightmap planes or 63-ID tables do not match page dimensions");
    copy_rows(next.lumps[83], headers);
    copy_rows(next.lumps[98], sky);
    if (rt.size())
    {
        binding.realtime.assign(rt.bytes.begin(), rt.bytes.end());
        binding.page_ids.assign(tables.bytes.begin(), tables.bytes.end());
    }
    binding.source_bound = true;
    binding.source_sha256 = sha256_hex(input.file.bytes);
    SourceRealtimeLightmapTransfer result;
    std::string error;
    if (!convert_source_realtime_lightmaps(input.file.bytes, binding, result, error))
        throw Error(error);
    apply_source_sun_visibility(next.lumps[98].bytes, binding, result.sun_visibility);
    report.pages = binding.pages.size();
    report.realtime_bytes = result.realtime.size();
    require_lighting(report.realtime_bytes == realtime_lightmap_bytes(headers.bytes).full,
                     "S3 realtime page extent mismatch");
    report.maximum_visibility_error = result.maximum_visibility_error;
    report.placeholder_slots = result.placeholder_light_references;
    report.world_lights = result.world_light_count;
    next.lumps[54] = {std::move(result.world_lights), 0, 0}; // S3 rows are version 0
    next.lumps[85].bytes = worldlights::tweak_table(next.lumps[54].bytes);
    next.lumps[105].bytes = std::move(result.realtime);
    next.lumps[122].bytes = std::move(result.local_light_tables);
}

void probes(SourceLighting &input, bsp::Container &next, Tf2S3LightingReport &report,
            std::span<const std::uint32_t> ordinals)
{
    // 2526E0 and universal_map_cubemaps.py _samples: preserve int3 and opaque tail.
    const auto cubes = input.rows(42, 16);
    report.cubemaps = cubes.size() / 16;
    require_lighting(report.cubemaps <= lightmap_format().max_cubemaps,
                     "Cubemap sample count exceeds the signed 16-bit probe cubemap index");
    copy_rows(next.lumps[42], cubes);
    const auto parents = input.rows(4, 28);
    const auto sh = input.rows(101, 48);
    const auto mapping = input.rows(102, 4);
    const auto nodes = input.rows(103, 8);
    const auto refs = input.rows(104, 20);
    report.probes = sh.size() / 48;
    // 24DF00 adds 32 to weighted disk IDs on load. Preserve the disk ordinals, which skip the ambient rows.
    const auto local_lights = report.world_lights - worldlights::ambient_rows(next.lumps[54].bytes);
    for (std::size_t p = 0; p < sh.size(); p += 48)
    {
        for (unsigned lane = 0; lane < 4; ++lane)
            require_lighting(!sh.u8(p + 32 + lane) || sh.u16(p + 36 + lane * 2) < local_lights,
                             "Weighted probe references missing world light");
        require_lighting(!sh.u32(p + 44), "Unverified TF|2 probe tail");
    }
    // S3 291400 permits the missing-probe sentinel.
    for (std::size_t p = 0; p < mapping.size(); p += 4)
        require_lighting(mapping.u32(p) == 0xffffffffu || mapping.u32(p) < report.probes,
                         "Static prop references missing probe");
    auto &indices = next.lumps[102];
    if (ordinals.empty())
        copy_rows(indices, mapping);
    else if (mapping.size())
    {
        require_lighting(ordinals.size() <= mapping.size() / 4, "Too many target prop ordinals");
        for (const auto ordinal : ordinals)
        {
            require_lighting(ordinal < mapping.size() / 4, "Missing source prop ordinal");
            const auto row = mapping.bytes.subspan(std::size_t(ordinal) * 4, 4);
            indices.bytes.insert(indices.bytes.end(), row.begin(), row.end());
        }
    }
    report.prop_rows = indices.bytes.size() / 4;
    // 256720 and map_apex_lightprobes.cpp. Validate links before publication.
    require_lighting(bool(nodes.size()) == bool(refs.size()), "Incomplete probe tree");
    for (std::size_t p = 0; p < refs.size(); p += 20)
    {
        for (unsigned axis = 0; axis < 3; ++axis)
            require_lighting(std::isfinite(std::bit_cast<float>(refs.u32(p + axis * 4))), "Invalid probe origin");
        const auto cube = refs.u16(p + 16);
        require_lighting(refs.u32(p + 12) < report.probes && (cube == 0xffff || cube < report.cubemaps),
                         "Missing tree probe or cubemap");
    }
    for (std::size_t p = 0; p < nodes.size(); p += 8)
    {
        const auto tag = nodes.u32(p), base = tag >> 2, value = nodes.u32(p + 4);
        if ((tag & 3) == 3)
            require_lighting(base <= refs.size() / 20 && value <= refs.size() / 20 - base,
                             "Probe leaf outside reference table");
        else
            require_lighting(base + 1 < nodes.size() / 8 && std::isfinite(std::bit_cast<float>(value)),
                             "Invalid probe branch");
    }
    // Child pairs must form an acyclic graph even when multiple parent
    // models select different roots. Walk iteratively to bound stack usage.
    // A leaf can hold any number of references; only the depth is limited (256720).
    std::vector<std::uint8_t> state(nodes.size() / 8);
    std::vector<unsigned> height(state.size());
    std::vector<std::uint32_t> pending;
    for (std::uint32_t root = 0; root < state.size(); ++root)
    {
        if (state[root])
            continue;
        pending.push_back(root);
        while (!pending.empty())
        {
            const auto index = pending.back();
            const auto tag = nodes.u32(std::size_t(index) * 8);
            if (state[index] || (tag & 3) == 3)
            {
                if (state[index] == 1)
                {
                    height[index] = 1 + std::max(height[tag >> 2], height[(tag >> 2) + 1]);
                    require_lighting(height[index] <= lightmap_format().probe_tree_depth,
                                     "Probe tree is deeper than the engine lookup allows");
                }
                state[index] = 2;
                pending.pop_back();
                continue;
            }
            state[index] = 1;
            for (unsigned child = tag >> 2; child <= (tag >> 2) + 1; ++child)
            {
                require_lighting(state[child] != 1, "Cycle in probe tree");
                if (!state[child])
                    pending.push_back(child);
            }
        }
    }
    copy_rows(next.lumps[4], parents);
    copy_rows(next.lumps[103], nodes);
    copy_rows(next.lumps[104], refs);
    copy_rows(next.lumps[101], sh);
    SourcePropLightingReport stats;
    detail::transcode_tf2_probe_lobes(next.lumps[101].bytes, stats);
    report.transcoded_lobes = stats.transcoded_lobes;
    report.maximum_coefficient_error = stats.maximum_coefficient_error;
}

#include "map_tf2_s3_shadows.inl"

void shadows(SourceLighting &input, bsp::Container &next, Tf2S3LightingReport &report)
{
    // S3 250770, 250B20: 7D UV packing happens at load. Only matching disk
    // strides admitted. CSM object references widen without sign extension.
    const auto env = input.rows(5, 36);
    const auto nodes = input.rows(99, 32);
    const auto refs = input.rows(100, 2);
    const auto opaque = input.rows(124, 12);
    const auto alpha = input.rows(125, 20);
    const auto indices = input.rows(126, 2);
    const auto meshes = input.rows(127, 12);
    report.shadow_environments = env.size() / 36;
    copy_rows(next.lumps[5], env);
    copy_rows(next.lumps[99], nodes);
    auto &widened = next.lumps[100].bytes;
    widened.resize(refs.size() * 2, 0);
    for (std::size_t p = 0; p < refs.size(); p += 2)
    {
        widened[2 * p] = refs.bytes[p];
        widened[2 * p + 1] = refs.bytes[p + 1];
    }
    copy_rows(next.lumps[124], opaque);
    copy_rows(next.lumps[125], alpha);
    copy_rows(next.lumps[126], indices);
    copy_rows(next.lumps[127], meshes);
}
}

void transfer_tf2_s3_sun(std::span<const std::uint8_t> source, bsp::Container &target,
                         const SourceWorldRenderAdmission &admission, const bsp::StaticPropDictionary &props,
                         std::span<const bsp::StaticPropModelBounds> providers)
{
    // Scene assembly already verified the pinned BSP37 and S3 render receipt.
    SourceLighting input{View{source}, {}};
    bsp::Container next;
    Tf2S3LightingReport report;
    shadows(input, next, report);
    auto &meshes = next.lumps[127].bytes;
    if (!meshes.empty())
    {
        const auto sorts = input.rows(82, 12);
        const auto textures = input.rows(2, 36, 1);
        const auto offsets = input.rows(44, 4);
        const auto names = input.rows(43, 1);
        detail::remap_shadow_materials(sorts, textures, offsets, names, admission, target, meshes);
    }

    const auto level = input.rows(123, 28);
    auto &out = target.lumps[123].bytes;
    require_lighting(level.size() == 28 && out.size() == 36, "Expected TF|2 and S3 LevelInfo for sun transfer");
    csm::compose(next, level, target, props, providers);
    target.lumps[38] = std::move(next.lumps[38]);
    std::copy_n(level.bytes.begin() + 16, 12, out.begin() + 20);
    for (auto id : shadow_lumps)
        target.lumps[id] = std::move(next.lumps[id]);
}

bool convert_tf2_s3_lighting(std::span<const std::uint8_t> source, bsp::Container &target, Tf2S3LightingReport &output,
                             std::string &error, std::span<const std::uint32_t> ordinals)
{
    error.clear();
    try
    {
        SourceLighting input{View{source}, {}};
        require_lighting(source.size() >= 2064 && source.size() <= limit && input.file.u32(0) == 0x50534272 &&
                             input.file.u32(4) == 37 && input.file.u32(12) == 127,
                         "Expected decoded internal TF|2 BSP37");
        require_lighting(target.version == 47 && target.max_lump == 127, "Expected S3 BSP47 target");
        bsp::Container next;
        Tf2S3LightingReport report;
        lightmaps(input, next, report);
        probes(input, next, report, ordinals);
        shadows(input, next, report);
        auto &parents = next.lumps[55];
        if (const auto dropped = worldlights::drop_missing_parents(parents.bytes, target.lumps[14].bytes.size() / 64))
        {
            std::cerr << "warning: " << worldlights::dropped_parents_text(dropped) << '\n';
            if (parents.bytes.empty())
                parents = {};
        }
        // Lighting-only exports retain source sort IDs for the caller to bind.
        for (auto id : shadow_lumps)
            target.lumps[id] = std::move(next.lumps[id]);
        for (auto id : owned)
            target.lumps[id] = std::move(next.lumps[id]);

        output = report;
        return true;
    }
    catch (const std::exception &ex)
    {
        error = ex.what();
        return false;
    }
}

int run_tf2_s3_lighting_cli(const std::vector<std::string> &args)
{
    require_lighting(args.size() == 3, "Usage: map-tf2-s3-lighting SOURCE.bsp OUTPUT.lighting.bsp");
    const auto path = path_utf8(args[1]), output = path_utf8(args[2]);
    require_lighting(fs::file_size(path) <= limit && !fs::exists(output),
                     "Source exceeds the i32 rBSP size or output already exists");
    bsp::Container image;
    Tf2S3LightingReport report;
    std::string error;
    if (!convert_tf2_s3_lighting(read_file(path), image, report, error) ||
        !bsp::write_container_atomic(output, image, error))
        throw Error(error);
    std::cout << R"({"lighting_only":true,"engine_ready":false,"pages":)" << report.pages << R"(,"realtime_bytes":)"
              << report.realtime_bytes << R"(,"world_lights":)" << report.world_lights << R"(,"probes":)"
              << report.probes << R"(,"prop_rows":)" << report.prop_rows << R"(,"cubemap_samples":)" << report.cubemaps
              << R"(,"shadow_environments":)" << report.shadow_environments << R"(,"maximum_visibility_error":)"
              << report.maximum_visibility_error << R"(,"maximum_coefficient_error":)"
              << report.maximum_coefficient_error << "}\n";
    return 0;
}
}
