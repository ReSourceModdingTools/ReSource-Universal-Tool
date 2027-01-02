// Sky presets for every installed map (see rsr/map_sky_presets.hpp).
#include "modules/ReBuild/map_sky_presets.hpp"
#include "foundation/runtime_settings.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/runtime_settings.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "foundation/core.hpp"
#include "modules/ReBuild/map_bsp_import_apex_props.hpp"
#include "modules/ReBuild/map_bsp_import_props.hpp"
#include "modules/ReBuild/map_bsp_lump_read.hpp"
#include "foundation/map_entity_io_descriptor.hpp"
#include "foundation/map_vpk_source.hpp"
#include "formats/map_material_roles.hpp"
#include "foundation/guid.hpp"
#include "map_editor_quick_presets.hpp"
#include "foundation/universal.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "rapidjson/document.h"
#include "rapidjson/prettywriter.h"
#include "rapidjson/stringbuffer.h"
#include "formats/asset_locator.hpp"
#include "engine/map_asset_preview.hpp"
#include "modules/ReBuild/map_geometry_transform.hpp"
#include <cctype>
#include "formats/map_model_thumbnails.hpp"
#include "modules/ReBuild/map_import_lighting.hpp"
#include "engine/material_preview.hpp"
#include "engine/map_graphics_device.hpp"
#include "engine/model_material.hpp"
#include "formats/model_preview.hpp"
#include "formats/texture_export_options.hpp"
#include "engine/texture_streaming.hpp"
#include <chrono>
#include <cstring>
#include <iomanip>
#include <algorithm>
#include <cmath>
#include <atomic>
#include <cstdio>
#include <cwctype>
#include <fstream>
#include <locale>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
namespace rsr::map
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
// Bumped when the extraction rule changes, so cached results are read again.
constexpr int extractor_version = 4; // 4: most specific spawn kind; 3: median player spawn origin; 2: mean
std::uint32_t le32(const Bytes &b, std::size_t p)
{
    return p <= b.size() && b.size() - p >= 4 ? std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 |
                                                    std::uint32_t(b[p + 2]) << 16 | std::uint32_t(b[p + 3]) << 24
                                              : 0;
}
std::uint32_t le16(const Bytes &b, std::size_t p)
{
    return p <= b.size() && b.size() - p >= 2 ? std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 : 0;
}
std::string ascii_lower(std::string s)
{
    for (auto &c : s)
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    return s;
}
std::string number(double n)
{
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o.precision(9);
    o << n;
    return o.str();
}
std::string vec_text(Vec3 p)
{
    return number(p.x) + " " + number(p.y) + " " + number(p.z);
}
// Game of a Respawn BSP, from its header version.
std::string game_of_version(std::uint32_t version)
{
    // Apex Season 3: every header version its loader accepts (rsr/map_bsp_lump_read.hpp).
    return version == 37                                                              ? "TF|2"
           : version >= bsp::engine_version_first && version <= bsp::engine_version_last ? "Apex S3"
                                                                                         : std::string();
}
// The members of one map VPK set, by lower-case file name.
struct MapFiles
{
    Package package;
    std::unordered_map<std::string, std::size_t> by_name;
    explicit MapFiles(const std::filesystem::path &dir_vpk) : package(open_vpk(dir_vpk))
    {
        for (std::size_t i = 0; i < package.assets.size(); ++i)
        {
            auto name = package.assets[i].name;
            std::replace(name.begin(), name.end(), '\\', '/');
            const auto slash = name.find_last_of('/');
            by_name.emplace(ascii_lower(slash == name.npos ? name : name.substr(slash + 1)), i);
        }
    }
    bool has(const std::string &name) const
    {
        return by_name.contains(ascii_lower(name));
    }
    Bytes read(const std::string &name) const
    {
        auto it = by_name.find(ascii_lower(name));
        if (it == by_name.end())
            return {};
        auto out = export_vpk(package, package.assets[it->second], false);
        return out.files.empty() ? Bytes{} : std::move(out.files.front().bytes);
    }
};
fs::path rut_root()
{
    wchar_t p[32768];
    const auto n = GetModuleFileNameW(nullptr, p, 32768);
    if (!n || n == 32768)
        return {};
    return fs::path(p).parent_path().parent_path();
}
// --------------------------------------------------------------- cache file
struct Stamp
{
    std::uint64_t size{}, time{};
    bool operator==(const Stamp &) const = default;
};
Stamp stamp_of(const fs::path &p)
{
    std::error_code ec;
    Stamp s;
    s.size = fs::file_size(p, ec);
    if (ec)
        return {};
    const auto t = fs::last_write_time(p, ec);
    if (!ec)
        s.time = std::uint64_t(t.time_since_epoch().count());
    return s;
}
struct Cached
{
    MapSkyEntry entry;
    Stamp stamp;
    int version{};
};
void write_pairs(rapidjson::PrettyWriter<rapidjson::StringBuffer> &out, const char *key,
                 const std::vector<std::pair<std::string, std::string>> &list)
{
    out.Key(key);
    out.StartObject();
    for (const auto &[k, v] : list)
    {
        out.Key(k.c_str());
        out.String(v.c_str());
    }
    out.EndObject();
}
bool save_cache(const std::vector<Cached> &rows)
{
    rapidjson::StringBuffer buffer;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> out(buffer);
    out.SetIndent(' ', 1);
    out.StartObject();
    out.Key("kind");
    out.String("sky-presets-cache");
    out.Key("maps");
    out.StartArray();
    for (const auto &r : rows)
    {
        const auto &e = r.entry;
        out.StartObject();
        out.Key("vpk");
        out.String(e.vpk.c_str());
        out.Key("size");
        out.Uint64(r.stamp.size);
        out.Key("time");
        out.Uint64(r.stamp.time);
        out.Key("version");
        out.Int(r.version);
        out.Key("map");
        out.String(e.map.c_str());
        out.Key("game");
        out.String(e.game.c_str());
        out.Key("reason");
        out.String(e.reason.c_str());
        if (e.ok)
        {
            out.Key("source");
            out.String(e.preset.source.c_str());
            out.Key("sky_props");
            out.StartArray();
            for (const auto &q : e.preset.sky_props)
            {
                out.StartObject();
                out.Key("model");
                out.String(q.model.c_str());
                out.Key("offset");
                out.String(q.offset.c_str());
                out.Key("angles");
                out.String(q.angles.c_str());
                out.Key("modelscale");
                out.String(q.modelscale.c_str());
                out.EndObject();
            }
            out.EndArray();
            write_pairs(out, "sky_camera", e.preset.sky_camera);
            write_pairs(out, "light_environment", e.preset.light_environment);
            if (e.preset.spawns)
            {
                out.Key("spawn_origin");
                out.StartArray();
                for (const double c : e.preset.spawn_origin)
                    out.Double(c);
                out.EndArray();
            }
        }
        out.EndObject();
    }
    out.EndArray();
    out.EndObject();
    const auto path = map_sky_presets_file();
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    auto tmp = path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f << buffer.GetString();
        if (!f)
            return false;
    }
    fs::rename(tmp, path, ec);
    return !ec;
}
std::vector<Cached> load_cache()
{
    std::vector<Cached> rows;
    Bytes bytes;
    try
    {
        bytes = rsr::read_file(map_sky_presets_file());
    }
    catch (const std::exception &)
    {
        return rows;
    }
    rapidjson::Document j;
    j.Parse(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    if (j.HasParseError() || !j.IsObject() || !j.HasMember("maps") || !j["maps"].IsArray())
        return rows;
    auto text = [](const rapidjson::Value &v, const char *key) {
        return v.HasMember(key) && v[key].IsString() ? std::string(v[key].GetString()) : std::string();
    };
    auto pairs = [](const rapidjson::Value &v, const char *key, std::vector<std::pair<std::string, std::string>> &out) {
        if (!v.HasMember(key) || !v[key].IsObject())
            return;
        for (auto m = v[key].MemberBegin(); m != v[key].MemberEnd(); ++m)
            if (m->value.IsString())
                out.emplace_back(m->name.GetString(), m->value.GetString());
    };
    for (const auto &v : j["maps"].GetArray())
    {
        if (!v.IsObject())
            continue;
        Cached r;
        r.entry.vpk = text(v, "vpk");
        r.entry.map = text(v, "map");
        r.entry.game = text(v, "game");
        r.entry.reason = text(v, "reason");
        if (v.HasMember("size") && v["size"].IsUint64())
            r.stamp.size = v["size"].GetUint64();
        if (v.HasMember("time") && v["time"].IsUint64())
            r.stamp.time = v["time"].GetUint64();
        if (v.HasMember("version") && v["version"].IsInt())
            r.version = v["version"].GetInt();
        auto &p = r.entry.preset;
        p.source = text(v, "source");
        p.game = r.entry.game;
        pairs(v, "sky_camera", p.sky_camera);
        pairs(v, "light_environment", p.light_environment);
        if (v.HasMember("spawn_origin") && v["spawn_origin"].IsArray() && v["spawn_origin"].Size() == 3)
        {
            const auto &o = v["spawn_origin"];
            p.spawns = o[0].IsNumber() && o[1].IsNumber() && o[2].IsNumber();
            for (unsigned c = 0; p.spawns && c < 3; ++c)
                p.spawn_origin[c] = o[c].GetDouble();
        }
        if (v.HasMember("sky_props") && v["sky_props"].IsArray())
            for (const auto &q : v["sky_props"].GetArray())
                if (q.IsObject() && !text(q, "model").empty())
                    p.sky_props.push_back({text(q, "model"), text(q, "offset"), text(q, "angles"),
                                           text(q, "modelscale")});
        r.entry.ok = r.entry.reason.empty() && !p.sky_camera.empty() && !p.sky_props.empty();
        if (!r.entry.vpk.empty() && !r.entry.map.empty())
            rows.push_back(std::move(r));
    }
    return rows;
}
// --------------------------------------------------------------- readable names
// Map ids are words joined by '_'. The leading words most maps of a game share (their mode/prefix words) say nothing
// about the map, so they are dropped where a map starts with them; the rest is title-cased. Derived from the
// installed maps, so no word list is kept.
void apply_names(std::vector<MapSkyEntry> &entries)
{
    auto words = [](const std::string &id) {
        std::vector<std::string> w;
        std::string cur;
        for (char c : id)
            if (c == '_')
            {
                if (!cur.empty())
                    w.push_back(std::move(cur));
                cur.clear();
            }
            else
                cur += c;
        if (!cur.empty())
            w.push_back(std::move(cur));
        return w;
    };
    std::map<std::string, std::vector<std::size_t>> by_game;
    for (std::size_t i = 0; i < entries.size(); ++i)
        by_game[entries[i].game].push_back(i);
    for (auto &[game, list] : by_game)
    {
        std::vector<std::vector<std::string>> all;
        for (auto i : list)
            all.push_back(words(ascii_lower(entries[i].map)));
        std::vector<std::string> prefix;
        for (;;)
        {
            std::map<std::string, std::size_t> count;
            for (const auto &w : all)
                if (w.size() > prefix.size() + 1 && std::equal(prefix.begin(), prefix.end(), w.begin()))
                    ++count[w[prefix.size()]];
            auto best = std::max_element(count.begin(), count.end(),
                                         [](const auto &a, const auto &b) { return a.second < b.second; });
            if (best == count.end() || best->second * 2 <= all.size())
                break;
            prefix.push_back(best->first);
        }
        for (std::size_t k = 0; k < list.size(); ++k)
        {
            const auto &w = all[k];
            std::size_t drop = 0;
            while (drop < prefix.size() && drop + 1 < w.size() && w[drop] == prefix[drop])
                ++drop;
            std::string name;
            for (std::size_t i = drop; i < w.size(); ++i)
            {
                auto t = w[i];
                if (!t.empty() && t[0] >= 'a' && t[0] <= 'z')
                    t[0] = char(t[0] - 'a' + 'A');
                name += (name.empty() ? "" : " ") + t;
            }
            entries[list[k]].preset.name = name.empty() ? entries[list[k]].map : name;
        }
    }
    // Unique names: a name two games share gets its game, then its map id if still shared.
    for (int pass = 0; pass < 2; ++pass)
    {
        std::map<std::string, std::size_t> count;
        for (const auto &e : entries)
            ++count[e.preset.name];
        for (auto &e : entries)
            if (count[e.preset.name] > 1)
                e.preset.name += pass == 0 ? " (" + e.game + ")" : " " + e.map;
    }
}
// --------------------------------------------------------------- service
struct Service
{
    std::mutex mutex;
    std::vector<Cached> rows;
    std::atomic<std::uint64_t> revision{1};
    std::atomic<bool> started{}, running{};
    std::atomic<std::size_t> done{}, total{};
    rsr::map::StopWorker thread;
};
// Never destroyed: the reader may be mid-map at exit, and the statics it uses (catalogs, packages) can already be
// gone then, so the process ends it instead of a join during static destruction.
Service &service()
{
    static Service &s = *new Service;
    return s;
}
void run(std::stop_token stop)
{
    auto &s = service();
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    s.running = true;
    {
        auto rows = load_cache();
        std::lock_guard lock(s.mutex);
        s.rows = std::move(rows);
    }
    ++s.revision;
    // Every configured or detected game install, each listed once.
    std::vector<RetailMapVpk> maps;
    std::set<std::wstring> seen;
    auto add = [&](std::vector<RetailMapVpk> list) {
        for (auto &m : list)
        {
            auto key = m.dir_vpk.lexically_normal().wstring();
            std::transform(key.begin(), key.end(), key.begin(), ::towlower);
            if (seen.insert(key).second)
                maps.push_back(std::move(m));
        }
    };
    std::string error;
    add(list_retail_apex_maps(error));
    for (const auto &candidate : universal_game_candidates())
    {
        if (stop.stop_requested())
            break;
        error.clear();
        const auto root = normalize_game_install(path_utf8(candidate));
        if (!root.empty())
            add(list_retail_apex_maps_at(root, error));
    }
    s.total = maps.size();
    for (const auto &vpk : maps)
    {
        if (stop.stop_requested())
            break;
        const auto key = path_text(vpk.dir_vpk, false);
        const auto stamp = stamp_of(vpk.dir_vpk);
        bool fresh = false;
        {
            std::lock_guard lock(s.mutex);
            for (const auto &r : s.rows)
                if (r.entry.vpk == key && r.stamp == stamp && r.version == extractor_version)
                    fresh = true;
        }
        if (!fresh)
        {
            Cached row;
            row.stamp = stamp;
            row.version = extractor_version;
            extract_map_sky_preset(vpk.dir_vpk, vpk.map, row.entry);
            std::vector<Cached> rows;
            {
                std::lock_guard lock(s.mutex);
                std::erase_if(s.rows, [&](const Cached &r) { return r.entry.vpk == key; });
                s.rows.push_back(std::move(row));
                rows = s.rows;
            }
            save_cache(rows);
            ++s.revision;
        }
        ++s.done;
    }
    s.running = false;
    ++s.revision;
}
}
SkyCellScan scan_sky_cells(const std::function<Bytes(unsigned)> &lump)
{
    // Cells (0x6b): 8-byte records {portal count, first portal, flags, water}; flag bit 1 (mask 2) marks the 3D sky
    // cell.
    // Cell c's AABB tree root is node c (0x77, 32 bytes: +12 child count | first child<<8, +28 ref count | first
    // ref<<8). Object refs (0x78) below the LevelInfo (0x7b) prop base address meshes; base+n is static prop n.
    // Static prop n's row sits at the sprp payload's row base + n*64.
    SkyCellScan out;
    constexpr unsigned cells_id = 0x6b, nodes_id = 0x77, refs_id = 0x78, level_id = 0x7b, game_id = 0x23;
    const auto cells = lump(cells_id), nodes = lump(nodes_id), refs = lump(refs_id), level = lump(level_id),
               game = lump(game_id);
    out.cells = cells.size() / 8;
    const std::size_t node_count = nodes.size() / 32, ref_count = refs.size() / 4;
    if (!out.cells || node_count < out.cells || level.size() < 12)
    {
        out.note = "The BSP has no cell data";
        return out;
    }
    const std::uint32_t base = (le32(level, 8) + 63u) & ~63u;
    std::vector<char> seen(node_count, 0);
    for (std::size_t c = 0; c < out.cells; ++c)
    {
        if (!(le16(cells, c * 8 + 4) & 2))
            continue;
        ++out.sky_cells;
        std::vector<std::size_t> stack{c};
        while (!stack.empty())
        {
            const auto n = stack.back();
            stack.pop_back();
            if (n >= node_count || seen[n])
                continue;
            seen[n] = 1;
            const auto child = le32(nodes, n * 32 + 12), object = le32(nodes, n * 32 + 28);
            for (std::size_t k = 0, first = (child >> 8) & 0x3fffff; k < (child & 255); ++k)
                stack.push_back(first + k);
            for (std::size_t k = 0, first = (object >> 8) & 0x3fffff; k < (object & 255) && first + k < ref_count; ++k)
            {
                const auto id = le32(refs, (first + k) * 4);
                if (id >= base)
                    out.prop_ordinals.push_back(id - base);
                else
                    ++out.sky_meshes;
            }
        }
    }
    // The payload position by the importer's own rule, so the row offsets agree with the imported props.
    std::string sprp_error;
    if (const auto sprp = locate_apex_sprp(game, 0, sprp_error); sprp && sprp->size >= 4)
        out.sprp_row_base = sprp->offset + 4 + std::uint64_t(le32(game, sprp->offset)) * 128 + 12;
    if (!out.sky_cells)
        out.note = "The BSP has no sky cell";
    return out;
}
std::vector<std::pair<std::string, std::string>> sky_preset_keys(const Entity &e)
{
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto &[k, v] : e.properties)
        if (k != "origin" && k != "classname" && !k.starts_with("_resource_"))
            out.emplace_back(k, v);
    return out;
}
bool extract_map_sky_preset(const std::filesystem::path &dir_vpk, const std::string &map, MapSkyEntry &entry)
{
    entry = {};
    entry.map = map;
    entry.vpk = path_text(dir_vpk, false);
    try
    {
        const MapFiles files(dir_vpk);
        const auto bsp_name = map + ".bsp";
        const auto bsp = files.read(bsp_name);
        if (bsp.size() < 16 || le32(bsp, 0) != 0x50534272)
        {
            entry.reason = "The VPK has no readable " + bsp_name;
            return false;
        }
        const auto version = le32(bsp, 4);
        entry.game = game_of_version(version);
        if (entry.game.empty())
        {
            entry.reason =
                "BSP version " + std::to_string(version) + " is not one RUT reads (TF|2 37, Apex S3 44 to 47)";
            return false;
        }
        // Lump <id> by the shared read-side rule (rsr/map_bsp_lump_read.hpp), with the set's members as the lump
        // files: the <map>.bsp.<id>.bsp_lump member replaces the BSP's own range, the header length bounds both.
        auto lump = [&](unsigned id) -> Bytes {
            return map::bsp::read_lump(
                       bsp, bsp.size(), id,
                       [&](unsigned lump_id, std::uint64_t limit) -> std::optional<Bytes> {
                           for (const auto &suffix : map::bsp::lump_file_suffixes(lump_id))
                               if (files.has(bsp_name + suffix))
                               {
                                   auto bytes = files.read(bsp_name + suffix);
                                   if (bytes.size() > limit)
                                       bytes.resize(static_cast<std::size_t>(limit));
                                   return bytes;
                               }
                           return std::nullopt;
                       },
                       [&](std::uint64_t offset, std::uint64_t size) {
                           const auto from = bsp.begin() + std::ptrdiff_t(offset);
                           return Bytes(from, from + std::ptrdiff_t(size));
                       })
                .bytes;
        };
        std::vector<Entity> entities;
        BspPropEntityRecovery recovered;
        std::string error;
        std::vector<BspImportEntityPartition> partitions;
        const auto prefix = map + "_";
        if (version != 37)
        {
            // Partitions: the descriptor lump (0x18) names them; without it, every <map>_*.ent the set ships. A bad
            // name in the list costs only that partition.
            const auto entities_lump = lump(0), descriptor = lump(0x18);
            std::vector<std::string> suffixes, problems;
            if (!descriptor.empty())
                suffixes = entity_io::descriptor_names(std::string(descriptor.begin(), descriptor.end()),
                                                       !entities_lump.empty(), &problems);
            else
            {
                for (const auto &[name, index] : files.by_name)
                    if (name.starts_with(ascii_lower(prefix)) && name.ends_with(".ent"))
                        suffixes.push_back(name.substr(prefix.size(), name.size() - prefix.size() - 4));
                std::sort(suffixes.begin(), suffixes.end());
            }
            for (const auto &suffix : suffixes)
                if (auto bytes = files.read(prefix + suffix + ".ent"); !bytes.empty())
                    partitions.push_back({suffix, std::move(bytes)});
            if (!recover_apex_bsp_props_and_entities(entities_lump, lump(0x23), partitions, 1, recovered, error))
            {
                entry.reason = "Entities and static props were not recovered: " + error;
                return false;
            }
            entities = recovered.entities;
        }
        else
        {
            // TF|2: the entity lump as the BSP importer reads it, then its partitions and static props.
            auto text_lump = lump(0);
            if (!text_lump.empty() && text_lump.back() == 0)
                text_lump.pop_back();
            std::string text;
            text.reserve(text_lump.size() * 2);
            for (auto c : text_lump)
            {
                if (!c)
                {
                    entry.reason = "Embedded NUL in BSP entity text";
                    return false;
                }
                if (c == '\\')
                    text += '\\';
                text += char(c);
            }
            Document doc;
            if (!parse(text, doc, error))
            {
                entry.reason = "Entity lump: " + error;
                return false;
            }
            std::vector<std::string> paths;
            if (!discover_titanfall2_entity_partitions(bsp, map, paths, error))
            {
                entry.reason = "Entity partitions: " + error;
                return false;
            }
            for (const auto &relative : paths)
            {
                const auto file = path_text(path_utf8(relative).filename(), false);
                if (!file.starts_with(prefix) || !file.ends_with(".ent"))
                    continue;
                partitions.push_back({file.substr(prefix.size(), file.size() - prefix.size() - 4), files.read(file)});
            }
            if (!recover_titanfall2_bsp_props_and_sidecars(bsp, partitions, doc.next_id ? doc.next_id : 1, recovered,
                                                           error))
            {
                entry.reason = "Static props were not recovered: " + error;
                return false;
            }
            entities = std::move(doc.entities);
            entities.insert(entities.end(), recovered.entities.begin(), recovered.entities.end());
        }
        const Entity *camera = nullptr, *sun = nullptr;
        std::size_t cameras = 0;
        for (const auto &e : entities)
        {
            const auto cls = e.property("classname");
            if (rb_class_is_s3("sky_camera", cls) && !cameras++)
                camera = &e;
            if (!sun && rb_class_is_s3("sun_light", cls))
                sun = &e;
        }
        if (!camera)
        {
            entry.reason = "No sky_camera entity";
            return false;
        }
        const auto scan = scan_sky_cells(lump);
        if (!scan.sky_cells)
        {
            entry.reason = scan.note.empty() ? "The BSP has no sky cell" : scan.note;
            return false;
        }
        // Static prop n of the sky cells: the recovered prop whose sprp row ordinal is n.
        const std::unordered_set<std::uint32_t> ordinals(scan.prop_ordinals.begin(), scan.prop_ordinals.end());
        std::unordered_set<ObjectId> members;
        for (const auto &p : recovered.provenance)
            if (p.partition.starts_with("sprp") && ordinals.contains(p.ordinal))
                members.insert(p.entity);
        auto &preset = entry.preset;
        preset.source = map + ".bsp";
        preset.game = entry.game;
        preset.sky_camera = sky_preset_keys(*camera);
        if (sun)
            preset.light_environment = sky_preset_keys(*sun);
        const Vec3 origin = camera->origin();
        {
            // The most specific player-spawn kind present: the map's own player starts, then human spawns, then any
            // spawn point (modes park unused spawns far outside the play space); per-axis median within it.
            std::array<std::vector<double>, 3> axis;
            for (const char *kind : {"player_start", "human_spawn", "spawn_point"})
            {
                for (const auto &e : entities)
                    if (rb_class_is_s3(kind, e.property("classname")))
                    {
                        const Vec3 o = e.origin();
                        axis[0].push_back(o.x);
                        axis[1].push_back(o.y);
                        axis[2].push_back(o.z);
                    }
                if (!axis[0].empty())
                    break;
            }
            if (!axis[0].empty())
            {
                preset.spawns = true;
                for (unsigned a = 0; a < 3; ++a)
                {
                    auto &v = axis[a];
                    std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(v.size() / 2), v.end());
                    preset.spawn_origin[a] = v[v.size() / 2];
                }
            }
        }
        for (const auto &e : entities)
        {
            if (!members.contains(e.id))
                continue;
            const auto model = e.property("model");
            if (model.empty() || !e.brushes.empty())
                continue;
            const auto scale = e.property("modelscale");
            preset.sky_props.push_back(
                {model, vec_text(e.origin() - origin), e.property("angles"), scale.empty() ? "1" : scale});
        }
        if (preset.sky_props.empty())
        {
            entry.reason = std::to_string(scan.sky_cells) + " sky cells hold no static props (" +
                           std::to_string(scan.sky_meshes) + " BSP sky meshes, which a sky preset does not carry)";
            preset = {};
            return false;
        }
        entry.ok = true;
        return true;
    }
    catch (const std::exception &e)
    {
        entry.reason = e.what();
        entry.ok = false;
        return false;
    }
}
bool installed_map_sky(const std::string &map, SkyPreset &preset, std::string &why)
{
    std::string error;
    const auto maps = list_retail_apex_maps(error);
    const auto it = std::find_if(maps.begin(), maps.end(), [&](const RetailMapVpk &v) { return v.map == map; });
    if (it == maps.end())
    {
        why = "no installed map VPK carries " + map + (error.empty() ? "" : " (" + error + ")");
        return false;
    }
    MapSkyEntry entry;
    const bool ok = extract_map_sky_preset(it->dir_vpk, it->map, entry) && entry.ok;
    preset = std::move(entry.preset);
    why = ok ? "" : entry.reason;
    return ok;
}
void map_sky_presets_request()
{
    auto &s = service();
    bool expected = false;
    if (s.started.compare_exchange_strong(expected, true))
        s.thread = rsr::map::StopWorker([](std::stop_token stop) { run(stop); });
}
std::uint64_t map_sky_presets_revision()
{
    return service().revision.load();
}
std::vector<MapSkyEntry> map_sky_presets_entries()
{
    auto &s = service();
    std::vector<MapSkyEntry> out;
    {
        std::lock_guard lock(s.mutex);
        for (const auto &r : s.rows)
            out.push_back(r.entry);
    }
    apply_names(out);
    std::sort(out.begin(), out.end(), [](const MapSkyEntry &a, const MapSkyEntry &b) {
        return std::tie(a.game, a.preset.name) < std::tie(b.game, b.preset.name);
    });
    return out;
}
std::vector<SkyPreset> map_sky_presets(const std::vector<std::string> &saved_sources)
{
    std::set<std::string> saved;
    for (const auto &s : saved_sources)
        saved.insert(ascii_lower(s));
    std::vector<SkyPreset> out;
    for (auto &e : map_sky_presets_entries())
        if (e.ok && !saved.contains(ascii_lower(e.preset.source)))
        {
            auto p = std::move(e.preset);
            p.generated = true;
            p.description = e.game + " map " + e.map;
            out.push_back(std::move(p));
        }
    return out;
}
std::filesystem::path map_sky_presets_file()
{
    return rsr::workspace_root() / "cache" / "sky-presets" / "maps.json";
}
bool map_sky_presets_progress(std::size_t &done, std::size_t &total)
{
    auto &s = service();
    done = s.done;
    total = s.total;
    return s.running;
}
bool sky_preset_from_json(std::string_view json, SkyPreset &out)
{
    rapidjson::Document d;
    d.Parse(json.data(), json.size());
    if (d.HasParseError() || !d.IsObject())
        return false;
    auto text = [](const rapidjson::Value &v, const char *key) {
        return v.HasMember(key) && v[key].IsString() ? std::string(v[key].GetString()) : std::string();
    };
    auto pairs = [](const rapidjson::Value &v, const char *key, std::vector<std::pair<std::string, std::string>> &list) {
        if (!v.HasMember(key) || !v[key].IsObject())
            return;
        for (auto m = v[key].MemberBegin(); m != v[key].MemberEnd(); ++m)
            if (m->value.IsString())
                list.emplace_back(m->name.GetString(), m->value.GetString());
    };
    SkyPreset p;
    p.name = text(d, "name");
    p.source = text(d, "source");
    p.description = text(d, "description");
    pairs(d, "sky_camera", p.sky_camera);
    pairs(d, "light_environment", p.light_environment);
    if (d.HasMember("sky_props") && d["sky_props"].IsArray())
        for (const auto &q : d["sky_props"].GetArray())
            if (q.IsObject() && !text(q, "model").empty())
                p.sky_props.push_back({text(q, "model"), text(q, "offset"), text(q, "angles"), text(q, "modelscale")});
    if (p.sky_camera.empty() && p.sky_props.empty())
        return false;
    out = std::move(p);
    return true;
}
namespace
{
// Numbers of a key value ("x y z", "r g b brightness"), C locale; count = how many were read.
std::size_t sky_numbers(const std::string &text, double *values, std::size_t wanted)
{
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    std::size_t count = 0;
    while (count < wanted && in >> values[count])
        ++count;
    return count;
}
std::string pair_value(const std::vector<std::pair<std::string, std::string>> &list, std::string_view key)
{
    for (const auto &[k, v] : list)
        if (ascii_lower(k) == key)
            return v;
    return {};
}
// Linear hue of an "r g b [brightness]" colour key, brightest channel 1 (sRGB channels as authored).
bool sky_hue(const std::string &text, std::array<float, 3> &hue)
{
    double c[3]{};
    if (sky_numbers(text, c, 3) != 3)
        return false;
    double top = 0;
    for (auto &v : c)
    {
        v = std::max(0., v / 255.);
        v = v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4);
        top = std::max(top, v);
    }
    if (!(top > 0) || !std::isfinite(top))
        return false;
    for (unsigned i = 0; i < 3; ++i)
        hue[i] = float(c[i] / top);
    return true;
}
// Content identity of a preset's sky: everything that changes what the sky shows (not its name or source).
std::string sky_identity(const SkyPreset &p)
{
    std::uint64_t h = 1469598103934665603ull;
    auto text = [&](std::string_view s) {
        for (unsigned char c : s)
        {
            h ^= c;
            h *= 1099511628211ull;
        }
        h ^= 0xff; // separator: never a byte of UTF-8 text
        h *= 1099511628211ull;
    };
    for (const auto *list : {&p.sky_camera, &p.light_environment})
    {
        text(std::to_string(list->size()));
        for (const auto &[k, v] : *list)
        {
            text(k);
            text(v);
        }
    }
    text(std::to_string(p.sky_props.size()));
    for (const auto &q : p.sky_props)
    {
        text(q.model);
        text(q.offset);
        text(q.angles);
        text(q.modelscale);
    }
    return "sky-preset " + hex64(h);
}
// Default look direction, up and sun of a preset's sky (map_scene_thumbnail view).
ThumbnailSceneView sky_view(const SkyPreset &p)
{
    // The sky_camera rotation maps world directions into the sky (environment_sky_view); its axes give the default
    // look direction and up, and carry the world-space sun into sky space.
    Entity camera;
    camera.set_property("classname", "sky_camera");
    for (const auto &[k, v] : p.sky_camera)
        camera.set_property(k, v);
    const auto axes = entity_axes(camera);
    auto sky = [&](double x, double y, double z) {
        return std::array<double, 3>{axes[0].x * x + axes[1].x * y + axes[2].x * z,
                                     axes[0].y * x + axes[1].y * y + axes[2].y * z,
                                     axes[0].z * x + axes[1].z * y + axes[2].z * z};
    };
    ThumbnailSceneView view;
    view.forward = sky(1, 0, 0);
    view.up = sky(0, 0, 1);
    // Eye: where the sky_camera maps the players' spawns (world origin -> camera, world offsets / skyscale, else
    // scale; the same factor as the sky fog below).
    if (p.spawns)
    {
        double scale[1]{};
        if (sky_numbers(pair_value(p.sky_camera, "skyscale"), scale, 1) != 1 || !(scale[0] > 0))
            sky_numbers(pair_value(p.sky_camera, "scale"), scale, 1);
        if (scale[0] > 0 && std::isfinite(scale[0]))
            view.eye = sky(p.spawn_origin[0] / scale[0], p.spawn_origin[1] / scale[0], p.spawn_origin[2] / scale[0]);
    }
    // Sun direction: the same rule as derive_import_lighting (angles give the light travel direction; a lone
    // "pitch" uses Hammer's sign).
    {
        double a[3]{}, pitch = 0, yaw = 0;
        bool sun = false;
        if (sky_numbers(pair_value(p.light_environment, "angles"), a, 3) == 3)
        {
            pitch = a[0];
            yaw = a[1];
            sun = true;
        }
        else if (sky_numbers(pair_value(p.light_environment, "pitch"), a, 1) == 1)
        {
            pitch = -a[0];
            sun = true;
        }
        if (sun)
        {
            constexpr double rad = 3.14159265358979323846 / 180.;
            const double cp = std::cos(pitch * rad), sp = std::sin(pitch * rad);
            view.to_sun = sky(-cp * std::cos(yaw * rad), -cp * std::sin(yaw * rad), sp);
            view.sun = true;
            if (!sky_hue(pair_value(p.light_environment, "_light"), view.sun_hue))
                view.sun_hue = {1, 1, 1};
        }
        view.ambient = sky_hue(pair_value(p.light_environment, "_ambient"), view.ambient_hue);
    }
    // Game-shader light: the radiance the map viewport derives from light_environment (derive_import_lighting:
    // light_radiance, sky ambient times .8).
    {
        Entity environment;
        for (const auto &[k, v] : p.light_environment)
            environment.set_property(k, v);
        double brightness = 0;
        auto radiance = [&](const char *key, std::array<float, 3> &out) {
            return light_radiance(environment, key, out, brightness);
        };
        if (view.sun && radiance("_light", view.sun_radiance) && radiance("_ambient", view.ambient_radiance))
        {
            for (auto &c : view.ambient_radiance)
                c *= .8f;
            view.radiance = true;
        }
    }
    // reFog: the sky_camera's own fog as the editor applies it (environment_sky_fog with skyscale, else scale).
    {
        double scale[1]{1};
        if (sky_numbers(pair_value(p.sky_camera, "skyscale"), scale, 1) != 1)
            sky_numbers(pair_value(p.sky_camera, "scale"), scale, 1);
        const auto fog = environment_sky_fog(camera, Entity{}, scale[0]);
        if (fog.valid)
        {
            view.fog = true;
            for (unsigned k = 0; k < 5; ++k)
                for (unsigned c = 0; c < 4; ++c)
                    view.fog_params[k][c] = fog.k[k][c];
        }
    }
    return view;
}
}
namespace
{
// Installed package that holds a sky model the loaded catalog lacks, from the shared asset index (resource-assets.cache
// beside the executable, the index every RUT module uses; read once in the background). Of the packages holding the
// name, one whose file name carries the sky's own map (source "<map>.bsp", e.g. <map>.rpak or
// englishclient_<map>.bsp.pak000_dir.vpk) wins, so each map's sky draws its own copy; else the index's first. Empty
// with why empty while the index loads, with why set when no installed package has it.
fs::path sky_model_package(const std::string &model, const std::string &source, std::string &why)
{
    why.clear();
    std::string failure;
    const auto l = installed_asset_index(&failure);
    if (!l && !failure.empty())
    {
        why = failure;
        return {};
    }
    if (!l)
        return {}; // loading
    const auto found = l->find_name(model);
    if (found.candidates.empty())
    {
        why = "no installed package has it";
        return {};
    }
    auto map = ascii_lower(source);
    if (map.size() > 4 && map.ends_with(".bsp"))
        map.resize(map.size() - 4);
    auto own = [&](const fs::path &package) {
        const auto file = ascii_lower(package.filename().string());
        for (auto at = file.find(map); !map.empty() && at != std::string::npos; at = file.find(map, at + 1))
        {
            const auto end = at + map.size();
            const unsigned char next = end < file.size() ? static_cast<unsigned char>(file[end]) : '.';
            if (!std::isalnum(next) && next != '_')
                return true;
        }
        return false;
    };
    for (const auto &c : found.candidates)
        if (own(c.source.package))
            return c.source.package;
    return found.candidates.front().source.package;
}
}
static ID3D11ShaderResourceView *sky_scene(ID3D11Device *device, const SkyPreset &p, std::uint64_t ui_frame,
                                           const ThumbnailSceneLook *look, std::string *problem,
                                           std::string *quality = nullptr)
{
    if (problem)
        problem->clear();
    if (!device || p.sky_props.empty())
    {
        if (problem)
            *problem = !device ? "No hardware device" : "This sky has no sky models";
        return nullptr;
    }
    // View and light are derived once per distinct sky (UI thread), not per frame.
    static std::unordered_map<std::string, ThumbnailSceneView> views;
    const auto identity = sky_identity(p);
    auto known = views.find(identity);
    if (known == views.end())
        known = views.emplace(identity, sky_view(p)).first;
    auto resolve = [&p]() {
        ThumbnailSceneParts out;
        std::string failed;
        std::lock_guard lock(map_assets_mutex());
        // A catalog still being indexed may yet hold the model: wait for it before looking outside.
        const bool indexing = map_assets_have_packages() && !map_assets_catalog_ready();
        struct Found
        {
            std::shared_ptr<const ModelPreview> model;
            fs::path package; // set when decoded outside the loaded catalog
        };
        std::unordered_map<std::string, Found> models;
        for (const auto &q : p.sky_props)
        {
            auto [it, fresh] = models.try_emplace(q.model);
            if (fresh)
            {
                auto &found = it->second;
                found.model = map_assets_get_model(q.model);
                // Visible tiles only call this: sky priority queues the model and its materials ahead of the open
                // map's prop streaming.
                if (!found.model && map_assets_request_sky_model(q.model))
                {
                    auto status = map_assets_status(q.model, MapAssetKind::Model);
                    if (status.pending || status.blocker.empty())
                        out.waiting = true;
                    else if (failed.empty())
                        failed = q.model + ": " + status.blocker;
                }
                else if (!found.model && indexing)
                    out.waiting = true;
                else if (!found.model)
                {
                    // Not in the loaded catalog (a sky of a map that is not open): decoded for the preview alone from
                    // the installed package that holds it, the sky's own map's package first.
                    std::string why;
                    found.package = sky_model_package(q.model, p.source, why);
                    if (found.package.empty())
                    {
                        if (why.empty())
                            out.waiting = true; // shared asset index still loading
                        else if (failed.empty())
                            failed = q.model + ": " + why;
                    }
                    else if (!(found.model = map_assets_get_model_from(found.package, q.model)))
                    {
                        map_assets_request_model_from(found.package, q.model);
                        auto status = map_assets_status_from(found.package, q.model, MapAssetKind::Model);
                        if (status.blocker.empty())
                            out.waiting = true; // decoding, or queued once the asset cache has room
                        else if (failed.empty())
                            failed = q.model + " (" + found.package.filename().string() + "): " + status.blocker;
                    }
                }
            }
            if (!it->second.model)
            {
                out.complete = false; // drawn without it, never cached; redone on the next catalog revision
                continue;
            }
            ThumbnailScenePart part;
            part.model = it->second.model;
            part.package = it->second.package;
            double v[3]{};
            if (sky_numbers(q.offset, v, 3) == 3)
                part.origin = {v[0], v[1], v[2]};
            Entity prop;
            prop.set_property("classname", "prop_static");
            if (!q.angles.empty())
                prop.set_property("angles", q.angles);
            const auto turn = entity_axes(prop);
            for (unsigned k = 0; k < 3; ++k)
                part.axes[k] = {turn[k].x, turn[k].y, turn[k].z};
            if (sky_numbers(q.modelscale, v, 1) == 1)
                part.scale = v[0];
            out.parts.push_back(std::move(part));
        }
        if (out.waiting)
            out.parts.clear();
        else if (out.parts.empty())
            out.blocker = failed.empty() ? "No sky model can be drawn" : failed;
        return out;
    };
    auto result =
        map_scene_thumbnail(device, identity, resolve, known->second, map_assets_catalog_revision(), ui_frame, look);
    if (quality)
        *quality = std::move(result.quality);
    if (problem)
        *problem = result.image ? std::string{} : std::move(result.blocker);
    return result.image;
}
ID3D11ShaderResourceView *sky_preset_thumbnail(ID3D11Device *device, const SkyPreset &p, std::uint64_t ui_frame,
                                               std::string *problem, std::string *quality)
{
    return sky_scene(device, p, ui_frame, nullptr, problem, quality);
}
ID3D11ShaderResourceView *sky_preset_view(ID3D11Device *device, const SkyPreset &p, double yaw, double pitch,
                                          unsigned pixels, std::uint64_t ui_frame, std::string *problem,
                                          std::string *quality)
{
    const ThumbnailSceneLook look{yaw, pitch, pixels};
    return sky_scene(device, p, ui_frame, &look, problem, quality);
}
ID3D11ShaderResourceView *sky_preset_thumbnail_json(ID3D11Device *device, std::string_view json,
                                                    std::uint64_t ui_frame, std::string *problem)
{
    if (problem)
        problem->clear();
    // Parsed once per distinct record text (UI thread).
    static std::unordered_map<std::string, std::shared_ptr<const SkyPreset>> parsed;
    auto found = parsed.find(std::string(json));
    if (found == parsed.end())
    {
        SkyPreset p;
        found = parsed.emplace(std::string(json), sky_preset_from_json(json, p)
                                                      ? std::make_shared<const SkyPreset>(std::move(p))
                                                      : nullptr)
                    .first;
    }
    if (!found->second)
    {
        if (problem)
            *problem = "The preset record is not a sky preset";
        return nullptr;
    }
    return sky_preset_thumbnail(device, *found->second, ui_frame, problem);
}
namespace
{
// The displayed mip of a preview view, read back and written as PNG (bytes as stored: sRGB-encoded RGBA8).
bool write_view_png(ID3D11Device *device, ID3D11ShaderResourceView *view, const fs::path &path)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    view->GetDesc(&sd);
    Microsoft::WRL::ComPtr<ID3D11Resource> resource;
    view->GetResource(&resource);
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    if (!resource || FAILED(resource.As(&texture)))
        return false;
    D3D11_TEXTURE2D_DESC td{};
    texture->GetDesc(&td);
    const UINT mip = sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D ? sd.Texture2D.MostDetailedMip : 0;
    D3D11_TEXTURE2D_DESC st{};
    st.Width = std::max(1u, td.Width >> mip);
    st.Height = std::max(1u, td.Height >> mip);
    st.MipLevels = st.ArraySize = 1;
    st.Format = td.Format;
    st.SampleDesc.Count = 1;
    st.Usage = D3D11_USAGE_STAGING;
    st.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    if (FAILED(device->CreateTexture2D(&st, nullptr, &staging)))
        return false;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, texture.Get(), D3D11CalcSubresource(mip, 0, td.MipLevels),
                                   nullptr);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
        return false;
    std::vector<std::uint8_t> rgba(std::size_t(st.Width) * st.Height * 4);
    for (UINT y = 0; y < st.Height; ++y)
        std::memcpy(rgba.data() + std::size_t(y) * st.Width * 4, static_cast<const std::uint8_t *>(mapped.pData) +
                                                                      std::size_t(y) * mapped.RowPitch,
                    std::size_t(st.Width) * 4);
    context->Unmap(staging.Get(), 0);
    if (td.Format == DXGI_FORMAT_B8G8R8A8_UNORM || td.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB)
        for (std::size_t i = 0; i < rgba.size(); i += 4)
            std::swap(rgba[i], rgba[i + 2]);
    for (std::size_t i = 3; i < rgba.size(); i += 4)
        rgba[i] = 255;
    const auto png = encode_texture_png(st.Width, st.Height, rgba);
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(png.data()), std::streamsize(png.size()));
    return bool(out);
}
}
int map_sky_presets_preview_self_test(const fs::path &out, unsigned pixels, const std::vector<std::string> &maps)
{
    using clock = std::chrono::steady_clock;
    fs::create_directories(out);
    std::ofstream report(out / "report.txt");
    auto gpu = create_map_hardware_device();
    auto *device = gpu.device.Get();
    map_sky_presets_request();
    std::uint64_t frame = 1;
    // The listed skies once the background pass has read every map the on-disk list lacks or holds from an older
    // extractor (a stale row would test the old extraction).
    std::vector<MapSkyEntry> entries;
    for (const auto start = clock::now(); clock::now() - start < std::chrono::minutes(10);)
    {
        std::size_t done = 0, total = 0;
        const bool busy = map_sky_presets_progress(done, total);
        entries = map_sky_presets_entries();
        if (!busy && !entries.empty())
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    int failed = 0;
    for (const auto &e : entries)
    {
        if (!e.ok || (!maps.empty() && std::find(maps.begin(), maps.end(), e.map) == maps.end()))
            continue;
        report << "== " << e.map << " (" << e.preset.name << ") props " << e.preset.sky_props.size() << std::endl;
        {
            const auto eye = sky_view(e.preset).eye;
            report << "  eye " << eye[0] << ' ' << eye[1] << ' ' << eye[2]
                   << (e.preset.spawns ? " (mapped player spawns)" : " (sky_camera, no player spawns)") << std::endl;
        }
        for (int kind = 0; kind < (pixels ? 6 : 1); ++kind)
        {
            const auto start = clock::now();
            ID3D11ShaderResourceView *view = nullptr;
            std::string problem, quality;
            // Views: forward, then the other 3 headings and looking up (degrees).
            static constexpr double kView[6][2]{{0, 0}, {0, 0}, {90, 0}, {180, 0}, {270, 0}, {0, 60}};
            while (clock::now() - start < std::chrono::minutes(15))
            {
                ++frame;
                map_assets_poll(device);
                tex_stream::frame_tick();
                view = kind ? sky_preset_view(device, e.preset, kView[kind][0], kView[kind][1], pixels, frame, &problem, &quality)
                            : sky_preset_thumbnail(device, e.preset, frame, &problem, &quality);
                if (view || !problem.empty())
                    break;
                if (frame % 2000 == 0) // what the wait is on
                {
                    std::string why;
                    const auto &q = e.preset.sky_props.front();
                    const auto package = sky_model_package(q.model, e.preset.source, why);
                    const auto status = package.empty() ? MapAssetStatus{}
                                                        : map_assets_status_from(package, q.model, MapAssetKind::Model);
                    report << "  waiting " << std::fixed << std::setprecision(1)
                           << std::chrono::duration<double>(clock::now() - start).count() << " s: package '"
                           << package.filename().string() << "' " << why << " model pending " << status.pending
                           << " requested " << status.requested << " " << status.blocker << " assets pending "
                           << map_assets_pending() << "\n    " << quality << "\n";
                    if (auto model = package.empty() ? nullptr : map_assets_get_model_from(package, q.model);
                        model && !model->materials.empty())
                    {
                        const auto &m = model->materials.front();
                        const bool asked = map_assets_request_material_guid_from(package, m.guid);
                        const auto summary = map_assets_loading_summary();
                        report << "    material " << m.name << " guid " << m.guid << " request " << asked
                               << " indexing " << summary.indexing << " materials ready " << summary.materials.ready
                               << " pending " << summary.materials.pending << " failed " << summary.materials.failed;
                        for (const auto &x : summary.errors)
                            report << " | " << x.substr(0, 200);
                        report << "\n";
                    }
                    report.flush();
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(4));
            }
            const double seconds = std::chrono::duration<double>(clock::now() - start).count();
            const auto file = out / (e.map + (kind ? "_view" + std::to_string(kind) + ".png" : std::string(".png")));
            const bool wrote = view && write_view_png(device, view, file);
            report << (kind ? "  view " : "  thumbnail ") << std::fixed << std::setprecision(2) << seconds << " s "
                   << (wrote ? file.filename().string() : "NO IMAGE: " + problem) << "\n    " << quality << "\n";
            if (!wrote)
                ++failed;
        }
        // Every sky material as the preview binds it.
        std::set<std::string> seen;
        for (const auto &q : e.preset.sky_props)
        {
            if (!seen.insert(q.model).second)
                continue;
            std::string why;
            const auto package = sky_model_package(q.model, e.preset.source, why);
            std::lock_guard lock(map_assets_mutex());
            auto model = package.empty() ? nullptr : map_assets_get_model_from(package, q.model);
            report << "  model " << q.model << " <- " << package.filename().string() << (model ? "" : " (not loaded)")
                   << "\n";
            if (!model)
                continue;
            for (std::size_t slot = 0; slot < model->materials.size(); ++slot)
            {
                const auto &m = model->materials[slot];
                const auto *b = m.guid ? map_assets_get_material_guid_from(package, m.guid)
                                       : map_assets_get_material_from(package, m.name);
                report << "    [" << slot << "] " << m.name;
                if (!b)
                {
                    report << " (not loaded)\n";
                    continue;
                }
                report << " family " << b->shader_family << (b->transparent ? " transparent" : "")
                       << (b->additive ? " additive" : "") << (b->alpha_tested ? " alpha_tested" : "")
                       << (b->emissive ? " emissive" : "") << (b->decal ? " decal" : "")
                       << (b->depth_only ? " depth_only" : "") << " cull " << int(b->cull)
                       << (b->native ? " native" : "");
                for (unsigned role = 0; role < 4; ++role)
                {
                    const auto d = b->texture_dimensions(role);
                    if (d[0])
                        report << " t" << role << "=" << d[0] << "x" << d[1];
                }
                if (b->native)
                {
                    report << " resources";
                    for (const auto &r : b->native->resources)
                        report << " " << r.name;
                }
                if (!b->blocker.empty())
                    report << " BLOCKER " << b->blocker;
                for (const auto &w : b->warnings)
                    report << " | " << w;
                report << "\n";
            }
        }
        report.flush();
    }
    return failed;
}
// Headless model tiles: each named model (exact asset name, from its installed package) as the asset browser draws
// it, written to OUT/<file stem>.png with the per-material report; returns the number without an image.
int map_model_tiles_self_test(const fs::path &out, unsigned pixels, const std::vector<std::string> &models)
{
    using clock = std::chrono::steady_clock;
    fs::create_directories(out);
    std::ofstream report(out / "report.txt");
    auto gpu = create_map_hardware_device();
    auto *device = gpu.device.Get();
    std::uint64_t frame = 1;
    int failed = 0;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> immediate;
    device->GetImmediateContext(&immediate);
    auto save_preview = [&](const MaterialPreviewImage &preview, const fs::path &file) {
        if (!preview.error.empty() || !preview.image.width || !preview.image.height)
            return false;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = preview.image.width;
        td.Height = preview.image.height;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{preview.image.rgba.data(), preview.image.width * 4, 0};
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
        return SUCCEEDED(device->CreateTexture2D(&td, &data, &texture)) &&
               SUCCEEDED(device->CreateShaderResourceView(texture.Get(), nullptr, &view)) &&
               write_view_png(device, view.Get(), file);
    };
    // Material names the installed-game library resolves render as the material tiles do (map_material_thumbnail's
    // library request through material_preview); everything else is a model.
    map_library_scan(map_editor_detail::preset_pool::installed_packages(environment_game_folder(), false));
    while (map_library_scanning())
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    for (const auto &name : models)
    {
        fs::path package;
        std::string asset;
        if (!map_library_material(name, package, asset))
            continue;
        MaterialPreviewRequest request;
        request.packages = {package};
        auto extension = package.extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return char(std::tolower(c)); });
        if (extension == ".vpk")
            request.material_name = asset;
        else
            request.guid = string_to_guid(asset);
        request.side = pixels ? pixels : 512;
        const auto preview = material_preview_render_now(request, device, immediate.Get());
        const auto file = out / (fs::path(name).stem().string() + "_material.png");
        const bool wrote = save_preview(preview, file);
        report << "== material " << name << " <- " << package.filename().string() << " "
               << (wrote ? file.filename().string() : "NO IMAGE: " + preview.error) << "\n";
        failed += !wrote;
    }
    for (const auto &name : models)
    {
        const auto start = clock::now();
        fs::path package;
        std::string why, problem;
        std::shared_ptr<const ModelPreview> model;
        ModelThumbnailResult result;
        if (std::string asset; map_library_material(name, package, asset))
            continue; // rendered above as a material
        package.clear();
        while (clock::now() - start < std::chrono::minutes(5))
        {
            ++frame;
            map_assets_poll(device);
            tex_stream::frame_tick();
            if (package.empty())
                package = sky_model_package(name, {}, why);
            if (package.empty() && !why.empty())
                break;
            if (!package.empty() && !model && !(model = map_assets_get_model_from(package, name)))
            {
                map_assets_request_model_from(package, name);
                if (auto status = map_assets_status_from(package, name, MapAssetKind::Model); !status.blocker.empty())
                {
                    problem = status.blocker;
                    break;
                }
            }
            if (model)
            {
                result = map_model_thumbnail(device, model, map_assets_catalog_revision(), frame,
                                             ModelThumbnailPose::reference, {}, {}, 0, pixels);
                if (result.complete && result.image)
                    break;
                if (!result.blocker.empty() && !result.deferred)
                {
                    problem = result.blocker;
                    break;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        const double seconds = std::chrono::duration<double>(clock::now() - start).count();
        const auto file = out / (fs::path(name).stem().string() + ".png");
        const bool wrote = result.image && write_view_png(device, result.image, file);
        report << "== " << name << " <- " << package.filename().string() << " " << std::fixed << std::setprecision(2)
               << seconds << " s " << (wrote ? file.filename().string() : "NO IMAGE: " + problem + why) << "\n    "
               << result.quality << "\n";
        if (!wrote)
            ++failed;
        if (!model)
            continue;
        { // the same model through the material preview's model mode (material_preview.cpp native path)
            MaterialPreviewRequest request;
            request.packages = {package};
            request.model = model;
            request.side = pixels ? pixels : 512;
            const auto preview = material_preview_render_now(request, device, immediate.Get());
            const bool wrote_preview = save_preview(preview, out / (fs::path(name).stem().string() + "_material_preview.png"));
            report << "    material preview: " << (wrote_preview ? "written" : "NO IMAGE: " + preview.error) << "\n";
        }
        std::lock_guard lock(map_assets_mutex());
        for (std::size_t slot = 0; slot < model->materials.size(); ++slot)
        {
            const auto &m = model->materials[slot];
            const auto *b = m.guid ? map_assets_get_material_guid_from(package, m.guid)
                                   : map_assets_get_material_from(package, m.name);
            report << "    [" << slot << "] " << m.name;
            if (b)
                report << " family " << b->shader_family << (b->transparent ? " transparent" : "")
                       << (b->depth_only ? " depth_only" : "") << (b->native ? " native" : " NO-NATIVE");
            report << "\n";
        }
        report.flush();
    }
    return failed;
}
}
