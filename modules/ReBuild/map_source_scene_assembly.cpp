// Original receipt-verified scene composition; no external converters or game launch.
#include "foundation/core.hpp"
#include "modules/ReBuild/map_tf2_s3_lighting.hpp"
#include "modules/ReBuild/map_source_scene_assembly.hpp"
#include "modules/ReBuild/map_bsp_hierarchy.hpp"
#include "foundation/map_parallel.hpp"
#include "modules/ReBuild/map_bsp_source_mesh.hpp"
#include "modules/ReBuild/map_bsp_source_world_render.hpp"
#include "modules/ReBuild/map_bsp_import.hpp"
#include "modules/ReBuild/map_bsp_source_sky_transfer.hpp"
#include "modules/ReBuild/map_source_prop_lighting.hpp"
#include "formats/model_metadata.hpp"
#include "formats/studio_model.hpp"
#include "rapidjson/document.h"
#include <string_view>
#include <algorithm>
#include <bit>
#include <cmath>
#include <exception>
#include <fstream>
#include <iostream>
#include <map>
#include <limits>
#include <set>
#include <sstream>
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
namespace rsr::map
{
namespace
{
// Input files and staged text are bounded by free physical memory, not fixed caps.
std::size_t ram_budget()
{
    return std::size_t(rsr::available_physical_memory());
}
using Path = std::filesystem::path;
void need(bool pass, const std::string &why)
{
    if (!pass)
        throw Error(std::string(why));
}
void need(bool pass, const char *why)
{
    if (!pass)
        throw Error(why);
}
std::uint32_t u32(const Bytes &b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 4, "Truncated source scene row");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
std::uint16_t u16(const Bytes &b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 2, "Truncated source scene halfword");
    return b[p] | std::uint16_t(b[p + 1]) << 8;
}
Vec3 point(const Bytes &b, std::size_t p)
{
    return {std::bit_cast<float>(u32(b, p)), std::bit_cast<float>(u32(b, p + 4)), std::bit_cast<float>(u32(b, p + 8))};
}
void extend(CompileBounds &b, Vec3 p)
{
    need(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
             std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}) <= std::numeric_limits<float>::max(),
         "Nonfinite/excessive source scene coordinate");
    b.minimum = {std::min(b.minimum.x, p.x), std::min(b.minimum.y, p.y), std::min(b.minimum.z, p.z)};
    b.maximum = {std::max(b.maximum.x, p.x), std::max(b.maximum.y, p.y), std::max(b.maximum.z, p.z)};
}
bool same(Vec3 a, Vec3 b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
Bytes read(const Path &path, std::size_t cap)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    need(h != INVALID_HANDLE_VALUE, "Cannot open scene input: " + path_text(path));
    struct Close
    {
        HANDLE h;
        ~Close() { CloseHandle(h); }
    } close{h};
    BY_HANDLE_FILE_INFORMATION info{};
    need(GetFileInformationByHandle(h, &info) &&
             !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)),
         "Scene input is not a regular non-reparse file");
    auto size = (std::uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    need(size <= cap, "Scene input exceeds byte budget");
    Bytes data(std::size_t(size), 0);
    for (std::size_t at = 0; at < data.size();)
    {
        DWORD count = DWORD(std::min<std::size_t>(1024 * 1024, data.size() - at)), got{};
        need(ReadFile(h, data.data() + at, count, &got, nullptr) && got == count, "Scene input changed/truncated");
        at += got;
    }
    std::uint8_t extra;
    DWORD got{};
    need(ReadFile(h, &extra, 1, &got, nullptr) && got == 0, "Scene input grew during read");
    return data;
}
void write(const Path &path, std::span<const std::uint8_t> bytes)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    need(h != INVALID_HANDLE_VALUE, "Cannot exclusively create source scene output");
    struct Close
    {
        HANDLE h;
        ~Close() { CloseHandle(h); }
    } close{h};
    for (std::size_t at = 0; at < bytes.size();)
    {
        DWORD count = DWORD(std::min<std::size_t>(1024 * 1024, bytes.size() - at)), done{};
        need(WriteFile(h, bytes.data() + at, count, &done, nullptr) && done == count, "Scene output write failed");
        at += done;
    }
    need(FlushFileBuffers(h), "Cannot flush scene output");
}
void write(const Path &path, const std::string &value)
{
    write(path, std::span(reinterpret_cast<const std::uint8_t *>(value.data()), value.size()));
}
rapidjson::Document json(const Bytes &data)
{
    rapidjson::Document d;
    d.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseFullPrecisionFlag |
            rapidjson::kParseIterativeFlag>(reinterpret_cast<const char *>(data.data()), data.size());
    need(!d.HasParseError() && d.IsObject(), "Malformed scene JSON receipt");
    return d;
}
std::string text(const rapidjson::Value &v, const char *key)
{
    need(v.IsObject() && v.HasMember(key) && v[key].IsString() && v[key].GetStringLength() <= 32768,
         "Missing/excessive scene receipt text");
    std::string s(v[key].GetString(), v[key].GetStringLength());
    need(s.find('\0') == s.npos, "NUL in scene receipt text");
    return s;
}
bool digest(const std::string &s)
{
    return s.size() == 64 &&
           std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}
std::uint32_t number(const rapidjson::Value &v, const char *key)
{
    need(v.IsObject() && v.HasMember(key) && v[key].IsUint(), "Missing native scene ordinal");
    return v[key].GetUint();
}
Vec3 vector(const rapidjson::Value &v, const char *key)
{
    need(v.IsObject() && v.HasMember(key) && v[key].IsArray() && v[key].Size() == 3, "Invalid receipt vector");
    const auto &a = v[key];
    for (const auto &n : a.GetArray())
        need(n.IsNumber() && std::isfinite(n.GetDouble()), "Nonfinite scene receipt vector");
    return {a[0].GetDouble(), a[1].GetDouble(), a[2].GetDouble()};
}
// Admission of source-linked client particle rows is distinct from final mod
// residency. The packager re-inspects the native EFCT closure before publishing.
bool source_particle_rows(const rapidjson::Value &bootstrap, const Document &document, std::string_view source_sha)
{
    std::size_t count = 0;
    for (const auto &e : document.entities)
        if (e.property("classname") == "info_particle_system")
            ++count;
    if (!count)
        return false;
    auto receipt = [&](const char *field, std::size_t cap) {
        need(bootstrap.HasMember(field) && bootstrap[field].IsObject(),
             "Source particle bootstrap lacks pinned lineage");
        const auto &r = bootstrap[field];
        auto bytes = read(path_utf8(text(r, "path")), cap);
        need(sha256_hex(bytes) == text(r, "sha256"), "Source particle lineage receipt changed");
        return json(bytes);
    };
    auto bundle = receipt("particle_source_bundle", ram_budget()),
         ready = receipt("particle_provider_readiness", ram_budget()),
         base = receipt("particle_base_bootstrap", ram_budget());
    need(text(bundle, "schema") == "resource-source-particle-assets-v1" &&
             text(bundle, "source_sha256") == source_sha && text(base, "source_sha256") == source_sha &&
             text(ready, "schema") == "resource-source-particle-provider-readiness-v1" &&
             text(ready, "bundle_sha256") == text(bootstrap["particle_source_bundle"], "sha256"),
         "Source particle receipt identities differ");
    auto yes = [](const rapidjson::Value &v, const char *k) {
        return v.IsObject() && v.HasMember(k) && v[k].IsBool() && v[k].GetBool();
    };
    need(yes(ready, "entity_emission_ready") && ready.HasMember("native") && yes(ready["native"], "providers_ready") &&
             yes(ready["native"], "precache_scripts_ready"),
         "Source particle native provider/precache planning is incomplete");
    need(bundle.HasMember("private_efct_package") && bundle["private_efct_package"].IsObject(),
         "Source particle bundle lacks private EFCT provider");
    const auto &efct = bundle["private_efct_package"];
    const auto efct_storage = file_view(path_utf8(text(efct, "output")));
    const auto efct_bytes = efct_storage->span();
    need(sha256_hex(efct_bytes) == text(efct, "sha256"), "Source private EFCT provider changed");
    need(bootstrap.HasMember("entities") && bootstrap["entities"].IsArray() &&
             bootstrap["entities"].Size() == document.entities.size() && bundle.HasMember("candidate_entities") &&
             bundle["candidate_entities"].IsArray(),
         "Source particle entity coverage differs");
    std::map<std::uint32_t, const rapidjson::Value *> candidates;
    for (const auto &r : bundle["candidate_entities"].GetArray())
        need(candidates.emplace(number(r, "entity"), &r).second, "Duplicate source particle identity");
    std::set<std::string> client_effects;
    need(ready["native"].HasMember("effects") && ready["native"]["effects"].IsArray(),
         "Source particle native effect inventory absent");
    for (const auto &r : ready["native"]["effects"].GetArray())
        if (yes(r, "client_precache"))
            client_effects.insert(text(r, "name"));
    for (std::size_t n = 0; n < document.entities.size(); ++n)
    {
        const auto &e = document.entities[n];
        if (e.property("classname") != "info_particle_system")
            continue;
        const auto &r = bootstrap["entities"][rapidjson::SizeType(n)];
        need(candidates.contains(number(r, "entity")) && yes(r, "candidate_serializable") &&
                 e.property("ClientSide") == "1" && e.property("model").empty() &&
                 client_effects.contains(e.property("effect_name")),
             "Source particle is not an admitted private client/precache row");
        const auto &c = *candidates.at(number(r, "entity"));
        need(r.HasMember("properties") && c.HasMember("properties") && r["properties"] == c["properties"] &&
                 r["properties"].IsArray() && r["properties"].Size() == e.properties.size(),
             "Source particle KVs differ from exact translated source row");
        for (std::size_t k = 0; k < e.properties.size(); ++k)
        {
            const auto &pair = r["properties"][rapidjson::SizeType(k)];
            need(pair.IsArray() && pair.Size() == 2 && pair[0].IsString() && pair[1].IsString() &&
                     e.properties[k].first == pair[0].GetString() && e.properties[k].second == pair[1].GetString(),
                 "Source particle serialized KVs differ");
        }
        need(r.HasMember("native_client_kv_contract") && r["native_client_kv_contract"].IsObject(),
             "Source particle native model-KV policy is unproved");
        const auto &contract = r["native_client_kv_contract"];
        need(
            text(contract, "binary_sha256") == text(bootstrap, "target_binary_sha256") &&
                text(contract, "binary_sha256") == "40e5bc721cd50341dfce0e7d32419f21d722d56ac2f46f00c83e08f4c1d3955f" &&
                text(contract, "factory") == "140643A40" && text(contract, "initializer") == "1407D57A0" &&
                text(contract, "field_walker") == "140884E50" && number(contract, "kv_required_flag") == 4 &&
                contract.HasMember("model_field") && number(contract["model_field"], "flags") == 2 &&
                contract["model_field"].HasMember("external_name") && contract["model_field"]["external_name"].IsNull(),
            "Source particle target client KV contract differs from measured native policy");
    }
    return true;
}
}
static bool measure_source_scene_render_geometry(const bsp::Container &image, bsp::GeometryInfo &output,
                                                 std::string &error, bool classified, bool source_sky_lighting = false)
{
    error.clear();
    try
    {
        need(image.version == 47 && image.max_lump == 127,
             "Unsupported source scene container");
        const auto &vertices20 = image.lumps[0x47].bytes;
        const auto &vertices32 = image.lumps[0x49].bytes;
        const auto n20 = vertices20.size() / 20, n32 = vertices32.size() / 32, total = n20 + n32;
        need(vertices20.size() % 20 == 0 && vertices32.size() % 32 == 0 && total,
             "Source scene vertex stride differs");
        need(classified || n20 == 0 || n32 == 0,
             "Mixed native streams require actual pinned source category admission");
        need(image.lumps[0x47].version == 0 && image.lumps[0x49].version == 0 && image.lumps[0x48].bytes.empty() &&
                 image.lumps[0x4a].bytes.empty(),
             "Source scene mixed/foreign vertex profile refused");
        const auto &meshes = image.lumps[0x50].bytes;
        const auto &sorts = image.lumps[0x52].bytes;
        const auto &positions = image.lumps[3].bytes;
        const auto &normals = image.lumps[30].bytes;
        const auto &indices = image.lumps[0x4f].bytes;
        const auto &bounds = image.lumps[0x51].bytes;
        need(!meshes.empty() && meshes.size() % 28 == 0 && !sorts.empty() &&
                 sorts.size() % 12 == 0 && sorts.size() <= meshes.size() / 28 * 12 &&
                 bounds.size() == meshes.size() / 28 * 32,
             "Unsupported source scene mesh spans");
        need(positions.size() == total * 12 && normals.size() == (total + n32) * 12 && indices.size() >= total * 2,
             "Source scene position/normal/tangent/index spans differ");
        need(image.lumps[0xe].bytes.size() == 64 && u32(image.lumps[0xe].bytes, 24) == 0 &&
                 u32(image.lumps[0xe].bytes, 28) == meshes.size() / 28,
             "Source scene requires one exact rendered world model");
        bsp::GeometryInfo result;
        std::size_t cursor = 0, index_cursor = 0, cursor20 = 0, cursor32 = 0;
        for (std::size_t m = 0; m < meshes.size() / 28; ++m)
        {
            auto p = m * 28, sp = std::size_t(u16(meshes, p + 22)) * 12;
            const auto flags = u32(meshes, p + 24);
            const bool native32 = (flags & 0x600u) == 0x200u;
            need(native32 || (flags & 0x600u) == 0x400u,
                 "Source scene mesh vertex format has no native32/native20 stream");
            const auto &vertices = native32 ? vertices32 : vertices20;
            auto &stream_cursor = native32 ? cursor32 : cursor20;
            const auto stream_total = native32 ? n32 : n20;
            const auto stride = native32 ? 32u : 20u;
            const auto count = u16(meshes, p + 4);
            need(count && count <= 21845 && sp + 12 <= sorts.size() && u32(meshes, p) == index_cursor &&
                     u16(meshes, p + 8) == count * 3 - 1 &&
                     std::uint64_t(u32(sorts, sp + 8)) + u16(meshes, p + 6) == stream_cursor &&
                     stream_cursor <= stream_total && count <= (stream_total - stream_cursor) / 3,
                 "Source scene is outside explicit native20/native32 draw profile");
            // BSP47 stores a bump mask and a reflection selector in adjacent bytes.
            need(meshes[p + 11] == bsp::source_mesh_cubemap(meshes[p + 11]), "Invalid source scene world cubemap selector");
            if (native32)
                need(meshes[p + 10] == 2 && (source_sky_lighting ? u16(sorts, sp + 2) < image.lumps[83].bytes.size() / 8
                                                                 : u16(sorts, sp + 2) == 0),
                     "Source native32 bump-mask/fullbright page binding differs");
            else if (classified)
                need(meshes[p + 10] == 0 && u16(sorts, sp + 2) == 0xffff,
                     "Special sky native20 has an unexpected bump/lightmap binding");
            CompileBounds box{};
            bool first = true;
            for (std::size_t t = 0; t < count; ++t)
                for (unsigned j = 0; j < 3; ++j)
                {
                    auto v = (cursor + t) * 3 + j, sv = stream_cursor + t * 3 + j, at = sv * stride;
                    need(u32(vertices, at) == v && u32(vertices, at + 4) == v &&
                             u16(indices, (index_cursor + t * 3 + j) * 2) == u16(meshes, p + 6) + t * 3 + std::array<unsigned, 3>{0, 2, 1}[j],
                         "Source scene vertex/index association differs");
                    for (unsigned axis = 0; axis < 2; ++axis)
                        need(std::isfinite(std::bit_cast<float>(u32(vertices, at + 8 + axis * 4))),
                             "Nonfinite source scene primary UV");
                    if (native32)
                    {
                        need((u32(vertices, at + 28) & 0x7fffffffu) == total + sv &&
                                 (source_sky_lighting ||
                                  (u32(vertices, at + 20) == 0x3f000000u && u32(vertices, at + 24) == 0x3f000000u)),
                             "Source native32 tangent/frame or fullbright UV association differs");
                        if (source_sky_lighting)
                            for (unsigned a = 0; a < 2; ++a)
                            {
                                const auto uv = std::bit_cast<float>(u32(vertices, at + 20 + a * 4));
                                need(std::isfinite(uv) && uv >= 0 && uv <= 1,
                                     "Source sky atlas UV outside admitted normalized domain");
                            }
                        const auto tangent = point(normals, (total + sv) * 12);
                        need(std::isfinite(tangent.x) && std::isfinite(tangent.y) && std::isfinite(tangent.z),
                             "Nonfinite source scene tangent");
                    }
                    auto pt = point(positions, v * 12);
                    if (first)
                    {
                        box = {pt, pt};
                        first = false;
                    }
                    extend(box, pt);
                    const auto n = point(normals, v * 12);
                    need(std::isfinite(n.x) && std::isfinite(n.y) && std::isfinite(n.z), "Nonfinite scene normal");
                }
            std::vector<Vec3> points;
            points.reserve(std::size_t(count) * 3);
            for (std::size_t v = cursor * 3; v < (cursor + count) * 3; ++v)
                points.push_back(point(positions, v * 12));
            need(bsp::mesh_bounds_cover(bounds, m, points),
                 "Native scene mesh bounds or bounding radius shrink actual geometry");
            const auto next = m + 1 < meshes.size() / 28 ? std::size_t(u32(meshes, p + 28)) : indices.size() / 2;
            need(bsp::mesh_owns_index_rows(indices, index_cursor, count, next),
                 "Source scene index rows after a mesh are neither the next mesh nor its odd-triangle padding");
            index_cursor = next;
            if (m == 0)
                result.world_bounds = box;
            else
            {
                extend(result.world_bounds, box.minimum);
                extend(result.world_bounds, box.maximum);
            }
            result.meshes.push_back({box, cursor, count, u16(sorts, sp)});
            cursor += count;
            stream_cursor += count * 3;
        }
        need(cursor * 3 == total && index_cursor * 2 == indices.size() && cursor20 == n20 && cursor32 == n32, "Scene render spans omit vertices");
        result.render_vertices = total;
        result.profile = classified ? "s3-source-classified-native32-special20-analysis-only"
                         : n32      ? "s3-source-linked-native32-wldc-fullbright-analysis-only"
                                    : "source-linked-scene-analysis";
        output = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
static bool check_measured_categories(const bsp::Container &image, const bsp::GeometryInfo &measured,
                                      const SourceWorldRenderCategories *categories, std::string &error)
{
    if (categories->target_categories.size() != measured.meshes.size())
    {
        error = "Source categories do not cover actual target meshes";
        return false;
    }
    if (!validate_source_world_render_categories(*categories, image, error))
        return false;
    return true;
}
bool inspect_source_scene_render_geometry(const bsp::Container &image, bsp::GeometryInfo &output, std::string &error,
                                          const SourceWorldRenderCategories *categories, bool source_sky_lighting)
{
    bsp::GeometryInfo measured;
    if (!measure_source_scene_render_geometry(image, measured, error, categories != nullptr, source_sky_lighting))
        return false;
    if (categories && !check_measured_categories(image, measured, categories, error))
        return false;
    output = std::move(measured);
    return true;
}
bool verify_source_scene_categories(std::span<const std::uint8_t> source, std::string_view expected_source_sha,
                                    const bsp::Container &image, bsp::GeometryInfo &geometry,
                                    SourceWorldRenderCategories &categories, std::string &error,
                                    const std::filesystem::path *sky_lighting_material_bindings,
                                    const SourceWorldRenderAdmission *verified_admission)
{
    try
    {
        need(source.size() <= 0x7fffffffu && sha256_hex(source) == expected_source_sha,
             "Pinned source category BSP identity differs");
        Document document;
        BspImportReport imported;
        auto attrs = std::make_shared<BspImportRenderAttributes>();
        if (!import_titanfall2_bsp(source, document, imported, error, attrs.get()))
            return false;
        BspSourceRenderBindings bindings;
        if (!build_bsp_source_render_bindings(document, attrs, bindings, error))
            return false;
        SourceWorldRenderCategories raw, mapped;
        if (!read_source_world_render_categories(source, bindings, raw, error))
            return false;
        bsp::GeometryInfo measured;
        if (!measure_source_scene_render_geometry(image, measured, error, true,
                                                  sky_lighting_material_bindings != nullptr) ||
            !map_source_world_render_categories(bindings, measured, raw, mapped, error) ||
            !check_measured_categories(image, measured, &mapped, error))
            return false;
        // Category mapping already proved that every target span has a single source owner.
        // Compare even when there is no lighting transfer or several spans share a sort.
        const auto &rows = image.lumps[0x50].bytes;
        for (std::size_t i = 0; i < measured.meshes.size(); ++i)
        {
            const auto owner = bindings.triangles_view()[measured.meshes[i].first_triangle].mesh_binding;
            const auto attribute = bindings.meshes_view()[owner].attribute_mesh;
            if (rows[i * 28 + 11] != bsp::source_mesh_cubemap(attrs->meshes[attribute].mesh_record[11]))
                throw Error("World mesh " + std::to_string(i) + " cubemap selector differs from pinned source");
        }
        if (sky_lighting_material_bindings)
        {
            SourceWorldRenderAdmission admission;
            SourceSkyTransferOptions options;
            options.transfer_source_realtime_lights = !image.lumps[122].bytes.empty();
            options.categories = std::make_shared<SourceWorldRenderCategories>(mapped);
            if (!(verified_admission
                      ? complete_source_sky_transfer_admission(*sky_lighting_material_bindings, expected_source_sha,
                                                               *verified_admission, admission, options, error)
                      : load_source_sky_transfer_admission(*sky_lighting_material_bindings, expected_source_sha,
                                                           admission, options, error)))
                return false;
            SourceSkyTransferInfo lighting;
            if (!validate_source_sky_lightmaps_analysis(document, bindings, admission, source, image, lighting, error,
                                                        options))
                return false;
        }
        geometry = std::move(measured);
        categories = std::move(mapped);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool verify_source_scene_sky_bindings(const std::filesystem::path &path, const bsp::Container &image,
                                      const SourceWorldRenderCategories &categories, std::string &error)
{
    try
    {
        auto data = json(read(path, ram_budget()));
        need(data.HasMember("materials") && data["materials"].IsArray() &&
                 data["materials"].Size() <= std::size_t((std::numeric_limits<std::uint16_t>::max)()) + 1,
             "Sky binding material collection invalid");
        auto canonical = [](std::string value) {
            for (char &c : value)
            {
                if (c == '\\')
                    c = '/';
                if (c >= 'A' && c <= 'Z')
                    c = char(c - 'A' + 'a');
            }
            return value;
        };
        std::map<std::string, const rapidjson::Value *> rows;
        for (const auto &row : data["materials"].GetArray())
            need(rows.emplace(canonical(text(row, "runtime_material")), &row).second,
                 "Duplicate sky/runtime material binding");
        const auto &meshes = image.lumps[0x50].bytes;
        const auto &sorts = image.lumps[0x52].bytes;
        const auto &textures = image.lumps[2].bytes;
        const auto &names = image.lumps[15].bytes;
        std::set<std::string> verified;
        for (std::size_t m = 0; m < categories.target_categories.size(); ++m)
            if (categories.target_categories[m] == 3 && (u32(meshes, m * 28 + 24) & 0x600u) == 0x400u)
            {
                const auto sort = std::size_t(u16(meshes, m * 28 + 22)) * 12;
                const auto texture = std::size_t(u16(sorts, sort)) * 16;
                const auto at = u32(textures, texture);
                need(at < names.size(), "Sky material name outside native string table");
                const auto end = std::find(names.begin() + at, names.end(), 0);
                need(end != names.end(), "Sky material name unbounded");
                const auto runtime = canonical(std::string(names.begin() + at, end));
                need(rows.contains(runtime), "Sky draw lacks an actual material binding");
                if (!verified.insert(runtime).second)
                    continue;
                const auto &row = *rows.at(runtime);
                need(text(row, "geometry_profile") == "s3-special-sky-native20",
                     "Special sky draw has no explicit native geometry profile");
                const auto material = read(path_utf8(text(row, "material_json")), ram_budget());
                need(sha256_hex(material) == text(row, "material_sha256"),
                     "Sky material declaration differs from bound identity");
                auto actual = json(material);
                need(text(row, "native_material_shader_set") == text(actual, "shaderSet"),
                     "Sky shader set is not the exact bound native material declaration");
            }
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool assemble_source_scene_analysis(const bsp::Container &input, const bsp::GeometryInfo &expected,
                                    const bsp::StaticPropDictionary &props,
                                    std::span<const bsp::StaticPropModelBounds> providers, const Document &document,
                                    bsp::Container &output, std::vector<bsp::EntitySidecar> &sidecars,
                                    std::string &error, const SourceWorldRenderCategories *categories,
                                    bool source_sky_lighting, bool source_particles_verified,
                                    std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    error.clear();
    try
    {
        bsp::GeometryInfo geometry;
        if (!inspect_source_scene_render_geometry(input, geometry, error, categories, source_sky_lighting))
            return false;
        need(geometry.meshes.size() == expected.meshes.size() && geometry.render_vertices == expected.render_vertices,
             "Scene geometry admission differs from actual bytes");
        for (std::size_t i = 0; i < geometry.meshes.size(); ++i)
            need(same(geometry.meshes[i].bounds.minimum, expected.meshes[i].bounds.minimum) &&
                     same(geometry.meshes[i].bounds.maximum, expected.meshes[i].bounds.maximum),
                 "Scene mesh bounds differ from verified geometry");
        need(!document.entities.empty() && document.entities.front().property("classname") == "worldspawn",
             "Scene bootstrap has no original worldspawn");
        std::size_t spawns = 0;
        static const std::set<std::string> admitted{
            "info_player_start",  "info_spawnpoint_human", "info_spawnpoint_human_start",
            "sky_camera",         "light_environment",     "light",
            "light_spot",         "light_dynamic",         "env_sun",
            "env_fog_controller", "fog_controller"};
        for (std::size_t n = 1; n < document.entities.size(); ++n)
        {
            const auto name = document.entities[n].property("classname");
            need(admitted.contains(name) || (source_particles_verified && name == "info_particle_system" &&
                                             document.entities[n].property("ClientSide") == "1" &&
                                             document.entities[n].property("model").empty()),
                 "Scene bootstrap includes an unsupported or unproved source entity class");
            if (name == "info_player_start" || name == "info_spawnpoint_human_start")
            {
                std::istringstream origin(document.entities[n].property("origin"));
                double x, y, z;
                need((origin >> x >> y >> z) && (origin >> std::ws).eof() && std::isfinite(x) && std::isfinite(y) &&
                         std::isfinite(z),
                     "Scene player start lacks a finite source origin");
                ++spawns;
            }
        }
        need(spawns > 0, "Scene bootstrap has no existing player start");
        auto staged = input;
        std::vector<bsp::EntitySidecar> generated;
        constexpr auto policy = bsp::StaticPropFormatPolicy::source_render_subdivisions;
        // Same provider resolution as the build job: every emitter encodes this one dictionary, and props
        // without readable provider bounds are reported (published only on success, like the output).
        auto resolved = props;
        std::vector<std::pair<ObjectId, std::string>> notes;
        bsp::resolve_static_prop_providers(resolved, providers, &notes);
        if (!bsp::emit_static_prop_visibility(resolved, providers, geometry, staged, error, policy,
                                              categories ? std::optional(categories->target_boundaries)
                                                         : std::nullopt) ||
            !bsp::bind_static_prop_default_lighting(resolved, staged, error, policy) ||
            !bsp::emit_entities(document, staged, generated, error))
            return false;
        if (!bsp::validate_hierarchical_world_visibility(geometry, staged, error, policy,
                                                         categories ? std::optional(categories->target_boundaries)
                                                                    : std::nullopt))
            return false;
        const std::set<unsigned> owned{0, 0x18, 0x23, 0x25, 0x27, 0x6a, 0x6b, 0x77, 0x78, 0x79, 0x7b};
        for (unsigned n = 0; n < 128; ++n)
            if (!owned.contains(n))
                need(staged.lumps[n].bytes == input.lumps[n].bytes &&
                         staged.lumps[n].version == input.lumps[n].version &&
                         staged.lumps[n].four_cc == input.lumps[n].four_cc,
                     "Scene composition changed render/collision/unowned data");
        output = std::move(staged);
        sidecars = std::move(generated);
        if (warnings)
            warnings->insert(warnings->end(), std::make_move_iterator(notes.begin()),
                             std::make_move_iterator(notes.end()));
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}

int run_map_source_scene_assembly_cli(const std::vector<std::string> &args)
{
    bool source_prop_lighting = args.size() == 13 && args[12] == "--source-prop-lighting";
    const bool classified = args.size() >= 12;
    need((args.size() == 11 || args.size() == 12 || source_prop_lighting) && args[0] == "map-source-scene-assembly" &&
             args[7] == "--render-receipt" && args[9] == "--material-bindings",
         "Usage: map-source-scene-assembly RENDER.bsp SPRP.bin SERIALIZATION.json MODEL_BINDINGS.json BOOTSTRAP.ent "
         "NEW_OUT_DIR --render-receipt RENDER_RECEIPT.json --material-bindings MATERIAL_BINDINGS.json "
         "[PINNED_SOURCE.bsp [--source-prop-lighting]]");
    const auto render_bytes = read(path_utf8(args[1]), ram_budget()),
               prop_bytes = read(path_utf8(args[2]), bsp::static_prop_byte_limit),
               serialization_bytes = read(path_utf8(args[3]), ram_budget()),
               binding_bytes = read(path_utf8(args[4]), ram_budget()),
               entity_bytes = read(path_utf8(args[5]), ram_budget()),
               render_receipt_bytes = read(path_utf8(args[8]), ram_budget());
    auto serialization = json(serialization_bytes), bindings = json(binding_bytes),
         render_receipt = json(render_receipt_bytes);
    const auto source_sha = text(bindings, "source_sha256");
    const bool source_sky_lighting = render_receipt.HasMember("profile") &&
                                     (text(render_receipt, "profile") == "s3-source-sky-lightmaps-only-analysis" ||
                                      text(render_receipt, "profile") == "s3-source-realtime-lightmaps-analysis");
    need(digest(source_sha) && text(bindings, "schema") == "resource-map-model-bindings-v1" &&
             text(serialization, "schema") == "resource-static-prop-serialization-v1" &&
             text(serialization, "source_sha256") == source_sha,
         "Scene source/provider identities differ");
    // Each input identity is hashed once and reused for the checks and the report.
    const auto binding_sha = sha256_hex(binding_bytes), render_sha = sha256_hex(render_bytes);
    need(text(serialization, "bindings_sha256") == binding_sha &&
             text(serialization, "target_sprp_payload_sha256") == sha256_hex(prop_bytes),
         "Scene serialized props or binding bytes differ from receipt");
    need(
        (text(render_receipt, "schema") == "resource-source-world-render-analysis-v1" ||
         (text(render_receipt, "schema") == "resource-source-world-native32-analysis-v1" &&
          (text(render_receipt, "profile") == "s3-source-linked-native32-wldc-fullbright-analysis-only" ||
           (classified && (text(render_receipt, "profile") == "s3-source-classified-native32-special20-analysis-only" ||
                           source_sky_lighting))))) &&
            text(render_receipt, "source_sha256") == source_sha &&
            text(render_receipt, "sha256") == render_sha,
        "Scene render receipt does not identify exact source/provider bytes");
    if (serialization.HasMember("direct_source_prop_lighting") && serialization["direct_source_prop_lighting"].IsTrue())
    {
        need(classified, "Direct static prop lighting requires --source-bsp with the original TF|2 BSP");
        source_prop_lighting = true;
    }
    const auto bootstrap_path = path_utf8(args[5]).parent_path() / "bootstrap.json";
    const auto bootstrap_bytes = read(bootstrap_path, ram_budget());
    auto bootstrap = json(bootstrap_bytes);
    need(text(bootstrap, "schema") == "resource-map-world-bootstrap-entities-v1" &&
             text(bootstrap, "source_sha256") == source_sha &&
             text(bootstrap, "entity_text_sha256") == sha256_hex(entity_bytes),
         "Scene bootstrap text does not match preserved source receipt");
    const auto material_binding_path = path_utf8(args[10]);
    std::string error;
    SourceWorldRenderAdmission material_admission;
    need(load_source_world_render_admission(path_utf8(args[10]), source_sha, material_admission, error), error);
    need(material_admission.material_receipt_sha256 == text(render_receipt, "material_receipt_sha256"),
         "Scene material binding receipt differs from original render admission");
    bsp::Container input;
    need(bsp::parse_container(render_bytes, input, error, bsp::ContainerProfilePolicy::source_analysis), error);
    bsp::GeometryInfo geometry;
    SourceWorldRenderCategories categories;
    Bytes source_bytes;
    if (classified)
    {
        source_bytes = read(path_utf8(args[11]), ram_budget());
        need(verify_source_scene_categories(source_bytes, source_sha, input, geometry, categories, error,
                                            source_sky_lighting ? &material_binding_path : nullptr,
                                            &material_admission),
             error);
        need(verify_source_scene_sky_bindings(path_utf8(args[10]), input, categories, error), error);
    }
    else
        need(inspect_source_scene_render_geometry(input, geometry, error), error);
    auto material_key = [](std::string value) {
        for (auto &c : value)
        {
            if (c == char(92))
                c = char(47);
            else if (c >= 'A' && c <= 'Z')
                c = char(c - 'A' + 'a');
        }
        return value;
    };
    std::set<std::string> admitted_materials;
    for (const auto &row : material_admission.materials)
        admitted_materials.insert(material_key(row.runtime_material));
    const auto &texture_rows = input.lumps[2].bytes;
    const auto &native_names = input.lumps[15].bytes;
    need(!texture_rows.empty() && texture_rows.size() % 16 == 0 &&
             texture_rows.size() / 16 <= std::size_t((std::numeric_limits<std::uint16_t>::max)()) + 1,
         "Scene material table outside bounded render admission");
    for (std::size_t n = 0; n < texture_rows.size() / 16; ++n)
    {
        const auto at = u32(texture_rows, n * 16);
        need(at < native_names.size(), "Scene material name offset is outside native table");
        const auto end = std::find(native_names.begin() + at, native_names.end(), 0);
        need(end != native_names.end(), "Scene material name is unterminated/excessive");
        need(admitted_materials.contains(material_key(std::string(native_names.begin() + at, end))),
             "Scene native material is not a verified private provider");
    }
    bsp::StaticPropDictionary props;
    constexpr auto policy = bsp::StaticPropFormatPolicy::source_render_subdivisions;
    need(bsp::validate_static_prop_dictionary(prop_bytes, props, error, policy), error);
    need(serialization.HasMember("instances") && serialization["instances"].IsArray() &&
             serialization["instances"].Size() == props.instances.size(),
         "Scene prop receipt instance coverage differs");
    need(bindings.HasMember("required_models") && bindings["required_models"].IsArray(),
         "Scene provider requirements invalid");
    std::map<std::string, std::pair<std::string, std::string>> routes;
    for (const auto &row : bindings["required_models"].GetArray())
        if (text(row, "status") == "resolved")
        {
            need(row.HasMember("binding"), "Scene resolved provider missing");
            const auto &b = row["binding"];
            const auto name = text(b, "target_model"), hash = text(b, "target_sha256"), file = text(b, "target_file");
            need(digest(hash), "Scene provider hash invalid");
            auto [at, inserted] = routes.emplace(name, std::pair{hash, file});
            need(inserted || at->second == std::pair{hash, file}, "Scene private route has conflicting providers");
        }
    std::vector<bool> targets(props.instances.size());
    std::set<std::uint32_t> sources;
    for (const auto &row : serialization["instances"].GetArray())
    {
        const auto target = number(row, "target_ordinal"), source = number(row, "source_ordinal");
        need(source < props.instances.size() && target < targets.size() && !targets[target] &&
                 sources.insert(source).second,
             "Scene prop ordinal is duplicated/outside dictionary");
        targets[target] = true;
        auto &prop = props.instances[target];
        prop.source_ordinal = source;
        prop.source_map_sha256 = source_sha;
        const auto name = text(row, "target_model");
        need(prop.model == name && same(prop.origin, vector(row, "origin")) &&
                 same(prop.angles, vector(row, "angles")) && row.HasMember("scale") && row["scale"].IsNumber() &&
                 row["scale"].GetDouble() == prop.scale && number(row, "solid") == prop.solid &&
                 number(row, "flags") == prop.flags,
             "Scene receipt differs from serialized native prop transform/flags");
        need(routes.contains(name) && routes.at(name).first == text(row, "provider_sha256") &&
                 routes.at(name).second == text(row, "provider_file"),
             "Scene serialized prop provider is not exact bound model");
    }
    need(number(serialization, "first_transparent") ==
                 props.first_transparent.value_or(std::uint32_t(props.instances.size())) &&
             number(serialization, "first_alpha_sorted") ==
                 props.first_alpha_sorted.value_or(std::uint32_t(props.instances.size())),
         "Scene native render counters differ from receipt");
    std::vector<bsp::StaticPropModelBounds> providers;
    std::size_t provider_bytes = 0;
    // Provider files are mapped and hashed concurrently; each mapping is kept so the
    // bounds below read the exact hashed bytes, and checks/failures stay in dictionary order.
    struct ProviderView
    {
        StoragePtr storage;
        std::string sha256;
        std::exception_ptr failure;
    };
    std::vector<ProviderView> provider_views(props.models.size());
    map_parallel_for(provider_views.size(), {}, [&](std::size_t i) {
        const auto route = routes.find(props.models[i]);
        if (route == routes.end())
            return; // rejected in order below without opening anything
        try
        {
            provider_views[i].storage = file_view(path_utf8(route->second.second));
            provider_views[i].sha256 = sha256_hex(provider_views[i].storage->span());
        }
        catch (...)
        {
            provider_views[i].failure = std::current_exception();
        }
    });
    for (std::size_t model = 0; model < props.models.size(); ++model)
    {
        const auto &name = props.models[model];
        need(routes.contains(name), "Scene native model dictionary lacks exact provider");
        const auto &route = routes.at(name);
        auto &staged = provider_views[model];
        if (staged.failure)
            std::rethrow_exception(staged.failure);
        const auto storage = std::move(staged.storage);
        const auto bytes = storage->span();
        need(bytes.size() <= UINT64_MAX - provider_bytes, "Scene provider batch size overflow");
        provider_bytes += bytes.size();
        need(staged.sha256 == route.first, "Scene native model provider changed");
        View v{bytes};
        v.require(0, 548);
        need(v.u32(0) == 0x54534449 && v.u32(4) == 54 && v.u32(80) == bytes.size(),
             "Scene provider is not complete S3 RMDL54");
        const auto metadata = static_model_bounds(bytes);
        need(metadata.flags & 0x10, "Scene prop provider is not native static model");
        bsp::StaticPropModelBounds b;
        b.model = name;
        b.provider_sha256 = route.first;
        // Studio header values behind the engine's fade distance for a row without an authored one.
        b.studio_flags = metadata.flags;
        b.fade_distance = metadata.fade_distance;
        for (unsigned i = 0; i < 3; ++i)
            need(std::isfinite(metadata.hull_min[i]) && std::isfinite(metadata.hull_max[i]) &&
                     std::isfinite(metadata.view_min[i]) && std::isfinite(metadata.view_max[i]) &&
                     metadata.hull_min[i] <= metadata.hull_max[i] && metadata.view_min[i] <= metadata.view_max[i],
                 "Scene model bounds nonfinite/inverted");
        b.bounds.minimum = {std::min(metadata.hull_min[0], metadata.view_min[0]),
                            std::min(metadata.hull_min[1], metadata.view_min[1]),
                            std::min(metadata.hull_min[2], metadata.view_min[2])};
        b.bounds.maximum = {std::max(metadata.hull_max[0], metadata.view_max[0]),
                            std::max(metadata.hull_max[1], metadata.view_max[1]),
                            std::max(metadata.hull_max[2], metadata.view_max[2])};
        b.skins = v.u32(228) ? std::min(v.u32(228), 256u) : 1u;
        providers.push_back(std::move(b));
    }
    Document document;
    need(parse(std::string_view(reinterpret_cast<const char *>(entity_bytes.data()), entity_bytes.size()), document,
               error),
         error);
    const bool particles_verified = source_particle_rows(bootstrap, document, source_sha);
    bsp::Container combined;
    std::vector<bsp::EntitySidecar> sidecars;
    std::vector<std::pair<ObjectId, std::string>> scene_warnings;
    need(assemble_source_scene_analysis(input, geometry, props, providers, document, combined, sidecars, error,
                                        classified ? &categories : nullptr, source_sky_lighting, particles_verified,
                                        &scene_warnings),
         error);
    for (const auto &[object, text] : scene_warnings)
        std::cerr << "warning: " << text << '\n';
    need(combined.lumps[0x23].bytes == prop_bytes, "Scene composition changed serialized prop order/counters");
    SourcePropLightingReport prop_light_report;
    if (source_prop_lighting)
    {
        if (!bind_source_static_prop_lighting(source_bytes, source_sha, props, combined, prop_light_report, error))
            throw Error(error);
    }
    merge_render_batches(combined);
    if (classified)
        transfer_tf2_s3_sun(source_bytes, combined, material_admission, props, providers);
    Bytes encoded;
    need(bsp::encode_container(combined, encoded, error, bsp::ContainerProfilePolicy::source_analysis), error);
    bsp::Container disk;
    need(bsp::parse_container(encoded, disk, error, bsp::ContainerProfilePolicy::source_analysis) &&
             bsp::validate_hierarchical_world_visibility(geometry, disk, error, policy,
                                                         classified ? std::optional(categories.target_boundaries)
                                                                    : std::nullopt),
         error);
    auto output = std::filesystem::absolute(path_utf8(args[6])).lexically_normal();
    need(!output.filename().empty() && output.filename() != "." && output.filename() != "..",
         "Scene output must name a fresh folder");
    const auto parent = std::filesystem::canonical(output.parent_path());
    output = parent / output.filename();
    need(!std::filesystem::exists(output), "Scene output already exists");
    if (source_prop_lighting)
    {
        SourcePropLightingReport checked;
        if (!validate_source_static_prop_lighting(source_bytes, source_sha, props, disk, checked, error))
            throw Error(error);
        need(checked.probe_sha256 == prop_light_report.probe_sha256 &&
                 checked.mapping_sha256 == prop_light_report.mapping_sha256,
             "Scene disk prop-lighting proof differs");
    }
    std::string report =
        "{\"schema\":\"resource-source-scene-assembly-v1\",\"source_sha256\":" + json_string(source_sha) +
        ",\"render_sha256\":" + json_string(render_sha) +
        ",\"material_receipt_sha256\":" + json_string(material_admission.material_receipt_sha256) +
        ",\"serialization_receipt_sha256\":" + json_string(sha256_hex(serialization_bytes)) +
        ",\"bindings_sha256\":" + json_string(binding_sha) +
        ",\"bootstrap_receipt_sha256\":" + json_string(sha256_hex(bootstrap_bytes)) +
        ",\"sha256\":" + json_string(sha256_hex(encoded)) +
        ",\"source_categories_pinned\":" + (classified ? "true" : "false") +
        ",\"bytes\":" + std::to_string(encoded.size()) + ",\"props\":" + std::to_string(props.instances.size()) +
        ",\"source_render_subdivisions_preserved\":true,\"render_and_collision_lumps_unchanged\":true,\"world_visibility_profile\":\"single-cell-hierarchical-analysis\",\"probe_lighting_profile\":" +
        json_string(source_prop_lighting ? "source-static-prop-probes-v1" : "native-null-mapping-default") +
        ",\"source_prop_lighting\":" + (source_prop_lighting ? "true" : "false") +
        ",\"probe_count\":" + std::to_string(prop_light_report.probes) +
        ",\"probe_mapped_props\":" + std::to_string(prop_light_report.mapped_props) +
        ",\"probe_fallback_props\":" + std::to_string(prop_light_report.fallback_props) +
        ",\"probe_world_lights\":" + std::to_string(prop_light_report.world_lights) +
        ",\"probe_storage_sha256\":" + json_string(prop_light_report.probe_sha256) +
        ",\"probe_source_sha256\":" + json_string(prop_light_report.source_probe_sha256) +
        ",\"probe_transcoded_lobes\":" + std::to_string(prop_light_report.transcoded_lobes) +
        ",\"probe_maximum_coefficient_error\":" + std::to_string(prop_light_report.maximum_coefficient_error) +
        ",\"probe_mapping_sha256\":" + json_string(prop_light_report.mapping_sha256) +
        ",\"engine_ready\":false,\"gamemode_parity\":false,\"analysis_only\":true}\n";
    Path stage;
    for (unsigned attempt = 0; attempt < 32 && stage.empty(); ++attempt)
    {
        auto candidate = parent / (".resource-source-scene-stage-" + std::to_string(GetCurrentProcessId()) + "-" +
                                   std::to_string(GetTickCount64()) + "-" + std::to_string(attempt));
        if (CreateDirectoryW(candidate.c_str(), nullptr))
            stage = std::move(candidate);
    }
    need(!stage.empty(), "Cannot reserve fresh scene staging folder");
    try
    {
        write(stage / "scene.bsp", encoded);
        for (const auto &sidecar : sidecars)
            write(stage / ("scene" + sidecar.suffix), sidecar.bytes);
        write(stage / "assembly.json", report);
        need(MoveFileW(stage.c_str(), output.c_str()), "Cannot publish fresh scene output");
    }
    catch (const std::exception &e)
    {
        throw Error(std::string(e.what()) + "; staging retained at " + path_text(stage));
    }
    std::cout << report;
    return 0;
}
}
