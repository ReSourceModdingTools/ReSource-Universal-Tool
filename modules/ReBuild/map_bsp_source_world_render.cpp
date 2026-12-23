// Original source-linked analysis writer, reusing only our S3 geometry modules.
#include "modules/ReBuild/map_bsp_source_world_render.hpp"
#include "foundation/map_parallel.hpp"
#include "modules/ReBuild/map_tf2_s3_lighting.hpp"
#include "formats/map_project_io.hpp"
#include "foundation/core.hpp"
#include "foundation/map_import_budget.hpp"
#include "modules/ReBuild/map_bsp_hierarchy.hpp"
#include "modules/ReBuild/map_bsp_source_mesh.hpp"
#include "modules/ReBuild/map_water_candidate_validate.hpp"
#include "rapidjson/document.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <exception>
#include <functional>
#include <fstream>
#include <iostream>
#include <map>
#include <numeric>
#include <set>
#include <tuple>
#include <unordered_map>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
namespace rsr::map
{
namespace
{
constexpr std::size_t mib = 1024u * 1024u;
// The engine marks the material sorts of a draw list in a 129-qword stack bitset without a check.
constexpr std::size_t engine_sorts = 129 * 64;
// Sort vertexOffset is ORed with type bits from bit 24 up.
constexpr std::uint64_t engine_vertex_offsets = 0x1000000;
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
void cancel(const SourceWorldRenderOptions &o)
{
    need(!o.cancel || !o.cancel->load(std::memory_order_relaxed), "Source world render analysis cancelled");
}
void limits(const SourceWorldRenderOptions &o)
{
    need(o.memory_budget > 0, "Source render analysis needs a memory budget");
    cancel(o);
}
std::uint16_t u16(std::span<const std::uint8_t> b, std::size_t at)
{
    need(at <= b.size() && 2 <= b.size() - at, "Truncated target render short");
    return std::uint16_t(b[at]) | std::uint16_t(b[at + 1]) << 8;
}
std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t at)
{
    need(at <= b.size() && 4 <= b.size() - at, "Truncated target render integer");
    return std::uint32_t(u16(b, at)) | std::uint32_t(u16(b, at + 2)) << 16;
}
Bytes read_bounded(const std::filesystem::path &path, std::size_t cap)
{
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    need(bool(input), "Cannot open source-render analysis input");
    const auto extent = input.tellg();
    need(extent >= 0 && std::uint64_t(extent) <= cap, "Source-render analysis input exceeds byte admission");
    Bytes bytes(static_cast<std::size_t>(extent));
    input.seekg(0);
    if (!bytes.empty())
        input.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(bytes.size()));
    need(bool(input) && input.peek() == std::char_traits<char>::eof(),
         "Source-render analysis input changed size or was truncated");
    return bytes;
}
std::string field(const rapidjson::Value &v, const char *name)
{
    need(v.IsObject() && v.HasMember(name) && v[name].IsString() && v[name].GetStringLength() <= 32767,
         "Missing/invalid source-render receipt text");
    std::string s(v[name].GetString(), v[name].GetStringLength());
    need(s.find('\0') == s.npos, "NUL in source-render receipt text");
    return s;
}
rapidjson::Document json(const Bytes &bytes)
{
    rapidjson::Document d;
    d.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseFullPrecisionFlag |
            rapidjson::kParseIterativeFlag>(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    need(!d.HasParseError() && d.IsObject(), "Invalid source-render receipt JSON");
    return d;
}
bool sha(std::string_view value)
{
    return value.size() == 64 && std::all_of(value.begin(), value.end(),
                                             [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}
std::string canonical(std::string s)
{
    for (auto &c : s)
    {
        if (c == '\\')
            c = '/';
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    }
    if (s.starts_with("textures/"))
        s.erase(0, 9);
    need(!s.empty() && s.size() <= 4096 && !s.starts_with('/') && s.find(':') == s.npos && s.find("../") == s.npos &&
             s.find_first_of("\r\n\t\"{}()") == s.npos,
         "Unsafe source-render material identity");
    return s;
}
// Independent file identities are hashed concurrently; the caller consumes them in
// input order, so every acceptance check and its first failure stay sequential.
struct StagedDigest
{
    std::string sha256;
    std::size_t bytes{};
    std::exception_ptr failure;
    bool done{};
};
class StagedDigests
{
  public:
    using Hash = std::function<void(std::size_t, StagedDigest &)>;
    StagedDigests(std::size_t count, const std::atomic_bool *stop, Hash hash) : rows_(count), hash_(std::move(hash))
    {
        ParallelOptions p;
        p.cancel = stop;
        map_parallel_for(count, p, [&](std::size_t i) { run(i); });
    }
    const StagedDigest &take(std::size_t i)
    {
        if (!rows_[i].done)
            run(i); // only reached when the pool stopped early (cancel); keeps serial semantics
        if (rows_[i].failure)
            std::rethrow_exception(rows_[i].failure);
        return rows_[i];
    }

  private:
    void run(std::size_t i)
    {
        try
        {
            hash_(i, rows_[i]);
        }
        catch (...)
        {
            rows_[i].failure = std::current_exception();
        }
        rows_[i].done = true;
    }
    std::vector<StagedDigest> rows_;
    Hash hash_;
};
std::map<std::string, std::string> admitted(const SourceWorldRenderAdmission &a, const BspSourceRenderBindings &b)
{
    need(b.ready() && bool(b.source_attributes()) && a.providers_verified &&
             a.source_sha256 == b.source_attributes()->source_sha256 && sha(a.material_receipt_sha256) &&
             sha(a.private_receipt_sha256) && !a.materials.empty(),
         "Source render analysis requires exact source binding and verified complete private-material receipt");
    std::map<std::string, std::string> names;
    for (const auto &row : a.materials)
    {
        const auto source = canonical(row.source_material), target = canonical(row.runtime_material);
        need(names.emplace(source, target).second, "Duplicate source-render material provider");
    }
    for (const auto &mesh : b.source_attributes()->meshes)
        need(names.contains(canonical(mesh.source_material)),
             "Bound source world mesh has no admitted private material");
    return names;
}
std::unordered_map<ObjectId, const TerrainMesh *> object_map(const Document &d)
{
    std::unordered_map<ObjectId, const TerrainMesh *> out;
    out.reserve(d.terrains.size());
    for (const auto &m : d.terrains)
        need(out.emplace(m.id, &m).second, "Duplicate source-render mesh identity");
    return out;
}
std::string material_name(const bsp::Container &image, std::size_t index)
{
    const auto &data = image.lumps[2].bytes;
    const auto &names = image.lumps[15].bytes;
    const auto at = u32(data, index * 16);
    need(at < names.size(), "Target render material string reference out of bounds");
    const auto end = std::find(names.begin() + at, names.end(), 0);
    need(end != names.end() && std::size_t(end - (names.begin() + at)) <= 4096,
         "Target render material name is unterminated");
    return canonical(std::string(names.begin() + at, end));
}
}
// S3 keeps a fixed 8256-entry material-sort set while it builds world draw
// lists, so the per-mesh sorts written by the analysis stages are folded into
// shared sorts here: neighbouring mesh rows of one draw group with the same
// material, lightmap page and vertex stream share one sort while their vertices stay within 16-bit reach of its
// vertex base. Indices are rebased onto the shared base, and sort +6 stores the
// vertex count of its meshes minus 1.
// The index list is then rewritten in mesh start order: the engine draws an even
// number of triangles, so a mesh with an odd count is followed by its last index
// 3 more times. Index rows no mesh owns, such as older padding, are dropped.
// Mesh byte +11 selects reflections independently of the shared sort.
// Sky meshes keep their own sorts (sky transfer requires independent ownership).
RenderBatchReport merge_render_batches(bsp::Container &image)
{
    auto &meshes = image.lumps[0x50].bytes;
    auto &sorts = image.lumps[0x52].bytes;
    auto &indices = image.lumps[0x4f].bytes;
    need(meshes.size() % 28 == 0 && sorts.size() % 12 == 0 && indices.size() % 2 == 0, "Invalid render batch tables");
    const std::size_t count = meshes.size() / 28, old = sorts.size() / 12, index_count = indices.size() / 2;
    RenderBatchReport report{old, old, count};
    if (!count)
        return report;
    const auto &level = image.lumps[0x7b].bytes;
    // First mesh rows after the opaque, decal and translucent groups. The sky meshes behind them stay separate.
    std::array<std::size_t, 3> ends{count, count, count};
    if (level.size() == 36)
        for (std::size_t n = 0; n < ends.size(); ++n)
            ends[n] = std::min<std::size_t>(u32(level, n * 4), count);
    struct Item
    {
        std::uint32_t base;
        std::uint64_t reach;
        std::uint32_t first, size;
    };
    // Sort words, mesh type, mesh flags, and the group or sky mesh.
    using Key = std::tuple<std::array<std::uint16_t, 3>, std::uint8_t, std::uint32_t, std::size_t>;
    struct Run
    {
        Key key;
        std::size_t begin;
        std::uint32_t low;
        std::uint64_t high;
    };
    // Meshes of a brush model share sorts with each other only: every model is drawn on its own.
    std::vector<std::size_t> owner(count);
    const auto &models = image.lumps[0x0e].bytes;
    for (std::size_t row = 1; row < models.size() / 64; ++row)
        for (std::size_t n = 0, at = u32(models, row * 64 + 24); n < u32(models, row * 64 + 28); ++n)
        {
            need(at + n < count, "Render batch model mesh range is invalid");
            owner[at + n] = row;
        }
    std::vector<Item> items;
    items.reserve(count);
    // Mesh rows keep their place because cells, shadows and models refer to them. Only neighbours share a sort, so
    // the sort ids rise along the rows of every group and the engine draws each sort in 1 run.
    std::vector<Run> runs;
    std::vector<bool> used(index_count);
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto p = i * 28;
        const std::size_t first = u32(meshes, p), size = 3u * u16(meshes, p + 4), sort = u16(meshes, p + 22);
        need(sort < old && first <= index_count && size <= index_count - first, "Render batch mesh range is invalid");
        std::uint32_t top = 0;
        for (std::size_t k = first; k < first + size; ++k)
        {
            need(!used[k], "Render batch meshes share an index range");
            used[k] = true;
            top = std::max<std::uint32_t>(top, u16(indices, k * 2));
        }
        std::array<std::uint16_t, 3> state{};
        for (std::size_t n = 0; n < state.size(); ++n)
            state[n] = u16(sorts, sort * 12 + n * 2);
        const std::uint32_t base = u32(sorts, sort * 12 + 8);
        const std::uint64_t reach = std::uint64_t(base) + std::max<std::uint32_t>(top, u16(meshes, p + 6));
        std::size_t group = 0;
        while (group < ends.size() && i >= ends[group])
            ++group;
        const Key key{state, meshes[p + 10], u32(meshes, p + 24),
                      owner[i]            ? ends.size() + count + owner[i]
                      : group < ends.size() ? group
                                            : group + i};
        items.push_back({base, reach, std::uint32_t(first), std::uint32_t(size)});
        if (!runs.empty() && runs.back().key == key)
        {
            auto &run = runs.back();
            const auto low = std::min(run.low, base);
            const auto high = std::max(run.high, reach);
            if (high - low <= 65535)
            {
                run.low = low;
                run.high = high;
                continue;
            }
        }
        runs.push_back({key, i, base, reach});
    }
    const auto put16 = [](Bytes &b, std::size_t at, std::uint32_t v) {
        b[at] = std::uint8_t(v);
        b[at + 1] = std::uint8_t(v >> 8);
    };
    Bytes merged;
    for (std::size_t id = 0; id < runs.size(); ++id)
    {
        const auto &run = runs[id];
        need(id < engine_sorts && run.low < engine_vertex_offsets,
             "Render batches exceed the engine sort or vertex offset limit");
        std::uint32_t vertices = 0;
        for (std::size_t i = run.begin, end = id + 1 < runs.size() ? runs[id + 1].begin : count; i < end; ++i)
        {
            const auto &item = items[i];
            const std::size_t p = i * 28;
            const auto shift = item.base - run.low;
            if (shift)
            {
                for (std::size_t k = item.first; k < std::size_t(item.first) + item.size; ++k)
                    put16(indices, k * 2, u16(indices, k * 2) + shift);
                put16(meshes, p + 6, u16(meshes, p + 6) + shift);
            }
            put16(meshes, p + 22, std::uint32_t(id));
            vertices += u16(meshes, p + 8) + 1u;
        }
        // The 4th word is the vertex count of all meshes in the sort minus 1, modulo 65536.
        const auto &state = std::get<0>(run.key);
        for (const std::uint32_t word : {std::uint32_t(state[0]), std::uint32_t(state[1]), std::uint32_t(state[2]),
                                         vertices - 1, run.low, run.low >> 16})
        {
            merged.push_back(std::uint8_t(word));
            merged.push_back(std::uint8_t(word >> 8));
        }
    }
    std::vector<std::size_t> order(count);
    std::iota(order.begin(), order.end(), std::size_t{});
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t a, std::size_t b) { return u32(meshes, a * 28) < u32(meshes, b * 28); });
    Bytes packed;
    packed.reserve(indices.size() + count * 6);
    for (const auto i : order)
    {
        const std::size_t p = i * 28, first = u32(meshes, p), triangles = u16(meshes, p + 4),
                          end = (first + triangles * 3) * 2, at = packed.size() / 2;
        need(at <= 0xffffffffu, "Render batch index start exceeds its 32-bit mesh field");
        put16(meshes, p, std::uint32_t(at & 0xffff));
        put16(meshes, p + 2, std::uint32_t(at >> 16));
        packed.insert(packed.end(), indices.begin() + std::ptrdiff_t(first * 2), indices.begin() + std::ptrdiff_t(end));
        for (auto n = triangles * 3; n < bsp::mesh_index_rows(triangles); ++n)
        {
            packed.push_back(indices[end - 2]);
            packed.push_back(indices[end - 1]);
        }
    }
    indices = std::move(packed);
    sorts = std::move(merged);
    report.sorts_after = sorts.size() / 12;
    return report;
}

void detail::remap_shadow_materials(View sorts, View textures, View offsets, View names,
                                    const SourceWorldRenderAdmission &admission, const bsp::Container &image,
                                    Bytes &meshes)
{
    std::map<std::string, std::string> bindings;
    for (const auto &row : admission.materials)
        need(bindings.emplace(canonical(row.source_material), canonical(row.runtime_material)).second,
             "Duplicate source shadow material binding");

    // Render batches can share a material. Shadows only need its first sort.
    const auto &target = image.lumps[0x52].bytes;
    need(target.size() % 12 == 0 && target.size() / 12 <= engine_sorts, "Invalid S3 shadow material sort table");
    std::map<std::string, std::uint16_t> by_name;
    for (std::size_t p = 0; p < target.size(); p += 12)
        by_name.try_emplace(material_name(image, u16(target, p)), std::uint16_t(p / 12));

    const View source_meshes{meshes};
    for (std::size_t p = 0; p < meshes.size(); p += 12)
    {
        if (source_meshes.u16(p + 8))
            continue;
        const auto sort = source_meshes.u16(p + 10);
        try
        {
            const auto texture = sorts.u16(sort * 12);
            const auto index = textures.u32(texture * 36 + 12);
            const auto name = canonical(names.cstring(offsets.u32(std::size_t(index) * 4), 4097));
            const auto binding = bindings.find(name);
            if (binding == bindings.end())
                throw Error("No runtime binding for " + name);
            const auto match = by_name.find(binding->second);
            if (match == by_name.end())
                throw Error("No S3 sort for " + binding->second);
            meshes[p + 10] = std::uint8_t(match->second);
            meshes[p + 11] = std::uint8_t(match->second >> 8);
        }
        catch (const std::exception &e)
        {
            throw Error("Cannot map TF|2 alpha shadow mesh " + std::to_string(p / 12) + " material sort " +
                        std::to_string(sort) + ": " + e.what());
        }
    }
}

bool load_source_world_render_admission(const std::filesystem::path &path, std::string_view source_sha,
                                        SourceWorldRenderAdmission &output, std::string &error,
                                        SourceWorldRenderOptions o)
{
    error.clear();
    try
    {
        limits(o);
        const auto bytes = read_bounded(path, map_memory_budget(0));
        auto d = json(bytes);
        need(field(d, "schema") == "resource-map-material-bindings-v1" && field(d, "source_sha256") == source_sha &&
                 d.HasMember("complete") && d["complete"].IsBool() && d["complete"].GetBool() &&
                 d.HasMember("blocked") && d["blocked"].IsUint() && d["blocked"].GetUint() == 0,
             "Source render analysis requires complete exact-source converted material bindings");
        need(d.HasMember("private_package") && d["private_package"].IsObject() && d.HasMember("materials") &&
                 d["materials"].IsArray() && d["materials"].Size(),
             "Private material binding receipt shape/count invalid");
        SourceWorldRenderAdmission result;
        result.source_sha256 = std::string(source_sha);
        result.material_receipt_sha256 = sha256_hex(bytes);
        std::vector<const rapidjson::Value *> packages;
        if (d.HasMember("private_packages"))
        {
            need(d["private_packages"].IsArray() && d["private_packages"].Size(),
                 "Private isolation receipt collection exceeds bounded admission");
            for (const auto &package : d["private_packages"].GetArray())
                packages.push_back(&package);
        }
        else
            packages.push_back(&d["private_package"]);
        std::size_t primary_count = 0;
        std::map<std::pair<std::string, std::string>, std::string> aliases;
        std::set<std::string> private_guids, payload_names;
        std::size_t identity_count = 0;
        for (std::size_t pi = 0; pi < packages.size(); ++pi)
        {
            const auto &package = *packages[pi];
            const auto isolation_path = path_utf8(field(package, "path"));
            const auto isolation_bytes = read_bounded(isolation_path, map_memory_budget(0));
            const auto digest = sha256_hex(isolation_bytes);
            if (field(package, "path") == field(d["private_package"], "path") &&
                field(package, "sha256") == field(d["private_package"], "sha256"))
            {
                ++primary_count;
                result.private_receipt_sha256 = digest;
            }
            need(digest == field(package, "sha256"), "Private isolation receipt hash differs from material bindings");
            auto isolation = json(isolation_bytes);
            need(field(isolation, "schema") == "resource-map-asset-isolation-v1" && isolation.HasMember("files") &&
                     isolation["files"].IsArray() && isolation["files"].Size() && isolation["files"].Size() <= 3 &&
                     isolation.HasMember("identities") && isolation["identities"].IsArray(),
                 "Invalid bounded private isolation receipt");
            if (d.HasMember("private_packages") || package.HasMember("map"))
                need(field(package, "map") == field(isolation, "map"),
                     "Private receipt map differs from explicit declaration");
            const auto &files = static_cast<const rapidjson::Value &>(isolation["files"]);
            auto contained = [](const std::string &name) {
                return std::filesystem::path(name).filename() == std::filesystem::path(name) &&
                       name.find_first_of("\\/: ") == name.npos;
            };
            StagedDigests payloads(files.Size(), o.cancel, [&](std::size_t i, StagedDigest &out) {
                const auto name = field(files[rapidjson::SizeType(i)], "path");
                if (!contained(name))
                    return; // never opened; the ordered check below rejects it
                const auto storage = file_view(isolation_path.parent_path() / path_utf8(name));
                const auto actual = storage->span();
                out.bytes = actual.size();
                out.sha256 = sha256_hex(actual);
            });
            for (rapidjson::SizeType i = 0; i < files.Size(); ++i)
            {
                const auto &file = files[i];
                cancel(o);
                const auto name = field(file, "path");
                need(contained(name) && payload_names.insert(lower(name)).second,
                     "Private package payload requires a unique contained basename");
                const auto &actual = payloads.take(i);
                need(file.HasMember("bytes") && file["bytes"].IsUint64() && actual.bytes == file["bytes"].GetUint64() &&
                         actual.sha256 == field(file, "sha256"),
                     "Private package payload differs from verified isolation receipt");
            }
            for (const auto &identity : isolation["identities"].GetArray())
            {
                ++identity_count;
                const auto guid = lower(field(identity, "private_guid"));
                need(private_guids.insert(guid).second, "Private GUID collision across isolation closures");
                if (field(identity, "type") == "matl")
                    need(aliases
                             .emplace(std::pair{canonical(field(identity, "source_name")),
                                                canonical(field(identity, "private_name"))},
                                      guid)
                             .second,
                         "Ambiguous isolated material identity");
            }
        }
        need(primary_count == 1, "Primary private receipt must appear exactly once in the admitted collection");
        const auto &material_rows = static_cast<const rapidjson::Value &>(d["materials"]);
        StagedDigests declarations(material_rows.Size(), o.cancel, [&](std::size_t i, StagedDigest &out) {
            out.sha256 = sha256_hex(
                read_bounded(path_utf8(field(material_rows[rapidjson::SizeType(i)], "material_json")),
                             map_memory_budget(0)));
        });
        for (rapidjson::SizeType i = 0; i < material_rows.Size(); ++i)
        {
            const auto &row = material_rows[i];
            cancel(o);
            need(field(row, "status") == "converted", "Source render material remains blocked");
            const auto target = canonical(field(row, "target_asset")),
                       private_asset = canonical(field(row, "private_asset"));
            const auto found = aliases.find({target, private_asset});
            need(found != aliases.end() && found->second == lower(field(row, "private_guid")) &&
                     private_asset.starts_with("material/") && private_asset.ends_with(".rpak"),
                 "Converted material binding is absent from the exact private package");
            const auto runtime = canonical(field(row, "runtime_material"));
            need(runtime == private_asset.substr(9, private_asset.size() - 14),
                 "Runtime material path differs from private asset identity");
            need(declarations.take(i).sha256 == field(row, "material_sha256"),
                 "Converted material declaration hash differs from source binding receipt");
            result.materials.push_back({field(row, "source_material"), runtime});
        }
        need(d.HasMember("manifests") && d["manifests"].IsArray(), "Source render manifests receipt is invalid");
        const auto &manifests = static_cast<const rapidjson::Value &>(d["manifests"]);
        StagedDigests manifest_digests(manifests.Size(), o.cancel, [&](std::size_t i, StagedDigest &out) {
            out.sha256 = sha256_hex(
                read_bounded(path_utf8(field(manifests[rapidjson::SizeType(i)], "path")), map_memory_budget(0)));
        });
        for (rapidjson::SizeType i = 0; i < manifests.Size(); ++i)
        {
            cancel(o);
            need(manifest_digests.take(i).sha256 == field(manifests[i], "sha256"),
                 "Converted material manifest changed after binding");
        }
        result.providers_verified = true;
        output = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool assemble_source_world_render_analysis(const Document &document, const BspSourceRenderBindings &bindings,
                                           const SourceWorldRenderAdmission &admission, bsp::Container &output,
                                           bsp::GeometryInfo &geometry, SourceWorldRenderInfo &info, std::string &error,
                                           SourceWorldRenderOptions o)
{
    error.clear();
    try
    {
        limits(o);
        const auto names = admitted(admission, bindings);
        if (!validate_bsp_source_render_bindings_document(document, bindings, error))
            return false;
        const auto count = bindings.triangles_view().size();
        need(count && count <= MapImportBudgets{}.triangles,
             "Analysis target world has no source-linked triangles or exceeds the import budget");
        need(count <= (o.memory_budget - 32 * mib) / (sizeof(CompileTriangle) + 3 * 44 * 3),
             "Source world render scene/output staging exceeds selected memory budget");
        const auto objects = object_map(document);
        bsp::Container staged;
        bsp::GeometryInfo built;
        {
            CompileResult scene;
            scene.success = true;
            scene.world_triangles.reserve(count);
            std::map<std::string, std::uint32_t> materials;
            for (const auto &bound_mesh : bindings.meshes_view())
            {
                cancel(o);
                const auto &attributes = bindings.source_attributes()->meshes[bound_mesh.attribute_mesh];
                const auto *mesh = objects.at(bound_mesh.object);
                const auto runtime = names.at(canonical(attributes.source_material));
                const auto width = u32(attributes.texture_record, 16), height = u32(attributes.texture_record, 20);
                need(width && height,
                     "Source texture dimensions cannot be retained in native target material metadata");
                auto found = materials.find(runtime);
                std::uint32_t material{};
                if (found == materials.end())
                {
                    material = std::uint32_t(scene.materials.size());
                    materials.emplace(runtime, material);
                    scene.materials.push_back({runtime, width, height});
                }
                else
                {
                    material = found->second;
                    need(scene.materials[material].width == width && scene.materials[material].height == height,
                         "One private material has conflicting source texture dimensions");
                }
                for (std::size_t t = 0; t < mesh->triangles.size(); ++t)
                {
                    if ((t & 1023) == 0)
                        cancel(o);
                    CompileTriangle triangle;
                    triangle.object = mesh->id;
                    triangle.terrain = true;
                    triangle.material = material;
                    triangle.gameplay_contents = mesh->triangles[t].gameplay_contents;
                    for (unsigned j = 0; j < 3; ++j)
                    {
                        const auto &v = mesh->vertices[mesh->triangles[t].indices[j]];
                        triangle.vertices[j] = {{v.position.x, v.position.y, v.position.z},
                                                {v.normal.x, v.normal.y, v.normal.z},
                                                v.uv,
                                                v.color};
                    }
                    scene.world_triangles.push_back(triangle);
                }
            }
            need(scene.world_triangles.size() == count,
                 "Source target render assembly lost triangle association coverage");
            bsp::GeometryOptions options;
            options.emit_collision = false;
            options.preserve_object_boundaries = true;
            if (!bsp::emit_geometry(scene, staged, built, error, options))
                return false;
        }
        // One source object can span multiple target draws at the 16-bit vertex limit.
        // Preserve the original selector (including 0xff) on each draw, never on its sort.
        const auto attributes = bindings.source_attributes();
        auto &rows = staged.lumps[80].bytes;
        need(rows.size() == built.meshes.size() * 28, "Emitted world mesh extent differs from triangle spans");
        for (std::size_t m = 0; m < built.meshes.size(); ++m)
        {
            const auto first = built.meshes[m].first_triangle;
            need(first < count, "Emitted world mesh has no source triangle");
            const auto owner = bindings.triangles_view()[first].mesh_binding;
            need(owner < bindings.meshes_view().size(), "Emitted world mesh has no source owner");
            const auto &source = attributes->meshes.at(bindings.meshes_view()[owner].attribute_mesh);
            rows[m * 28 + 11] = bsp::source_mesh_cubemap(source.mesh_record[11]);
            const auto flags = (source.mesh_flags & ~0x600u) | 0x400u;
            for (unsigned j = 0; j < 4; ++j)
                rows[m * 28 + 24 + j] = std::uint8_t(flags >> (8 * j));
        }
        cancel(o);
        if (o.categories)
        {
            SourceWorldRenderCategories mapped;
            if (!map_source_world_render_categories(bindings, built, *o.categories, mapped, error))
                return false;
            bsp::HierarchicalVisibilityOptions spatial;
            spatial.render_boundaries = mapped.target_boundaries;
            if (!bsp::emit_hierarchical_single_cell_world(built, {}, staged, error, spatial) ||
                !validate_source_world_render_categories(mapped, staged, error))
                return false;
        }
        else if (!bsp::emit_single_cell_world(built, staged, error))
            return false;
        SourceWorldRenderInfo verified;
        if (!validate_source_world_render_analysis(document, bindings, admission, staged, verified, error, o))
            return false;
        built.profile = "s3-source-linked-unlit20-analysis-only";
        built.engine_ready = false;
        built.warnings.push_back(
            "Analysis-only source-linked render geometry: source lighting/tangents retained in .rattrs, not "
            "translated; source render classes, collision, entities and playable-map assembly require separate "
            "validated integration");
        output = std::move(staged);
        geometry = std::move(built);
        info = std::move(verified);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_source_world_render_analysis(const Document &document, const BspSourceRenderBindings &bindings,
                                           const SourceWorldRenderAdmission &admission, const bsp::Container &image,
                                           SourceWorldRenderInfo &output, std::string &error,
                                           SourceWorldRenderOptions o)
{
    error.clear();
    try
    {
        limits(o);
        const auto names = admitted(admission, bindings);
        if (!validate_bsp_source_render_bindings_document(document, bindings, error))
            return false;
        need(image.version == 47 && image.max_lump == 127,
             "Unsupported target analysis container profile");
        const auto count = bindings.triangles_view().size();
        const auto &vertices = image.lumps[0x47].bytes;
        const auto &positions = image.lumps[3].bytes;
        const auto &normals = image.lumps[30].bytes;
        const auto &indices = image.lumps[79].bytes;
        const auto &meshes = image.lumps[80].bytes;
        const auto &sorts = image.lumps[82].bytes;
        need(count && count <= MapImportBudgets{}.triangles && vertices.size() == count * 3 * 20 &&
                 positions.size() == count * 3 * 12 && normals.size() == count * 3 * 12 &&
                 indices.size() >= count * 3 * 2 && meshes.size() % 28 == 0 && sorts.size() == meshes.size() / 28 * 12,
             "Target analysis render stream extents differ from source triangle coverage");
        need(image.lumps[18].bytes.empty() && image.lumps[19].bytes.empty() && image.lumps[72].bytes.empty() &&
                 image.lumps[73].bytes.empty() && image.lumps[74].bytes.empty(),
             "Analysis world route unexpectedly emitted collision or mixed native vertex streams");
        const auto objects = object_map(document);
        SourceWorldRenderInfo info;
        info.triangles = count;
        info.vertices = count * 3;
        info.meshes = meshes.size() / 28;
        info.materials = image.lumps[2].bytes.size() / 16;
        info.binding_lineage = bindings.lineage();
        info.material_receipt_sha256 = admission.material_receipt_sha256;
        std::size_t cursor = 0, index_cursor = 0;
        for (std::size_t mesh = 0; mesh < info.meshes; ++mesh)
        {
            cancel(o);
            const auto mp = mesh * 28, sp = std::size_t(u16(meshes, mp + 22)) * 12;
            const auto triangles = u16(meshes, mp + 4);
            need(triangles && triangles <= count - cursor && u32(meshes, mp) == index_cursor &&
                     u16(meshes, mp + 6) == 0 && u16(meshes, mp + 8) == triangles * 3 - 1 &&
                     (u32(meshes, mp + 24) & 0x600u) == 0x400u && sp + 12 <= sorts.size() &&
                     u32(sorts, sp + 8) == cursor * 3,
                 "Native target render mesh/sort/draw span is not canonical unlit20");
            const auto material = material_name(image, u16(sorts, sp));
            for (std::size_t t = 0; t < triangles; ++t, ++cursor)
            {
                if ((cursor & 1023) == 0)
                    cancel(o);
                const auto &association = bindings.triangles_view()[cursor];
                need(association.mesh_binding < bindings.meshes_view().size(),
                     "Source triangle association mesh outside binding");
                const auto &source_mesh = bindings.meshes_view()[association.mesh_binding];
                const auto &attributes = bindings.source_attributes()->meshes[source_mesh.attribute_mesh];
                need(meshes[mp + 11] == bsp::source_mesh_cubemap(attributes.mesh_record[11]),
                     "Target world cubemap selector differs from a contributing source mesh");
                const auto *source = objects.at(source_mesh.object);
                need(association.local_triangle < source->triangles.size() &&
                         material == names.at(canonical(attributes.source_material)),
                     "Target private material span differs from exact source mesh binding");
                const auto &triangle = source->triangles[association.local_triangle];
                for (unsigned j = 0; j < 3; ++j)
                {
                    const auto v = cursor * 3 + j, at = v * 20;
                    need(u32(vertices, at) == v && u32(vertices, at + 4) == v &&
                             u16(indices, (index_cursor + t * 3 + j) * 2) == t * 3 + std::array<unsigned, 3>{0, 2, 1}[j],
                         "Target index/vertex association lost source winding or vertex spans");
                    const auto &expected = source->vertices[triangle.indices[j]];
                    const std::array<double, 3> p = {expected.position.x, expected.position.y, expected.position.z},
                                                n = {expected.normal.x, expected.normal.y, expected.normal.z};
                    for (unsigned axis = 0; axis < 3; ++axis)
                        need(u32(positions, v * 12 + axis * 4) == std::bit_cast<std::uint32_t>(float(p[axis])) &&
                                 u32(normals, v * 12 + axis * 4) == std::bit_cast<std::uint32_t>(float(n[axis])),
                             "Target render position/normal differs from source native float value");
                    for (unsigned axis = 0; axis < 2; ++axis)
                        need(u32(vertices, at + 8 + axis * 4) == std::bit_cast<std::uint32_t>(float(expected.uv[axis])),
                             "Target render primary UV differs from source native float value");
                    for (unsigned channel = 0; channel < 4; ++channel)
                        need(vertices[at + 16 + channel] == expected.color[channel],
                             "Target render RGBA differs from source bytes");
                    ++info.compared_vertices;
                }
            }
            const auto next = mesh + 1 < info.meshes ? std::size_t(u32(meshes, mp + 28)) : indices.size() / 2;
            need(bsp::mesh_owns_index_rows(indices, index_cursor, triangles, next),
                 "Target index rows after a mesh are neither the next mesh nor its odd-triangle padding");
            index_cursor = next;
        }
        need(cursor == count && index_cursor * 2 == indices.size() && info.compared_vertices == count * 3,
             "Independent target readback omitted source triangles");
        if (o.categories)
        {
            bsp::GeometryInfo geometry;
            geometry.meshes.reserve(info.meshes);
            std::size_t first = 0;
            for (std::size_t m = 0; m < info.meshes; ++m)
            {
                const auto tris = u16(meshes, m * 28 + 4);
                bsp::MeshInfo span;
                span.first_triangle = first;
                span.triangle_count = tris;
                geometry.meshes.push_back(span);
                first += tris;
            }
            SourceWorldRenderCategories mapped;
            if (!map_source_world_render_categories(bindings, geometry, *o.categories, mapped, error) ||
                !validate_source_world_render_categories(mapped, image, error))
                return false;
        }
        info.structural_ready = true;
        output = std::move(info);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
int run_map_source_world_render_analysis_cli(const std::vector<std::string> &args)
{
    need((args.size() == 5 || args.size() == 6) && args[0] == "map-source-world-render-analysis",
         "Usage: map-source-world-render-analysis INPUT.rmap INPUT.rattrs MATERIAL_BINDINGS.json NEW_OUTPUT.bsp "
         "[PINNED_SOURCE.bsp]");
    const auto project_storage = file_view(path_utf8(args[1]));
    const auto project = project_storage->span();
    const auto sidecar_storage = file_view(path_utf8(args[2]));
    const auto sidecar = sidecar_storage->span();
    Document document;
    std::string error;
    need(!project.empty(), "Source render project is empty");
    if (!parse_project(std::string_view(reinterpret_cast<const char *>(project.data()), project.size()), document,
                       error))
        throw Error(error);
    auto attrs = std::make_shared<BspImportRenderAttributes>();
    if (!parse_bsp_import_render_attributes(sidecar, *attrs, error))
        throw Error(error);
    BspSourceRenderBindings bindings;
    if (!build_bsp_source_render_bindings(document, attrs, bindings, error))
        throw Error(error);
    SourceWorldRenderAdmission admission;
    if (!load_source_world_render_admission(path_utf8(args[3]), attrs->source_sha256, admission, error))
        throw Error(error);
    SourceWorldRenderOptions options;
    if (args.size() == 6)
    {
        auto categories = std::make_shared<SourceWorldRenderCategories>();
        const auto storage = file_view(path_utf8(args[5]));
        const auto source = storage->span();
        if (!read_source_world_render_categories(source, bindings, *categories, error))
            throw Error(error);
        options.categories = std::move(categories);
    }
    bsp::Container image;
    bsp::GeometryInfo geometry;
    SourceWorldRenderInfo info;
    if (!assemble_source_world_render_analysis(document, bindings, admission, image, geometry, info, error, options))
        throw Error(error);
    Bytes bytes;
    if (!bsp::encode_container(image, bytes, error))
        throw Error(error);
    {
        bsp::Container disk;
        SourceWorldRenderInfo verified;
        if (!bsp::parse_container(bytes, disk, error) ||
            !validate_source_world_render_analysis(document, bindings, admission, disk, verified, error, options))
            throw Error(error);
    }
    const auto path = path_utf8(args[4]);
    const auto handle =
        CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    need(handle != INVALID_HANDLE_VALUE, "Cannot exclusively create fresh analysis BSP");
    struct Close
    {
        HANDLE h;
        ~Close() { CloseHandle(h); }
    } close{handle};
    for (std::size_t at = 0; at < bytes.size();)
    {
        const auto count = DWORD(std::min<std::size_t>(1024 * 1024, bytes.size() - at));
        DWORD written{};
        need(WriteFile(handle, bytes.data() + at, count, &written, nullptr) && written == count,
             "Analysis BSP write failed; incomplete fresh file retained");
        at += count;
    }
    need(FlushFileBuffers(handle), "Cannot flush analysis BSP");
    std::cout
        << "{\"schema\":\"resource-source-world-render-analysis-v1\",\"analysis_only\":true,\"source_sha256\":"
        << json_string(attrs->source_sha256) << ",\"binding_lineage\":" << json_string(bindings.lineage())
        << ",\"material_receipt_sha256\":" << json_string(admission.material_receipt_sha256)
        << ",\"output\":" << json_string(path_text(path)) << ",\"sha256\":" << json_string(sha256_hex(bytes))
        << ",\"bytes\":" << bytes.size() << ",\"triangles\":" << info.triangles
        << ",\"compared_vertices\":" << info.compared_vertices << ",\"meshes\":" << info.meshes
        << ",\"materials\":" << info.materials
        << ",\"collision_emitted\":false,\"source_lighting_preserved\":false,\"source_attributes_retained_in_sidecar\":true,\"engine_ready\":false}\n";
    return 0;
}
}
