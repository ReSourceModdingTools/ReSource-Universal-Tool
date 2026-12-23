#include "foundation/map_entity_io_descriptor.hpp"
#include "formats/settings.hpp"
// Original importer for Respawn Apex Legends Season 3 compiled maps: every rBSP the Season 3 loader accepts
// (header versions 44 to 47, any map revision, single-file or split into .bsp_lump files). Layouts: RUT native
// vertex profile (map_bsp_vertex_profile.hpp), byte checks on retail S3 maps. No third-party
// code copied.
#include "modules/ReBuild/map_bsp_import.hpp"
#include "map_portal_load.hpp"
#include "modules/ReBuild/map_bsp_import_apex_props.hpp"
#include "modules/ReBuild/map_apex_lightprobes.hpp"
#include "formats/map_apex_sky.hpp"
#include "foundation/map_bsp_vertex_profile.hpp"
#include "foundation/map_import_budget.hpp"
#include "modules/ReBuild/map_bsp_header_format.hpp"
#include "modules/ReBuild/map_bsp_lump_read.hpp"
#include "modules/ReBuild/map_ocean_surfaces.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include "formats/rb_ai_navigation.hpp"
#include <limits>
#include "formats/map_project_io.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>
#include <unordered_map>
#include "map_parallel.hpp"
#undef near
namespace rsr::map
{
namespace
{
using Data = std::span<const std::uint8_t>;
// Decoded lighting goes to RUT's cache, never beside the imported BSP: its folder may be a build candidate (the
// packager refuses unlisted files) or a game install. Keyed by the BSP path and the lump it was decoded from.
std::filesystem::path import_cache_file(const std::filesystem::path &bsp, Data lump, const char *suffix)
{
    wchar_t module[32768];
    const DWORD length = GetModuleFileNameW(nullptr, module, 32768);
    if (!length || length == 32768)
        return {};
    const auto source = bsp.u8string();
    const auto key = sha256_hex(Data(reinterpret_cast<const std::uint8_t *>(source.data()), source.size())) +
                     sha256_hex(lump);
    const auto folder = rsr::workspace_root() / L"cache" / L"bsp_import" /
                        sha256_hex(Data(reinterpret_cast<const std::uint8_t *>(key.data()), key.size())).substr(0, 32);
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (ec)
        return {};
    auto file = folder / bsp.filename();
    file += suffix;
    return file;
}
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
std::uint32_t u32(Data b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 4, "Truncated Apex BSP integer");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
std::uint16_t u16(Data b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 2, "Truncated Apex BSP short");
    return std::uint16_t(b[p]) | std::uint16_t(b[p + 1]) << 8;
}
double f32(Data b, std::size_t p)
{
    auto n = std::bit_cast<float>(u32(b, p));
    return std::isfinite(n) ? n : 0.0;
}
std::vector<std::uint8_t> read_all(const std::filesystem::path &p, std::size_t cap)
{
    std::error_code ec;
    auto bytes = std::filesystem::file_size(p, ec);
    need(!ec, "Cannot size Apex BSP input");
    need(bytes <= cap, "Apex BSP lump exceeds configured byte budget");
    std::ifstream f(p, std::ios::binary);
    std::vector<std::uint8_t> b(static_cast<std::size_t>(bytes));
    need(b.empty() || bool(f.read(reinterpret_cast<char *>(b.data()), std::streamsize(b.size()))),
         "Cannot read Apex BSP lump");
    return b;
}
// Profile: which lumps the S3 world-render import consumes.
struct ApexProfile
{
    static constexpr unsigned entities = 0x00, texdata = 0x02, positions = 0x03, models = 0x0e, surface_names = 0x0f,
                              normals = 0x1e, game = 0x23, indices = 0x4f, meshes = 0x50, sorts = 0x52;
    static constexpr std::size_t texdata_stride = 16, model_stride = 64, mesh_stride = 28, sort_stride = 12;
};
// Lump source by the shared read-side rule (rsr/map_bsp_lump_read.hpp): a <map>.bsp.<id>.bsp_lump file beside the
// .bsp replaces the .bsp data of that lump, the header length bounds both, and a lump above the header's highest
// id is empty. A lump that is missing or cut short is read as far as it goes and named in `notes`.
struct ApexLumps
{
    std::filesystem::path bsp;
    std::vector<std::uint8_t> header; // the whole .bsp
    std::unordered_map<unsigned, std::vector<std::uint8_t>> cache;
    std::unordered_map<unsigned, std::uint64_t> offsets;
    std::vector<std::string> notes;
    std::size_t cap{};
    Data get(unsigned id)
    {
        auto it = cache.find(id);
        if (it != cache.end())
            return it->second;
        auto lump = map::bsp::read_lump(
            header, header.size(), id,
            [&](unsigned lump_id, std::uint64_t limit) -> std::optional<std::vector<std::uint8_t>> {
                const auto file = map::bsp::lump_file(bsp, lump_id);
                if (!file)
                    return std::nullopt;
                std::error_code ec;
                const auto size = std::filesystem::file_size(*file, ec);
                need(!ec, "Cannot size Apex BSP lump file");
                need((std::min<std::uint64_t>)(limit, size) <= cap, "Apex BSP lump exceeds configured byte budget");
                return map::bsp::read_file_bytes(*file, 0, limit);
            },
            [&](std::uint64_t offset, std::uint64_t size) {
                const auto from = header.begin() + std::ptrdiff_t(offset);
                return std::vector<std::uint8_t>(from, from + std::ptrdiff_t(size));
            });
        if (auto note = map::bsp::lump_note(id, lump); !note.empty())
            notes.push_back(std::move(note));
        offsets[id] = lump.file_offset;
        return cache.emplace(id, std::move(lump.bytes)).first->second;
    }
    // Where the lump's first byte sits in the file it was read from: its header offset, or 0 in a lump file.
    std::uint64_t offset(unsigned id)
    {
        get(id);
        return offsets[id];
    }
};
std::string material_name(Data names, std::size_t p)
{
    if (p >= names.size())
        return "tools/toolsnodraw";
    auto e = std::find(names.begin() + p, names.end(), 0);
    std::string s(names.begin() + p, e);
    for (auto &c : s)
    {
        if (c == '\\')
            c = '/';
        else if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
        else if (std::string_view(" \t\r\n\"{}()[]").find(c) != std::string_view::npos)
            c = '_';
    }
    return s.empty() ? "tools/toolsnodraw" : s;
}
}
bool is_apex_s3_bsp(const std::filesystem::path &path)
{
    try
    {
        std::ifstream f(path, std::ios::binary);
        std::uint8_t h[8]{};
        if (!f.read(reinterpret_cast<char *>(h), 8))
            return false;
        // The versions the Season 3 loader accepts; TF|2 is rBSP too, with a version outside that range.
        std::uint8_t row[16]{};
        std::copy_n(h, 8, row);
        return map::bsp::engine_version(row).has_value();
    }
    catch (...)
    {
        return false;
    }
}
bool load_apex_s3_bsp_entities(const std::filesystem::path &path, Document &output, std::string &error)
{
    error.clear();
    try
    {
        using P = ApexProfile;
        ApexLumps L;
        L.bsp = path;
        L.cap = MapImportBudgets{}.bytes;
        L.header = read_all(path, L.cap);
        need(L.header.size() >= bsp47_header_bytes() && map::bsp::engine_version(L.header),
             "Import requires an Apex Legends Season 3 rBSP map (header version 44 to 47)");
        std::vector<BspImportEntityPartition> partitions;
        BspPropEntityRecovery props;
        std::vector<std::string> warnings;
#include "map_entity_io_import.inl"
        if (!recover_apex_bsp_props_and_entities(L.get(P::entities), L.get(P::game), partitions, 1, props, error,
                                                 L.offset(P::game)))
            return false;
        output = Document{};
        output.entities = std::move(props.entities);
        output.next_id = props.next_id;
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool load_apex_s3_bsp(const std::filesystem::path &path, Document &output, BspImportReport &report, std::string &error)
{
    error.clear();
    try
    {
        const MapImportBudgets limits;
        using P = ApexProfile;
        ApexLumps L;
        L.bsp = path;
        L.cap = limits.bytes;
        L.header = read_all(path, limits.bytes);
        need(L.header.size() >= bsp47_header_bytes() && map::bsp::engine_version(L.header),
             "Import requires an Apex Legends Season 3 rBSP map (header version 44 to 47)");
        // Record layouts that depend on it: vertex lumps and lightmaps below 47, LevelInfo below 46.
        const std::uint32_t bsp_version = u32(L.header, 4);
        const auto models = L.get(P::models), meshes = L.get(P::meshes), sorts = L.get(P::sorts),
                   indices = L.get(P::indices), textures = L.get(P::texdata), names = L.get(P::surface_names),
                   positions = L.get(P::positions), normals = L.get(P::normals);
        need(models.size() >= P::model_stride,
             "Apex BSP has no world model (lump 0x0E); are the .bsp_lump files next to the .bsp?");
        need(meshes.size() % P::mesh_stride == 0 && sorts.size() % P::sort_stride == 0 &&
                 textures.size() % P::texdata_stride == 0,
             "Apex BSP mesh/sort/texture lump sizes do not match the S3 profile");
        const std::size_t mesh_count = meshes.size() / P::mesh_stride, sort_count = sorts.size() / P::sort_stride,
                          texture_count = textures.size() / P::texdata_stride, index_count = indices.size() / 2,
                          position_count = positions.size() / 12, normal_count = normals.size() / 12;
        const std::size_t first = u32(models, 24), count = u32(models, 28);
        need(first <= mesh_count && count <= mesh_count - first && count <= limits.meshes,
             "Apex world mesh interval exceeds the mesh table or import budget");
        // Entities, sidecar partitions (<map>_<partition>.ent) and static props.
        Document next;
        std::vector<BspImportEntityPartition> partitions;
        BspPropEntityRecovery props;
        std::vector<std::string> warnings;
#include "map_entity_io_import.inl"
        if (recover_apex_bsp_props_and_entities(L.get(P::entities), L.get(P::game), partitions, 1, props, error,
                                                L.offset(P::game)))
        {
            next.entities = std::move(props.entities);
            next.next_id = props.next_id;
            for (auto &w : props.warnings)
                warnings.push_back(w);
        }
        else
        {
            warnings.push_back("Entities/static props were not recovered: " + error);
            error.clear();
        }
        if (next.entities.empty() || next.entities.front().property("classname") != "worldspawn")
        {
            Entity world;
            world.id = next.next_id = std::max<ObjectId>(next.next_id, 1);
            ++next.next_id;
            world.set_property("classname", "worldspawn");
            next.entities.insert(next.entities.begin(), std::move(world));
        }
        for (auto &e : next.entities)
            next.next_id = std::max<ObjectId>(next.next_id, e.id + 1);
        // A brush entity names its model as "*N", a row of lump 0x0E. The game checks N against the table only for
        // an entity that carries *coll keys, so a map it loads can still
        // hold a name past the table.
        {
            const std::size_t model_rows = models.size() / P::model_stride;
            std::size_t dangling = 0;
            for (const auto &e : next.entities)
            {
                const std::string_view model = e.property("model");
                if (model.size() < 2 || model.front() != '*')
                    continue;
                std::uint64_t row = 0;
                const auto [end, fault] = std::from_chars(model.data() + 1, model.data() + model.size(), row);
                dangling += fault != std::errc{} || end != model.data() + model.size() || row >= model_rows;
            }
            if (dangling)
                warnings.push_back(std::to_string(dangling) + " entities name a brush model (\"*N\") that lump 0x0E, " +
                                   "with " + std::to_string(model_rows) + " rows, does not hold.");
        }
        // Apex Screens: script_name "apex_screen" markers (origin/angles/scale) where the game draws RUI banners at run
        // time.
        // The model hosting them is found from the data: a prop model is a screen model when at least half of its
        // instances are the nearest prop to some marker; every instance within 128 units of a marker is then tagged
        // _resource_prop_kind=rui_screen (with its marker count) and each marker records its host prop id.
        {
            auto origin_of = [](const Entity &e, Vec3 &o) {
                const auto t = e.property("origin");
                return std::sscanf(t.c_str(), "%lf %lf %lf", &o.x, &o.y, &o.z) == 3;
            };
            std::vector<std::pair<Vec3, Entity *>> markers, hosts;
            std::unordered_map<std::string, std::size_t> instances;
            for (auto &e : next.entities)
            {
                Vec3 o;
                if (!origin_of(e, o))
                    continue;
                if (e.property("script_name") == "apex_screen")
                {
                    markers.push_back({o, &e});
                    continue;
                }
                const auto model = e.property("model");
                if (model.empty() || model[0] == '*' || e.property("classname") == "info_target")
                    continue;
                hosts.push_back({o, &e});
                ++instances[model];
            }
            if (!markers.empty())
            {
                constexpr double cell = 256, reach = 128;
                auto key = [&](double x, double y) {
                    return (std::int64_t(std::floor(x / cell)) << 32) ^
                           (std::int64_t(std::floor(y / cell)) & 0xffffffff);
                };
                std::unordered_map<std::int64_t, std::vector<std::size_t>> grid;
                for (std::size_t i = 0; i < hosts.size(); ++i)
                    grid[key(hosts[i].first.x, hosts[i].first.y)].push_back(i);
                auto near = [&](const Vec3 &o, auto &&visit) {
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx)
                        {
                            auto f = grid.find(key(o.x + dx * cell, o.y + dy * cell));
                            if (f == grid.end())
                                continue;
                            for (auto i : f->second)
                            {
                                const double d = length(hosts[i].first - o);
                                if (d <= reach)
                                    visit(i, d);
                            }
                        }
                };
                std::unordered_map<std::string, std::size_t> votes;
                for (auto &[o, m] : markers)
                {
                    std::size_t best = SIZE_MAX;
                    double bd = 1e30;
                    near(o, [&](std::size_t i, double d) {
                        if (d < bd)
                        {
                            bd = d;
                            best = i;
                        }
                    });
                    if (best != SIZE_MAX)
                        ++votes[hosts[best].second->property("model")];
                }
                std::set<std::string> screen_models;
                for (auto &[m, v] : votes)
                    if (v >= 2 && 2 * v >= instances[m])
                        screen_models.insert(m);
                std::unordered_map<Entity *, std::size_t> tagged;
                std::size_t hosted = 0;
                for (auto &[o, m] : markers)
                {
                    std::size_t best = SIZE_MAX;
                    double bd = 1e30;
                    near(o, [&](std::size_t i, double d) {
                        if (!screen_models.count(hosts[i].second->property("model")))
                            return;
                        ++tagged[hosts[i].second];
                        if (d < bd)
                        {
                            bd = d;
                            best = i;
                        }
                    });
                    if (best != SIZE_MAX)
                    {
                        ++hosted;
                        m->set_property("_resource_rui_screen_host", std::to_string(hosts[best].second->id));
                    }
                }
                for (auto &[e, n] : tagged)
                {
                    e->set_property("_resource_prop_kind", "rui_screen");
                    e->set_property("_resource_rui_screen_markers", std::to_string(n));
                }
                std::string models;
                for (auto &m : screen_models)
                    models += (models.empty() ? "" : ", ") + m;
                warnings.push_back(
                    "Apex screens: " + std::to_string(markers.size()) + " apex_screen markers, " +
                    std::to_string(hosted) + " hosted, " + std::to_string(tagged.size()) +
                    " props tagged rui_screen (models: " + (models.empty() ? std::string("none") : models) + ").");
            }
        }
        // Baked light probes (0x65..0x68, parent infos 0x04, world lights 0x36): per-prop probe index by
        // sprp row (the prop's _resource_import_ordinal) plus the world probe tree, kept in a sidecar.
        std::string lightprobe_file;
        {
            const std::size_t sprp_rows = props.sprp_rows;
            ApexLightProbeSet probes;
            std::vector<std::string> probe_warnings;
            if (apex_lightprobes_from_lumps(L.get(0x65), L.get(0x66), L.get(0x67), L.get(0x68), L.get(0x04),
                                            L.get(0x36), sprp_rows, probes, probe_warnings))
            {
                if (!probes.prop_probe.empty())
                    for (auto &e : next.entities)
                    {
                        const auto partition = e.property("_resource_import_partition");
                        if (!partition.starts_with("sprp"))
                            continue;
                        const std::string ordinal(e.property("_resource_import_ordinal"));
                        char *end = nullptr;
                        const auto row = std::strtoull(ordinal.c_str(), &end, 10);
                        if (end == ordinal.c_str() || *end || row >= probes.prop_probe.size())
                            continue;
                        e.set_property("_resource_source_sprp_lightprobe", std::to_string(probes.prop_probe[row]));
                    }
                const auto file = import_cache_file(path, L.get(0x65), ".lightprobes.bin");
                if (!file.empty() && save_apex_lightprobes(file, probes))
                    lightprobe_file = file.string();
                else
                    probe_warnings.push_back("Light-probe sidecar could not be written to the RUT cache.");
                probe_warnings.push_back("Light probes: " + std::to_string(probes.probes.size()) + " probes, " +
                                         std::to_string(probes.prop_probe.size()) + " per-prop indices, " +
                                         std::to_string(probes.refs.size()) + " world references.");
            }
            for (auto &w : probe_warnings)
                warnings.push_back(w);
        }
        BspImportReport result;
        result.version = bsp_version;
        result.revision = u32(L.header, 8);
        result.source_bytes = L.header.size();
        result.source_sha256 = sha256_hex(L.header);
        result.omitted_submodel_meshes = mesh_count - count;
        std::size_t admitted_vertices = 0, admitted_triangles = 0;
        next.terrains.reserve(count);
        std::vector<std::pair<ObjectId, std::uint32_t>> portal_meshes;
        // LevelInfo (0x7B) orders world meshes: [0,opaque) opaque, [opaque,decal) decals,
        // [decal,transparent) transparent, then a non-editable tail including sky tools and light blockers.
        std::size_t decal_first = SIZE_MAX, decal_end = SIZE_MAX, sky_first = SIZE_MAX;
        {
            // 36 bytes from header version 46, 32 below; the 3 mesh range ends are
            // the first 3 dwords of both.
            auto level = L.get(0x7b);
            const std::size_t level_bytes = bsp_version < 46 ? 32 : 36;
            if (level.size() >= 12)
            {
                decal_first = u32(level, 0);
                decal_end = u32(level, 4);
                sky_first = u32(level, 8);
                if (!(decal_first <= decal_end && decal_end <= sky_first))
                    decal_first = decal_end = sky_first = SIZE_MAX;
            }
            if (level.size() != level_bytes)
                warnings.push_back("LevelInfo (lump 0x7B) holds " + std::to_string(level.size()) + " bytes, header " +
                                   "version " + std::to_string(bsp_version) + " uses " +
                                   std::to_string(level_bytes) + ".");
            if (sky_first == SIZE_MAX)
                warnings.push_back("LevelInfo (lump 0x7B) gives no usable mesh ranges: decals and the meshes the "
                                   "game never draws are imported as ordinary world surfaces.");
        }
        next.apex_sky = apex_sky::capture(L, first, count, sky_first, warnings);
        // Baked sky lightmaps: 0x53 holds {u8 type, u8, u16, u16 width, u16 height} per page. Only a page of type 1
        // owns data in 0x62: two width*height RGBA8 images (light colour in sRGB with the intensity byte in alpha,
        // then sky direction and sun visibility, linear). The first image of every such page is stacked into one
        // atlas written beside the BSP for the viewport preview. Every header keeps its entry, because a material
        // sort names its page by header row. Below header version 47 the game reads 0x62 and ignores it.
        struct LightmapPage
        {
            std::size_t width, height, offset, atlas_y;
            bool data; // the page has its 2 images in lump 0x62
        };
        std::vector<LightmapPage> lightmap_pages;
        std::size_t atlas_w = 0, atlas_h = 0;
        std::string lightmap_file;
        {
            auto headers = L.get(0x53);
            auto data = bsp_version >= 47 ? L.get(0x62) : Data{};
            std::size_t at = 0, wanted = 0;
            for (std::size_t o = 0; o + 8 <= headers.size(); o += 8)
            {
                LightmapPage page{u16(headers, o + 4), u16(headers, o + 6), at, atlas_h, false};
                const auto bytes = page.width * page.height * 4;
                if (realtime_lightmap_page(headers[o]) && bytes)
                {
                    wanted += bytes * 2;
                    // The pages are contiguous: once one does not fit, the later ones have no data either.
                    page.data = wanted == at + bytes * 2 && wanted <= data.size();
                }
                if (page.data)
                {
                    at += bytes * 2;
                    atlas_w = std::max(atlas_w, page.width);
                    atlas_h += page.height;
                }
                lightmap_pages.push_back(page);
            }
            if (!data.empty() && data.size() != wanted)
                warnings.push_back("Baked lightmap lump 0x62 holds " + std::to_string(data.size()) +
                                   " bytes; its type 1 pages need " + std::to_string(wanted) + ".");
            if (atlas_h)
            {
                std::vector<std::uint8_t> atlas(atlas_w * atlas_h * 4, 0);
                for (auto &page : lightmap_pages)
                    for (std::size_t y = 0; page.data && y < page.height; ++y)
                        std::copy_n(data.begin() + page.offset + y * page.width * 4, page.width * 4,
                                    atlas.begin() + (page.atlas_y + y) * atlas_w * 4);
                const auto file = import_cache_file(path, data, ".lightmap.rgba");
                std::ofstream out(file, std::ios::binary | std::ios::trunc);
                const std::uint32_t head[4] = {0x314d4c52u, std::uint32_t(atlas_w), std::uint32_t(atlas_h), 0};
                out.write(reinterpret_cast<const char *>(head), sizeof head);
                out.write(reinterpret_cast<const char *>(atlas.data()), std::streamsize(atlas.size()));
                // Second image of every page (directional data) in the same layout, for the native game shader
                // (lightmapTexture1).
                {
                    std::vector<std::uint8_t> atlas1(atlas_w * atlas_h * 4, 0);
                    for (auto &page : lightmap_pages)
                        for (std::size_t y = 0; page.data && y < page.height; ++y)
                            std::copy_n(data.begin() + page.offset + page.width * page.height * 4 + y * page.width * 4,
                                        page.width * 4, atlas1.begin() + (page.atlas_y + y) * atlas_w * 4);
                    auto file1 = file;
                    file1.replace_extension();
                    file1.replace_extension();
                    file1 += ".lightmap1.rgba";
                    std::ofstream out1(file1, std::ios::binary | std::ios::trunc);
                    out1.write(reinterpret_cast<const char *>(head), sizeof head);
                    out1.write(reinterpret_cast<const char *>(atlas1.data()), std::streamsize(atlas1.size()));
                }
                if (out)
                    lightmap_file = file.string();
                else
                {
                    lightmap_pages.clear();
                    warnings.push_back("Baked lightmap atlas could not be written to the RUT cache.");
                }
            }
        }
#include "map_bsp_apex_meshes.inl"
        // The S3 water table is built from leafwaterdata.
        // Preserve later water_body entities without assuming an S3 grid draw.
        const char *option = rsr::env_setting("RSR_PREVIEW_GENERATED_OCEAN");
        const bool generate_ocean = option && std::string_view(option) == "1";
        if (!generate_ocean)
            next.entities.front().set_property("_resource_import_water_source", "bsp");
        // Every water vertex also records its depth to the opaque world below for the viewport water preview.
        {
            double lo[2]{1e30, 1e30}, hi[2]{-1e30, -1e30}, floor_z = 1e30;
            for (std::size_t i = 0; i < position_count; ++i)
            {
                const double x = f32(positions, i * 12), y = f32(positions, i * 12 + 4);
                floor_z = std::min(floor_z, f32(positions, i * 12 + 8));
                lo[0] = std::min(lo[0], x);
                lo[1] = std::min(lo[1], y);
                hi[0] = std::max(hi[0], x);
                hi[1] = std::max(hi[1], y);
            }
            // Water detection from map data. Texdata flags 0x1000|0x2000 mark the depth-blended water family
            // (river/pool sheets,
            // foam, splashes, falls) and nothing else on the retail S3 maps checked (habitat, canyonlands, aqueduct,
            // composite,
            // phase runner). The material-path heuristic is only the fallback for
            // BSPs whose texdata carries no water flag at all (other compilers).
            auto lowered = [](std::string s) {
                for (auto &c : s)
                    c = c == '\\' ? '/' : char(std::tolower(static_cast<unsigned char>(c)));
                return s;
            };
            std::set<std::string> flagged_water, body_water;
            for (std::size_t t = 0; t < texture_count; ++t)
                if ((u32(textures, t * P::texdata_stride + 12) & 0x3000u) == 0x3000u)
                    flagged_water.insert(lowered(material_name(names, u32(textures, t * P::texdata_stride))));
            const bool water_flags = !flagged_water.empty();
            // A plane references a material. Its height alone supplies no footprint.
            const auto planes = L.get(0x24);
            std::set<std::string> plane_water;
            if (planes.size() % 12 == 0)
            {
                for (std::size_t p = 0; p < planes.size(); p += 12)
                {
                    const auto t = u32(planes, p + 8);
                    if (t >= texture_count || !std::isfinite(std::bit_cast<float>(u32(planes, p))))
                        continue;
                    const auto offset = u32(textures, t * P::texdata_stride);
                    if (offset < names.size() && names[offset])
                        plane_water.insert(material_name(names, offset));
                }
            }
            else
                warnings.push_back("Ignoring malformed leafwaterdata (expected 12-byte records).");
            for (const auto &e : next.entities)
                if (e.property("classname") == "water_body")
                {
                    if (!generate_ocean)
                        break;
                    const auto material = e.property("material");
                    if (!material.empty())
                        body_water.insert(lowered(material));
                }
            auto water_name = [&](const std::string &material) {
                const auto s = lowered(material);
                if (plane_water.count(s) || body_water.count(s))
                    return true;
                if (water_flags)
                    return flagged_water.count(s) > 0;
                return (s.find("/water/") != std::string::npos || s.find("oceanwater") != std::string::npos) &&
                       s.find("waterfall") == std::string::npos && s.find("splash") == std::string::npos &&
                       s.find("puddle") == std::string::npos;
            };
            // Sheets (surfaces, not falls or spray cards): water materials whose area-weighted normal is mostly
            // vertical.
            std::set<std::string> water_sheets, water_all;
            {
                std::unordered_map<std::string, std::pair<double, double>> tilt;
                for (auto &t : next.terrains)
                {
                    if (t.materials.empty() || !water_name(t.materials.front()))
                        continue;
                    auto &acc = tilt[lowered(t.materials.front())];
                    for (auto &tri : t.triangles)
                    {
                        auto p = [&](unsigned k) {
                            auto q = t.vertices[tri.indices[k]].position;
                            return Vec3{q.x, q.y, q.z};
                        };
                        const auto n = cross(p(1) - p(0), p(2) - p(0));
                        const double a = length(n);
                        acc.first += a;
                        acc.second += std::abs(n.z);
                    }
                }
                for (auto &[m, acc] : tilt)
                {
                    water_all.insert(m);
                    if (acc.first > 0 && acc.second >= .8 * acc.first)
                        water_sheets.insert(m);
                }
            }
            auto water_sheet = [&](const std::string &material) {
                return water_sheets.count(lowered(material)) > 0;
            };
            {
                std::string all, sheets_text;
                for (auto &m : water_all)
                    all += (all.empty() ? "" : ";") + m;
                for (auto &m : water_sheets)
                    sheets_text += (sheets_text.empty() ? "" : ";") + m;
                if (!all.empty())
                {
                    next.entities.front().set_property("_resource_import_water_materials", all);
                    next.entities.front().set_property("_resource_import_water_sheets", sheets_text);
                    warnings.push_back("Water surfaces (" +
                                       std::string(plane_water.empty() ? "" : "leafwaterdata and ") +
                                       std::string(water_flags ? "texdata water flags" : "material-path fallback") +
                                       "): " + std::to_string(water_all.size()) + " materials, " +
                                       std::to_string(water_sheets.size()) + " sheets: " + sheets_text + ".");
                }
            }
            // The authored ocean quads S3 does not load become ordinary water surfaces of this map.
            if (!generate_ocean)
            {
                const auto ocean = append_ocean_surfaces(next, {L.get(0x2c), L.get(0x2e), L.get(0x2f)}, water_sheets);
                result.vertices += ocean.vertices;
                result.triangles += ocean.triangles;
                warnings.insert(warnings.end(), ocean.notes.begin(), ocean.notes.end());
            }
            // Ground lookup: opaque, non-water world triangles binned on an XY grid whose cell is the
            // mean ground-triangle footprint (about 1 triangle per bin); the ocean grid samples at the same cell.
            auto ground_surface = [&](const TerrainMesh &t) {
                return t.kind == TerrainMeshKind::Surface && !t.materials.empty() && !water_name(t.materials.front());
            };
            std::size_t ground_triangles = 0;
            for (const auto &t : next.terrains)
                if (ground_surface(t))
                    ground_triangles += t.triangles.size();
            const double span = lo[0] <= hi[0] ? std::max(hi[0] - lo[0], hi[1] - lo[1]) : 0.;
            const double bin = std::max(std::sqrt(std::max(hi[0] - lo[0], 1.) * std::max(hi[1] - lo[1], 1.) /
                                                  double(std::max<std::size_t>(ground_triangles, 1))),
                                        std::max(span, 1.) * std::numeric_limits<float>::epsilon());
            const bool bounded = lo[0] <= hi[0];
            const std::size_t nx = bounded ? std::size_t((hi[0] - lo[0]) / bin) + 1 : 0,
                              ny = bounded ? std::size_t((hi[1] - lo[1]) / bin) + 1 : 0;
            std::vector<std::array<Vec3, 3>> ground;
            std::vector<std::vector<std::uint32_t>> bins(nx * ny);
            for (auto &t : next.terrains)
            {
                if (!ground_surface(t))
                    continue;
                for (auto &tri : t.triangles)
                {
                    std::array<Vec3, 3> g;
                    for (unsigned k = 0; k < 3; ++k)
                    {
                        auto q = t.vertices[tri.indices[k]].position;
                        g[k] = {q.x, q.y, q.z};
                    }
                    const auto id = std::uint32_t(ground.size());
                    ground.push_back(g);
                    const auto bx0 = std::size_t(
                                   std::clamp((std::min({g[0].x, g[1].x, g[2].x}) - lo[0]) / bin, 0., double(nx - 1))),
                               bx1 = std::size_t(
                                   std::clamp((std::max({g[0].x, g[1].x, g[2].x}) - lo[0]) / bin, 0., double(nx - 1)));
                    const auto by0 = std::size_t(
                                   std::clamp((std::min({g[0].y, g[1].y, g[2].y}) - lo[1]) / bin, 0., double(ny - 1))),
                               by1 = std::size_t(
                                   std::clamp((std::max({g[0].y, g[1].y, g[2].y}) - lo[1]) / bin, 0., double(ny - 1)));
                    for (auto by = by0; by <= by1; ++by)
                        for (auto bx = bx0; bx <= bx1; ++bx)
                            bins[by * nx + bx].push_back(id);
                }
            }
            // Open water (no ground binned under the point) is as deep as the lowest world vertex below it.
            auto open_depth_at = [&](double z) {
                return bounded ? std::max(0., z - floor_z) : 0.;
            };
            auto depth_at = [&](double x, double y, double z) -> double {
                if (!bounded || x < lo[0] || y < lo[1] || x > hi[0] || y > hi[1])
                    return open_depth_at(z);
                const auto &list = bins[std::size_t((y - lo[1]) / bin) * nx + std::size_t((x - lo[0]) / bin)];
                double best = -1e30;
                bool above = false;
                for (auto id : list)
                {
                    const auto &g = ground[id];
                    const double d = (g[1].y - g[2].y) * (g[0].x - g[2].x) + (g[2].x - g[1].x) * (g[0].y - g[2].y);
                    if (std::abs(d) < 1e-9)
                        continue;
                    const double a = ((g[1].y - g[2].y) * (x - g[2].x) + (g[2].x - g[1].x) * (y - g[2].y)) / d,
                                 b = ((g[2].y - g[0].y) * (x - g[2].x) + (g[0].x - g[2].x) * (y - g[2].y)) / d,
                                 c = 1 - a - b;
                    if (a < -1e-6 || b < -1e-6 || c < -1e-6)
                        continue;
                    const double h = a * g[0].z + b * g[1].z + c * g[2].z;
                    if (h > z + 8)
                        above = true;
                    else if (h > best)
                        best = h;
                }
                return best > -1e29 ? std::max(0., z - best) : (above ? 0. : open_depth_at(z));
            };
            for (auto &t : next.terrains)
                if (!t.materials.empty() && water_name(t.materials.front()))
                    for (auto &v : t.vertices)
                        v.water_depth = float(depth_at(v.position.x, v.position.y, v.position.z));
            if (!body_water.empty())
            {
                // BSP water sheets (the authored sea around the playable area) lie above the water_body height: ocean
                // grid cells they
                // fully cover are dropped so the engine-ocean preview never blends a second surface under them.
                std::vector<std::array<Vec3, 3>> sheets;
                std::vector<std::vector<std::uint32_t>> sheet_bins(nx * ny);
                for (auto &t : next.terrains)
                {
                    if (t.kind != TerrainMeshKind::Surface || t.materials.empty() || !water_sheet(t.materials.front()))
                        continue;
                    for (auto &tri : t.triangles)
                    {
                        std::array<Vec3, 3> g;
                        for (unsigned k = 0; k < 3; ++k)
                        {
                            auto q = t.vertices[tri.indices[k]].position;
                            g[k] = {q.x, q.y, q.z};
                        }
                        const auto id = std::uint32_t(sheets.size());
                        sheets.push_back(g);
                        const auto bx0 = std::size_t(std::clamp((std::min({g[0].x, g[1].x, g[2].x}) - lo[0]) / bin, 0.,
                                                                double(nx - 1))),
                                   bx1 = std::size_t(std::clamp((std::max({g[0].x, g[1].x, g[2].x}) - lo[0]) / bin, 0.,
                                                                double(nx - 1)));
                        const auto by0 = std::size_t(std::clamp((std::min({g[0].y, g[1].y, g[2].y}) - lo[1]) / bin, 0.,
                                                                double(ny - 1))),
                                   by1 = std::size_t(std::clamp((std::max({g[0].y, g[1].y, g[2].y}) - lo[1]) / bin, 0.,
                                                                double(ny - 1)));
                        for (auto by = by0; by <= by1; ++by)
                            for (auto bx = bx0; bx <= bx1; ++bx)
                                sheet_bins[by * nx + bx].push_back(id);
                    }
                }
                auto under_sheet = [&](double x, double y, double z) {
                    if (!bounded || x < lo[0] || y < lo[1] || x > hi[0] || y > hi[1])
                        return false;
                    for (auto id : sheet_bins[std::min(ny - 1, std::size_t((y - lo[1]) / bin)) * nx +
                                              std::min(nx - 1, std::size_t((x - lo[0]) / bin))])
                    {
                        const auto &g = sheets[id];
                        const double d = (g[1].y - g[2].y) * (g[0].x - g[2].x) + (g[2].x - g[1].x) * (g[0].y - g[2].y);
                        if (std::abs(d) < 1e-9)
                            continue;
                        const double a = ((g[1].y - g[2].y) * (x - g[2].x) + (g[2].x - g[1].x) * (y - g[2].y)) / d,
                                     b = ((g[2].y - g[0].y) * (x - g[2].x) + (g[0].x - g[2].x) * (y - g[2].y)) / d,
                                     c = 1 - a - b;
                        if (a >= -1e-6 && b >= -1e-6 && c >= -1e-6 && a * g[0].z + b * g[1].z + c * g[2].z >= z - 1)
                            return true;
                    }
                    return false;
                };
                std::set<std::pair<std::string, double>> bodies;
                for (auto &e : next.entities)
                    if (e.property("classname") == "water_body")
                    {
                        const auto material = e.property("material"), height = e.property("height");
                        char *end = nullptr;
                        const double z = std::strtod(height.c_str(), &end);
                        if (!material.empty() && end != height.c_str() && std::isfinite(z))
                            bodies.emplace(material, z);
                    }
                // The ocean skirt reaches the world bound of the navigation/world profile.
                const double margin = ai_navigation_profile().extent;
                for (auto &[material, z] : bodies)
                {
                    if (!bounded)
                        break;
                    TerrainMesh mesh;
                    mesh.id = next.next_id++;
                    mesh.materials.push_back(material);
                    const double cell = bin;
                    const auto cx = std::uint32_t(std::ceil((hi[0] - lo[0]) / cell)),
                               cy = std::uint32_t(std::ceil((hi[1] - lo[1]) / cell));
                    const double x1 = lo[0] + cx * cell, y1 = lo[1] + cy * cell;
                    auto add = [&](double x, double y, double depth) {
                        TerrainVertex v;
                        v.position = {x, y, z};
                        v.uv = {x / 1024., y / 1024.};
                        v.water_depth = float(depth);
                        mesh.vertices.push_back(v);
                        return std::uint32_t(mesh.vertices.size() - 1);
                    };
                    auto quad = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
                        TerrainTriangle t0, t1;
                        t0.indices = {a, b, c};
                        t1.indices = {a, c, d};
                        mesh.triangles.push_back(t0);
                        mesh.triangles.push_back(t1);
                    };
                    for (std::uint32_t j = 0; j <= cy; ++j)
                        for (std::uint32_t i = 0; i <= cx; ++i)
                        {
                            const double x = lo[0] + i * cell, y = lo[1] + j * cell;
                            add(x, y, depth_at(x, y, z));
                        }
                    std::size_t covered = 0;
                    for (std::uint32_t j = 0; j < cy; ++j)
                        for (std::uint32_t i = 0; i < cx; ++i)
                        {
                            const double x = lo[0] + i * cell, y = lo[1] + j * cell;
                            if (under_sheet(x, y, z) && under_sheet(x + cell, y, z) && under_sheet(x, y + cell, z) &&
                                under_sheet(x + cell, y + cell, z) && under_sheet(x + cell * .5, y + cell * .5, z))
                            {
                                ++covered;
                                continue;
                            }
                            const auto a = j * (cx + 1) + i;
                            quad(a, a + 1, a + cx + 2, a + cx + 1);
                        }
                    if (covered)
                        warnings.push_back("Ocean surface for " + material + ": " + std::to_string(covered) +
                                           " grid cells under BSP water omitted.");
                    const double X0 = lo[0] - margin, Y0 = lo[1] - margin, X1 = x1 + margin, Y1 = y1 + margin;
                    auto rect = [&](double ax, double ay, double bx, double by) {
                        quad(add(ax, ay, open_depth_at(z)), add(bx, ay, open_depth_at(z)),
                             add(bx, by, open_depth_at(z)), add(ax, by, open_depth_at(z)));
                    };
                    rect(X0, Y0, X1, lo[1]);
                    rect(X0, y1, X1, Y1);
                    rect(X0, lo[1], lo[0], y1);
                    rect(x1, lo[1], X1, y1);
                    std::string terrain_error;
                    if (!validate_terrain(mesh, terrain_error))
                    {
                        warnings.push_back("Ocean surface for " + material + " skipped: " + terrain_error);
                        --next.next_id;
                        continue;
                    }
                    result.vertices += mesh.vertices.size();
                    result.triangles += mesh.triangles.size();
                    {
                        std::vector<float> ds;
                        for (auto &v : mesh.vertices)
                            ds.push_back(v.water_depth);
                        std::sort(ds.begin(), ds.end());
                        warnings.push_back(
                            "Ocean surface synthesised from water_body material " + material + " at height " +
                            std::to_string(z) + "; depth p10/p50/p90 " + std::to_string(ds[ds.size() / 10]) + "/" +
                            std::to_string(ds[ds.size() / 2]) + "/" + std::to_string(ds[ds.size() * 9 / 10]) + ".");
                    }
                    next.terrains.push_back(std::move(mesh));
                }
            }
        }
        need(!next.terrains.empty(), "Apex BSP has no recoverable world render triangles");
        if (next.apex_sky)
            warnings.push_back(std::to_string(next.apex_sky->meshes.size()) +
                               " BSP tail and sky tool meshes preserved for preview.");
        result.meshes = next.terrains.size();
        result.entities = next.entities.size();
        auto &world = next.entities.front();
        // Capabilities the editor reads from the import itself: compiled render meshes were recovered,
        // and vertex tint is declared only when a recovered vertex carries a non-default colour.
        world.set_property("_resource_import_recovered_render", "1");
        {
            const bool tinted = std::any_of(next.terrains.begin(), next.terrains.end(), [](const auto &mesh) {
                return std::any_of(mesh.vertices.begin(), mesh.vertices.end(),
                                   [](const auto &v) { return v.color != TerrainVertex{}.color; });
            });
            if (tinted)
                world.set_property("_resource_import_vertex_tint", "1");
        }
        if (!original_order.empty())
            world.set_property(entity_io::order_key, original_order);
        world.set_property("_resource_import_profile", "apex-s3-render-recovery");
        world.set_property("_resource_import_map", path.stem().string());
        if (!lightmap_file.empty())
            world.set_property("_resource_import_lightmap", lightmap_file);
        if (!lightprobe_file.empty())
            world.set_property("_resource_import_lightprobes", lightprobe_file);
        result.warnings = {
            "Recovered Apex Season 3 compiled world surfaces as editable indexed meshes; original brush construction "
            "is not reconstructed.",
            "Native BVH collision, lightmaps, cubemaps, editable portals and brush submodel geometry are not "
            "recovered; recompiling produces new data.",
            "Original material paths, UVs and vertex colours are retained."};
        result.warnings.insert(result.warnings.end(), warnings.begin(), warnings.end());
        if (!first && sky_first <= count)
            next.portal_data = portal::load(L, props, portal_meshes, next.next_id, next.terrains);
        result.warnings.insert(result.warnings.end(), L.notes.begin(), L.notes.end());
        output = std::move(next);
        report = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
