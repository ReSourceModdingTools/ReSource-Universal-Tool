// Kept lighting bakes and kept packed assets: their keys and the files they are kept in (map_baked_cache.hpp).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "modules/ReBuild/map_baked_cache.hpp"
#include "foundation/core.hpp"
#include "formats/file_stat_cache.hpp"
#include "formats/map_scripts.hpp"
#include "formats/stream_dedup.hpp"
#include "foundation/load_trace.hpp"
#include "foundation/map_naming.hpp"
#include "foundation/publish_rename.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "foundation/rb_profile.hpp"
#include "foundation/runtime_settings.hpp"
#include "modules/ReBuild/map_baked_bounce.hpp"
#include "modules/ReBuild/map_reference_exhibits.hpp"
#include "modules/ReBuild/map_script_model_names.hpp"
#include "modules/ReBuild/map_surface_types.hpp"
#include "modules/ReBuild/map_terrain_blend.hpp"
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <tuple>
#include <type_traits>
// Last: it brings in windows.h (for the SHA-256 of the system), whose macros the headers above stay clear of.
#include "modules/ReBuild/map_scene_cache.hpp"

namespace rsr::map::baked_cache
{
struct Session
{
    std::filesystem::path folder;
    std::mutex lock;
    // The light of the last bake that made its own, the key of that bake, and how many bakes were given the light
    // since then: each of them has a file of its own.
    std::weak_ptr<const SurfaceLight> light;
    Digest light_key{};
    std::size_t given{};
};

namespace
{
constexpr std::uint64_t magic = 0x31454b4142545552ull;       // the bytes "RUTBAKE1"
constexpr std::uint64_t asset_magic = 0x3154455341545552ull; // the bytes "RUTASET1"
constexpr std::uint64_t probe_magic = 0x3145424f52545552ull; // the bytes "RUTROBE1"
constexpr std::uint64_t event_magic = 0x31544e5645545552ull; // the bytes "RUTEVNT1"
// Changes with anything about the key or the file. A kept bake of another layout is never read.
constexpr std::uint64_t layout = 1;
constexpr std::size_t head_bytes = 8 + 8 + 32 + 8 + 32; // magic, layout, key, bytes of the list, digest of the list
// Bytes hashed as 1 part. The parts are hashed on all workers and their digests then in order, so a digest does not
// depend on how many workers ran. It belongs to the layout and bounds nothing.
constexpr std::size_t part_bytes = std::size_t(4) << 20;
constexpr std::size_t lump_count = std::tuple_size_v<decltype(bsp::Container::lumps)>;
constexpr std::string_view lump_prefix = "lump ";

void unchecked() {}
// Names what is, on purpose, not in the key. Every member of a struct below is either hashed or passed to this.
template <class... T> void not_input(const T &...) {}
void trace(const std::string &text)
{
    rsr::load_trace("kept lighting bake: " + text);
}
// The time since it was made, for the trace only: nothing that is kept or compared holds a time.
struct Elapsed
{
    std::chrono::steady_clock::time_point start{std::chrono::steady_clock::now()};
    std::string text() const
    {
        const std::chrono::duration<double, std::milli> passed = std::chrono::steady_clock::now() - start;
        return std::to_string(passed.count()) + " ms";
    }
};
std::runtime_error problem(const std::string &what, const std::filesystem::path &file)
{
    return std::runtime_error(what + " (" + rsr::path_text(file) + ")");
}

// Arithmetic values and arrays of them have no padding: their bytes are their content.
template <class T> struct Flat : std::bool_constant<std::is_arithmetic_v<T>>
{
};
template <class T, std::size_t N> struct Flat<std::array<T, N>> : Flat<T>
{
};

// Hashes values member by member, never the bytes of a whole struct: padding is not content.
//
// Every struct is taken apart with a structured binding that names all of its members. A member added to one of them
// stops this file from compiling ("the number of identifiers must match the number of members") until it is named in
// the binding and then either hashed with the others, when a bake can read it, or passed to not_input().
class Fold
{
  public:
    Fold() : hash(unchecked)
    {
        buffer.reserve(buffer_bytes);
    }
    Digest finish()
    {
        flush();
        return hash.finish();
    }
    void raw(const void *data, std::size_t size)
    {
        const auto from = static_cast<const std::uint8_t *>(data);
        if (buffer.size() + size > buffer_bytes)
            flush();
        if (size >= buffer_bytes)
            hash.add(from, size);
        else
            buffer.insert(buffer.end(), from, from + size);
    }
    template <class... T> void all(const T &...value)
    {
        (add(value), ...);
    }
    template <class T>
        requires(std::is_arithmetic_v<T> || std::is_enum_v<T>)
    void add(const T &value)
    {
        raw(&value, sizeof value);
    }
    void add(std::string_view text)
    {
        add(std::uint64_t(text.size()));
        raw(text.data(), text.size());
    }
    template <class T, std::size_t N> void add(const std::array<T, N> &values)
    {
        if constexpr (Flat<T>::value)
            raw(values.data(), sizeof(T) * N);
        else
            for (const auto &value : values)
                add(value);
    }
    template <class T> void add(const std::vector<T> &values)
    {
        add(std::uint64_t(values.size()));
        if constexpr (Flat<T>::value)
            raw(values.data(), sizeof(T) * values.size());
        else
            for (const auto &value : values)
                add(value);
    }
    template <class T> void add(const std::optional<T> &value)
    {
        add(value.has_value());
        if (value)
            add(*value);
    }
    template <class T> void add(const std::shared_ptr<T> &value)
    {
        add(value != nullptr);
        if (value)
            add(*value);
    }
    void add(const Vec3 &value)
    {
        static_assert(sizeof(Vec3) == 3 * sizeof(double));
        raw(&value, sizeof value);
    }
    void add(const CompileBounds &value)
    {
        const auto &[minimum, maximum] = value;
        all(minimum, maximum);
    }
    void add(const CompileSurfaceColor &value)
    {
        const auto &[albedo, coverage, two_sided] = value;
        all(albedo, coverage, two_sided);
    }
    void add(const LightMask::Level &value)
    {
        const auto &[width, height, share] = value;
        all(width, height, share);
    }
    // Its content, wherever it lies in memory.
    void add(const LightMask &value)
    {
        const auto &[levels, placement] = value;
        all(levels, placement);
    }
    void add(const CompileMaterial &value)
    {
        const auto &[name, width, height, drawn, surface_id, low_alpha_surface_id, unpainted_alpha, color, top_color,
                     opaque, light_mask] = value;
        all(name, width, height, drawn, surface_id, low_alpha_surface_id, unpainted_alpha, color, top_color, opaque,
            light_mask);
    }
    void add(const CompileVertex &value)
    {
        const auto &[position, normal, uv, color, material_weights, tangent] = value;
        all(position, normal, uv, color, material_weights, tangent);
    }
    void add(const CompileTriangle &value)
    {
        const auto &[vertices, material, object, terrain, layer_blend, surface_flags, has_surface_flags, preview_light,
                     nearest_light, gameplay_contents, contents, covered_surface_id] = value;
        // The light of the editor preview. No bake reads it, and the GPU and the CPU preview do not make the same bits.
        not_input(preview_light, nearest_light);
        all(vertices, material, object, terrain, layer_blend, surface_flags, has_surface_flags, gameplay_contents,
            contents, covered_surface_id);
    }
    void add(const CompileWaterVolume &value)
    {
        const auto &[object, bounds, material] = value;
        all(object, bounds, material);
    }
    void add(const CollisionPlane &value)
    {
        const auto &[normal, distance] = value;
        all(normal, distance);
    }
    void add(const CompileCollision &value)
    {
        const auto &[kind, object, bounds, first_triangle, triangle_count, planes] = value;
        all(kind, object, bounds, first_triangle, triangle_count, planes);
    }
    void add(const CompileBvhNode &value)
    {
        const auto &[bounds, childType0, childType1, childType2, childType3, index0, index1, index2, index3] = value;
        all(bounds, childType0, childType1, childType2, childType3, index0, index1, index2, index3);
    }
    void add(const environment_lights::Cone &value)
    {
        const auto &[forward, inner, outer, exponent] = value;
        all(forward, inner, outer, exponent);
    }
    void add(const worldlights::AuthoredLight &value)
    {
        const auto &[radius, half_fraction, inverse_square, script_tweakable, cone] = value;
        all(radius, half_fraction, inverse_square, script_tweakable, cone);
    }
    void add(const CompileLight &value)
    {
        const auto &[object, position, color, intensity, authored] = value;
        all(object, position, color, intensity, authored);
    }
    void add(const CompileTerrainBlend &value)
    {
        const auto &[object, material_slots, provider_bound] = value;
        all(object, material_slots, provider_bound);
    }
    void add(const CompileChartPlan &value)
    {
        const auto &[object, x, y, width, height] = value;
        all(object, x, y, width, height);
    }
    void add(const CompileModelSurface &value)
    {
        const auto &[model, triangles, skins, uvs, masks, skin_masks] = value;
        all(model, triangles, skins, uvs, masks, skin_masks);
    }
    void add(const CompileLightSpace &value)
    {
        const auto &[origin, center, half] = value;
        all(origin, center, half);
    }
    void add(const bsp::StaticPropInstance &value)
    {
        const auto &[entity, model, origin, angles, lighting_origin, scale, skin, tint, solid, flags, source_ordinal,
                     cubemap, fade, source_model, source_map_sha256, contents_remove, parent_model, parent_entity,
                     parent_transform, render_group, light_space] = value;
        all(entity, model, origin, angles, lighting_origin, scale, skin, tint, solid, flags, source_ordinal, cubemap,
            fade, source_model, source_map_sha256, contents_remove, parent_model, parent_entity, parent_transform,
            render_group, light_space);
    }
    void add(const CompileModelInstance &value)
    {
        const auto &[entity, model, skin, origin, axes, scale, tint] = value;
        all(entity, model, skin, origin, axes, scale, tint);
    }
    void add(const CompileResult::Sun &value)
    {
        const auto &[direction, rgb, enabled, origin, ambient] = value;
        all(direction, rgb, enabled, origin, ambient);
    }
    void add(const bsp::MeshInfo &value)
    {
        const auto &[bounds, first_triangle, triangle_count, material] = value;
        all(bounds, first_triangle, triangle_count, material);
    }
    void add(const bsp::CubemapVolume::Plane &value)
    {
        const auto &[normal, distance] = value;
        all(normal, distance);
    }
    void add(const bsp::CubemapVolume &value)
    {
        const auto &[entity, convexes, bounds, size, priority, row, cube] = value;
        all(entity, convexes, bounds, size, priority, row, cube);
    }

  private:
    static constexpr std::size_t buffer_bytes = std::size_t(64) << 10;
    scene_cache::Hash hash;
    std::vector<std::uint8_t> buffer;
    void flush()
    {
        if (!buffer.empty())
            hash.add(buffer.data(), buffer.size());
        buffer.clear();
    }
};
Digest digest_of(std::span<const std::uint8_t> bytes)
{
    Fold fold;
    fold.raw(bytes.data(), bytes.size());
    return fold.finish();
}

// The named inputs of a key, or the contents of a kept file. Large ones are cut into parts that finish() hashes on
// all workers; what they point at has to stay where it is until then.
class Inputs
{
  public:
    // An input whose digest is known already.
    void ready(std::string name, const Digest &digest)
    {
        begin(std::move(name), 1, 1);
        parts.push_back([digest] { return digest; });
    }
    // A few values, hashed here and now.
    template <class... T> void values(std::string name, const T &...value)
    {
        Fold fold;
        fold.all(value...);
        ready(std::move(name), fold.finish());
    }
    // An input that 1 worker works out.
    void part(std::string name, std::function<Digest()> digest)
    {
        begin(std::move(name), 1, 1);
        parts.push_back(std::move(digest));
    }
    void bytes(std::string name, const std::uint8_t *data, std::size_t size)
    {
        const std::size_t count = (size + part_bytes - 1) / part_bytes;
        begin(std::move(name), size, count);
        for (std::size_t part = 0; part < count; ++part)
        {
            const std::size_t first = part * part_bytes, last = (std::min)(size, first + part_bytes);
            parts.push_back([data, first, last] {
                Fold fold;
                fold.raw(data + first, last - first);
                return fold.finish();
            });
        }
    }
    // Rows, each hashed member by member. per_part: how many rows are 1 part.
    template <class T>
    void rows(std::string name, const std::vector<T> &list,
              std::size_t per_part = (std::max)(std::size_t(1), part_bytes / sizeof(T)))
    {
        const std::size_t count = (list.size() + per_part - 1) / per_part;
        begin(std::move(name), list.size(), count);
        for (std::size_t part = 0; part < count; ++part)
        {
            const std::size_t first = part * per_part, last = (std::min)(list.size(), first + per_part);
            parts.push_back([&list, first, last] {
                Fold fold;
                for (std::size_t row = first; row < last; ++row)
                    fold.add(list[row]);
                return fold.finish();
            });
        }
    }
    // The digest of every input, in the order they were named.
    std::vector<Input> finish(const ParallelOptions &workers, ParallelStats &stats)
    {
        std::vector<Digest> digests(parts.size());
        const auto ran =
            map_parallel_for(parts.size(), workers, [&](std::size_t part) { digests[part] = parts[part](); });
        merge_parallel_stats(stats, ran);
        if (ran.cancelled)
            throw std::runtime_error("the build was cancelled");
        std::vector<Input> out;
        out.reserve(items.size());
        for (auto &item : items)
        {
            Fold fold;
            fold.all(item.size, std::uint64_t(item.count));
            for (std::size_t part = 0; part < item.count; ++part)
                fold.add(digests[item.first + part]);
            out.emplace_back(std::move(item.name), fold.finish());
        }
        return out;
    }

  private:
    struct Item
    {
        std::string name;
        std::uint64_t size{}; // bytes or rows
        std::size_t first{}, count{}; // its parts
    };
    std::vector<Item> items;
    std::vector<std::function<Digest()>> parts;
    void begin(std::string name, std::size_t size, std::size_t count)
    {
        items.push_back({std::move(name), size, parts.size(), count});
    }
};

// Hashing takes the workers and the memory the bake was given. 1 worker holds 1 small buffer.
ParallelOptions hashing(const BakedLightingOptions &options)
{
    ParallelOptions workers;
    workers.workers = options.workers;
    workers.cancel = options.cancel;
    workers.memory_budget_bytes = (std::min)(map_memory_budget(options.memory_budget), map_parallel_max_memory);
    workers.bytes_per_worker = map_parallel_min_memory;
    return workers;
}

// What the format profile says of the lumps: their names, for messages, and which of them hold the entity text.
struct LumpTable
{
    std::array<std::string, lump_count> names;
    std::array<bool, lump_count> outside{};
    std::string name(std::size_t id) const
    {
        return std::string(lump_prefix) + (names[id].empty() ? std::to_string(id) : names[id]);
    }
};
LumpTable lump_table()
{
    LumpTable table;
    const auto *lumps = rb_profile::member(rb_profile_json("formats/rbsp47.json"), "lumps");
    if (!lumps || !lumps->IsObject())
        return table;
    const auto id_of = [&](const rapidjson::Value *lump) -> std::optional<std::size_t> {
        const auto *id = rb_profile::member(lump, "id");
        if (!id || !id->IsUint64() || id->GetUint64() >= lump_count)
            return std::nullopt;
        return std::size_t(id->GetUint64());
    };
    for (auto lump = lumps->MemberBegin(); lump != lumps->MemberEnd(); ++lump)
        if (const auto id = id_of(&lump->value))
            table.names[*id].assign(lump->name.GetString(), lump->name.GetStringLength());
    // The entity text. It is written from the entities of the document and no bake reads it, so a build that only
    // changed entities has the key it had before. Without these 2 names in the profile every lump is in the key.
    for (const char *text : {"entities", "entity_partitions"})
        if (const auto id = id_of(rb_profile::member(lumps, text)))
            table.outside[*id] = true;
    return table;
}

// A data profile as this process reads it: the parsed file, which stays the same for as long as the process runs.
Digest profile_digest(const std::string &name)
{
    Fold fold;
    const auto *json = rb_profile_json(name);
    fold.add(json != nullptr);
    if (json)
    {
        rapidjson::StringBuffer text;
        rapidjson::Writer<rapidjson::StringBuffer> writer(text);
        if (!json->Accept(writer))
            throw std::runtime_error("data profile " + name + " could not be written out");
        fold.add(std::string_view(text.GetString(), text.GetSize()));
    }
    return fold.finish();
}

// The build of the program that holds the bake: what the linker writes into its header anew for every build. A kept
// bake of another build is never taken back, whatever changed between the 2.
void tool_build(Fold &fold)
{
    static const char here = 0;
    HMODULE program{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&here), &program) ||
        !program)
        throw std::runtime_error("the running program could not be found in memory");
    const auto base = reinterpret_cast<const std::uint8_t *>(program);
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0)
        throw std::runtime_error("the running program has no header to tell its build by");
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        throw std::runtime_error("the running program has no header to tell its build by");
    fold.all(nt->FileHeader.TimeDateStamp, nt->OptionalHeader.CheckSum, nt->OptionalHeader.SizeOfImage,
             nt->OptionalHeader.SizeOfCode, nt->OptionalHeader.AddressOfEntryPoint);
}
// The processor that does the arithmetic of the bake, as Windows names it for the whole PC: its kind, family, model
// and stepping. The same build can round the last bit of a sum another way on another one, so a folder of kept bakes
// that is moved to another PC is baked again there.
void processor(Fold &fold)
{
    SYSTEM_INFO pc{};
    GetNativeSystemInfo(&pc);
    fold.all(pc.wProcessorArchitecture, pc.wProcessorLevel, pc.wProcessorRevision);
}

// The content of a file the bake reads, as it is now. The bake reads it later itself, so the file has to stay as it
// is for as long as the build runs; the build panel writes it before the job and removes it after.
Digest file_digest(const std::filesystem::path &file)
{
    std::ifstream in(file, std::ios::binary);
    if (!in)
        throw problem("a file the bake reads could not be opened", file);
    Fold fold;
    std::vector<char> block(std::size_t(64) << 10);
    std::uint64_t size = 0;
    while (in)
    {
        in.read(block.data(), std::streamsize(block.size()));
        const auto got = static_cast<std::size_t>(in.gcount());
        fold.raw(block.data(), got);
        size += got;
    }
    if (!in.eof())
        throw problem("a file the bake reads could not be read", file);
    fold.add(size);
    return fold.finish();
}

void option_inputs(Inputs &inputs, const BakedLightingOptions &options)
{
    const auto &[workers, memory_budget, max_samples, max_light_tests, cancel, luxel_size, ambient, sky_directions,
                 page_limit, cube_samples, cache] = options;
    // How the bake is run, not what it makes: any number of workers and any budget that admits the bake make the same
    // bytes (tests/map_baked_lighting_tests.cpp bakes with 1 worker and with 8). A caller that names no budget
    // passes the RAM that is free when the build starts, so a key that held it would be a new key for every build.
    not_input(workers, memory_budget);
    not_input(cancel, cache); // when it stops and where it is kept
    inputs.values("bake options", max_samples, max_light_tests, luxel_size, ambient, sky_directions, page_limit,
                  !cube_samples.empty());
    // The bake copies the rows of the cube samples into the map as the file has them (emit_world_lighting), and
    // gives every mesh the row nearest to it. So the content of the file is an input. Its name is not: the build
    // panel writes the rows under a new name for every build.
    if (!cube_samples.empty())
        inputs.ready("cube samples", file_digest(cube_samples));
}
void scene_inputs(Inputs &inputs, const CompileResult &scene)
{
    const auto &[success, parallel, world_triangles, decal_triangles, clip_triangles, clip_volumes, materials,
                 terrain_blends, water_volumes, collision_primitives, collision_bvh, collision_quantum, lights,
                 probe_markers, lit_models, model_surfaces, model_instances, surface_light, chart_plans, atlas_width,
                 atlas_height, diagnostics, notes, provenance, sun] = scene;
    not_input(parallel, diagnostics, notes, provenance); // timings and messages
    not_input(probe_markers, lit_models); // read by the probe bake alone, which has them in its own key (admit_probes)
    not_input(surface_light);             // stands in the key as the key of the bake that made it (admit)
    inputs.values("scene values", success, collision_quantum, atlas_width, atlas_height);
    inputs.values("sun", sun);
    inputs.rows("world triangles", world_triangles);
    inputs.rows("decal triangles", decal_triangles);
    inputs.rows("clip triangles", clip_triangles);
    inputs.rows("clip volumes", clip_volumes);
    inputs.rows("materials", materials, 1); // the light mask of 1 material is a whole image
    inputs.rows("terrain blends", terrain_blends);
    inputs.rows("water volumes", water_volumes);
    inputs.rows("collision shapes", collision_primitives);
    inputs.rows("collision tree", collision_bvh);
    inputs.rows("lights", lights);
    inputs.rows("model surfaces", model_surfaces, 1); // 1 model holds as much as many rows of anything else
    inputs.rows("placed models", model_instances);
    inputs.rows("chart plans", chart_plans);
}
void geometry_inputs(Inputs &inputs, const bsp::GeometryInfo &geometry)
{
    const auto &[world_bounds, meshes, render_vertices, collision_vertices, collision_nodes, collision_leaf_dwords,
                 warnings, diagnostics, profile, engine_ready, full_physics_parity] = geometry;
    not_input(warnings, diagnostics); // messages: the output takes them from this build as they are
    inputs.values("geometry", world_bounds, meshes, render_vertices, collision_vertices, collision_nodes,
                  collision_leaf_dwords, profile, engine_ready, full_physics_parity);
}
void image_inputs(Inputs &inputs, const bsp::Container &image, const LumpTable &table)
{
    const auto &[version, map_revision, max_lump, lumps, cubemap_volumes] = image;
    Fold header;
    header.all(version, map_revision, max_lump);
    for (std::size_t id = 0; id < lumps.size(); ++id)
    {
        const auto &[bytes, lump_version, four_cc] = lumps[id];
        if (table.outside[id])
        {
            not_input(bytes, lump_version, four_cc);
            continue;
        }
        header.all(lump_version, four_cc, std::uint64_t(bytes.size()));
        if (!bytes.empty())
            inputs.bytes(table.name(id), bytes.data(), bytes.size());
    }
    inputs.ready("map header", header.finish());
    inputs.values("cubemap volumes", cubemap_volumes);
}

// The inputs that differ between a kept bake and this one, as a sentence for the build notes. Lumps follow from the
// scene, so they are counted when the scene changed too and named when nothing else did.
// again: what the build did because of it, as the start of a sentence.
std::string changed(const std::vector<Input> &before, const std::vector<Input> &now, const std::string &again)
{
    const auto find = [](const std::vector<Input> &list, const std::string &name) {
        return std::find_if(list.begin(), list.end(), [&](const Input &input) { return input.first == name; });
    };
    std::vector<std::string> names;
    for (const auto &input : now)
        if (const auto same = find(before, input.first); same == before.end() || same->second != input.second)
            names.push_back(input.first);
    for (const auto &input : before)
        if (find(now, input.first) == now.end())
            names.push_back(input.first);
    std::string others, lumps;
    std::size_t lumps_changed = 0;
    for (const auto &name : names)
    {
        const bool lump = name.starts_with(lump_prefix);
        auto &list = lump ? lumps : others;
        list += (list.empty() ? "" : ", ") + (lump ? name.substr(lump_prefix.size()) : name);
        lumps_changed += lump ? 1 : 0;
    }
    trace("inputs changed: " + others + (others.empty() || lumps.empty() ? "" : ", ") +
          (lumps.empty() ? "" : "map lumps " + lumps));
    if (names.empty())
        return again + " because the key is another one.";
    std::string text = again + " because these inputs changed: ";
    if (others.empty())
        text += "map lumps " + lumps;
    else
        text += others + (lumps_changed ? " and " + std::to_string(lumps_changed) + " map lumps" : "");
    return text + ".";
}

// The bytes of the list a kept file starts with, value by value.
struct Bytes
{
    std::vector<std::uint8_t> bytes;
    template <class T>
        requires(std::is_integral_v<T>)
    void put(T value)
    {
        const auto from = reinterpret_cast<const std::uint8_t *>(&value);
        bytes.insert(bytes.end(), from, from + sizeof value);
    }
    void put(const Digest &digest)
    {
        bytes.insert(bytes.end(), digest.begin(), digest.end());
    }
    void put(std::string_view text)
    {
        put(std::uint64_t(text.size()));
        const auto from = reinterpret_cast<const std::uint8_t *>(text.data());
        bytes.insert(bytes.end(), from, from + text.size());
    }
};
struct Reader
{
    std::span<const std::uint8_t> bytes;
    static void need(bool whole)
    {
        if (!whole)
            throw std::runtime_error("its file is damaged");
    }
    template <class T>
        requires(std::is_integral_v<T>)
    T take()
    {
        T value{};
        need(bytes.size() >= sizeof value);
        std::copy_n(bytes.data(), sizeof value, reinterpret_cast<std::uint8_t *>(&value));
        bytes = bytes.subspan(sizeof value);
        return value;
    }
    Digest digest()
    {
        Digest value{};
        need(bytes.size() >= value.size());
        std::copy_n(bytes.data(), value.size(), value.data());
        bytes = bytes.subspan(value.size());
        return value;
    }
    std::string text()
    {
        const auto size = take<std::uint64_t>();
        need(size <= bytes.size());
        std::string value(reinterpret_cast<const char *>(bytes.data()), std::size_t(size));
        bytes = bytes.subspan(std::size_t(size));
        return value;
    }
    // A row count that the bytes left can hold, so nothing larger than the file is ever allocated.
    std::size_t count(std::size_t row_bytes)
    {
        const auto rows = take<std::uint64_t>();
        need(rows <= bytes.size() / row_bytes);
        return std::size_t(rows);
    }
};
// A kept file while it is read: its list, whose bytes are checked, and then what the list describes.
struct KeptFile
{
    std::ifstream in;
    std::uint64_t size{}, left{}; // bytes of the file, and those behind the list that nothing claimed yet
    Digest key{};
    std::vector<std::uint8_t> list;
    KeptFile(const std::filesystem::path &file, std::uint64_t kind) : in(file, std::ios::binary)
    {
        std::error_code failed;
        size = std::filesystem::file_size(file, failed);
        if (failed || !in)
            throw std::runtime_error("its file could not be opened");
        Reader::need(size >= head_bytes);
        std::array<std::uint8_t, head_bytes> head_raw{};
        read(head_raw);
        Reader head{head_raw};
        const auto file_magic = head.take<std::uint64_t>(), file_layout = head.take<std::uint64_t>();
        if (file_magic != kind || file_layout != layout)
            throw std::runtime_error("its file has another layout");
        key = head.digest();
        const auto list_bytes = head.take<std::uint64_t>();
        const auto list_digest = head.digest();
        Reader::need(list_bytes <= size - head_bytes);
        list.resize(static_cast<std::size_t>(list_bytes));
        read(list);
        Reader::need(digest_of(list) == list_digest);
        left = size - head_bytes - list_bytes;
    }
    void read(std::span<std::uint8_t> to)
    {
        in.read(reinterpret_cast<char *>(to.data()), std::streamsize(to.size()));
        Reader::need(in && std::size_t(in.gcount()) == to.size());
    }
    // Every size is taken off what the file still holds before anything of that size is allocated.
    std::size_t claim(std::uint64_t bytes)
    {
        Reader::need(bytes <= left);
        left -= bytes;
        return static_cast<std::size_t>(bytes);
    }
};
// The fewest bytes of 1 row of the list: a named digest, a text, a lump.
constexpr std::size_t named_digest_bytes = 8 + 32, text_bytes = 8, lump_row_bytes = 8 + 4 + 4 + 8 + 32;
std::vector<Input> take_inputs(Reader &list)
{
    std::vector<Input> inputs(list.count(named_digest_bytes));
    for (auto &input : inputs)
    {
        input.first = list.text();
        input.second = list.digest();
    }
    return inputs;
}
void put_inputs(Bytes &list, const std::vector<Input> &inputs)
{
    list.put(std::uint64_t(inputs.size()));
    for (const auto &input : inputs)
    {
        list.put(std::string_view(input.first));
        list.put(input.second);
    }
}
// The data profiles a build of this process would read are the ones the kept one read: the names of those that are not.
std::string changed_profiles(const std::vector<Input> &profiles)
{
    std::string other;
    for (const auto &profile : profiles)
        if (profile_digest(profile.first) != profile.second)
            other += (other.empty() ? "" : ", ") + profile.first;
    return other;
}
// Every data profile this process has read by now, which holds every one that was read for what is kept.
std::vector<Input> read_profiles()
{
    std::vector<Input> profiles;
    for (const auto &name : rb_profile_names())
        profiles.push_back({name, profile_digest(name)});
    return profiles;
}
// The build of the tool and the inputs together are the key.
void close_key(Ticket &ticket, std::uint64_t kind)
{
    Fold key;
    key.all(kind, layout, std::uint64_t(ticket.inputs.size()));
    for (const auto &[name, digest] : ticket.inputs)
    {
        key.add(std::string_view(name));
        key.add(digest);
    }
    ticket.key = key.finish();
}
// Written beside the kept file and put in its place when it is whole, so a build that stops here leaves the one kept
// before as it was. The name is always the same: a file left behind is written over next time. Returns its bytes.
std::uint64_t publish(const Ticket &ticket, std::uint64_t kind, const Bytes &list,
                      const std::vector<std::span<const std::uint8_t>> &contents)
{
    Bytes head;
    head.put(kind);
    head.put(layout);
    head.put(ticket.key);
    head.put(std::uint64_t(list.bytes.size()));
    head.put(digest_of(list.bytes));
    std::error_code failed;
    std::filesystem::create_directories(ticket.file.parent_path(), failed);
    auto unfinished = ticket.file;
    unfinished += L".tmp";
    struct Remove
    {
        const std::filesystem::path &file;
        ~Remove()
        {
            std::error_code ignored;
            std::filesystem::remove(file, ignored);
        }
    } cleanup{unfinished};
    std::uint64_t written = 0;
    {
        std::ofstream out(unfinished, std::ios::binary | std::ios::trunc);
        const auto append = [&](std::span<const std::uint8_t> bytes) {
            out.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
            written += bytes.size();
        };
        append(head.bytes);
        append(list.bytes);
        for (const auto &bytes : contents)
            append(bytes);
        out.flush();
        if (!out)
            throw problem("its file could not be written", unfinished);
    }
    std::error_code unmoved;
    rsr::publish_rename(unfinished, ticket.file, unmoved);
    if (unmoved)
        throw problem("its file could not be put in place, error " + std::to_string(unmoved.value()), ticket.file);
    return written;
}
}

std::filesystem::path folder_of(std::string_view map_name)
{
    if (!map_name_valid(map_name))
        return {};
    // A map name is the stem of the map's files: 1 name, which is the folder of that map and nothing above it.
    const auto own = rsr::path_utf8(map_name);
    if (own.empty() || own != own.filename() || own == L"." || own == L"..")
        return {};
    return rsr::workspace_root() / L"cache" / L"baked-lighting" / own;
}

std::shared_ptr<Session> open(const std::filesystem::path &folder)
{
    auto session = std::make_shared<Session>();
    session->folder = folder;
    return session;
}

Ticket admit(Session &session, const CompileResult &scene, const bsp::Container &image,
             const bsp::GeometryInfo &geometry, const BakedLightingOptions &options)
{
    Ticket ticket;
    try
    {
        ticket.own_light = !scene.surface_light;
        std::size_t slot = 0;
        Inputs inputs;
        if (!ticket.own_light)
        {
            // A light the bake is given is a function of the bake that made it, so the key of that bake stands for
            // the light. A light from anywhere else has no key, and its bake is not kept.
            std::lock_guard guard(session.lock);
            if (session.light.lock() != scene.surface_light)
                throw std::runtime_error("the surface light this bake was given is not from a bake that has a key");
            inputs.ready("surface light", session.light_key);
            slot = ++session.given;
        }
        {
            Fold tool, cpu;
            tool_build(tool);
            processor(cpu);
            inputs.ready("tool build", tool.finish());
            inputs.ready("processor", cpu.finish());
        }
        const auto table = lump_table();
        option_inputs(inputs, options);
        scene_inputs(inputs, scene);
        geometry_inputs(inputs, geometry);
        image_inputs(inputs, image, table);
        ticket.inputs = inputs.finish(hashing(options), ticket.parallel);
        close_key(ticket, magic);
        ticket.file = session.folder / (std::to_wstring(slot) + L".rutbake");
        trace("inputs hashed in " + std::to_string(ticket.parallel.milliseconds) + " ms by " +
              std::to_string(ticket.parallel.workers) + " workers");
    }
    catch (const std::exception &e)
    {
        ticket.file.clear();
        ticket.unusable = e.what();
    }
    catch (const scene_cache::Miss &)
    {
        ticket.file.clear();
        ticket.unusable = "the inputs of the bake could not be hashed";
    }
    return ticket;
}

bool load(const Ticket &ticket, const BakedLightingOptions &options, Kept &kept, ParallelStats &parallel,
          std::string &why)
{
    why.clear();
    kept = {};
    if (ticket.file.empty())
        return false;
    try
    {
        const Elapsed took{};
        std::error_code failed;
        if (!std::filesystem::exists(ticket.file, failed))
            return false; // nothing kept yet
        KeptFile file(ticket.file, magic);
        const auto size = file.size;
        const auto &key = file.key;
        Reader list{file.list};
        const auto inputs = take_inputs(list), profiles = take_inputs(list);
        if (key != ticket.key)
        {
            why = changed(inputs, ticket.inputs, "Lighting was baked again");
            return false;
        }
        const auto other_profiles = changed_profiles(profiles);
        if (!other_profiles.empty())
        {
            trace("data profiles changed: " + other_profiles);
            why = "Lighting was baked again because these data profiles changed: " + other_profiles + ".";
            return false;
        }
        kept.samples = static_cast<std::size_t>(list.take<std::uint64_t>());
        kept.shadow_rays = static_cast<std::size_t>(list.take<std::uint64_t>());
        kept.shadowed_rays = static_cast<std::size_t>(list.take<std::uint64_t>());
        kept.pages = static_cast<std::size_t>(list.take<std::uint64_t>());
        Reader::need(kept.pages <= (std::numeric_limits<decltype(BakedLightingInfo::added_pages)>::max)());
        for (auto *texts : {&kept.warnings, &kept.alerts})
        {
            texts->resize(list.count(text_bytes));
            for (auto &text : *texts)
                text = list.text();
        }
        const auto own_light = list.take<std::uint8_t>();
        const auto light_bytes = list.take<std::uint64_t>();
        const auto light_digest = list.digest();
        Reader::need(own_light == std::uint8_t(ticket.own_light) && (own_light || !light_bytes));
        kept.surface_light.resize(file.claim(light_bytes));
        const auto table = lump_table();
        std::vector<Digest> lump_digests(list.count(lump_row_bytes));
        kept.lumps.resize(lump_digests.size());
        for (std::size_t row = 0; row < kept.lumps.size(); ++row)
        {
            auto &[id, lump] = kept.lumps[row];
            id = static_cast<std::size_t>(list.take<std::uint64_t>());
            lump.version = list.take<std::uint32_t>();
            lump.four_cc = list.take<std::uint32_t>();
            const auto bytes = list.take<std::uint64_t>();
            lump_digests[row] = list.digest();
            Reader::need(id < lump_count && !table.outside[id] && (!row || kept.lumps[row - 1].first < id));
            lump.bytes.resize(file.claim(bytes));
        }
        Reader::need(list.bytes.empty() && !file.left);
        file.read(kept.surface_light);
        for (auto &lump : kept.lumps)
            file.read(lump.second.bytes);
        Inputs content;
        content.bytes({}, kept.surface_light.data(), kept.surface_light.size());
        for (const auto &lump : kept.lumps)
            content.bytes({}, lump.second.bytes.data(), lump.second.bytes.size());
        const auto digests = content.finish(hashing(options), parallel);
        Reader::need(digests[0].second == light_digest);
        for (std::size_t row = 0; row < lump_digests.size(); ++row)
            Reader::need(digests[1 + row].second == lump_digests[row]);
        trace("taken back: " + std::to_string(size) + " bytes, " + std::to_string(kept.lumps.size()) + " lumps in " +
              took.text());
        return true;
    }
    catch (const std::exception &e)
    {
        kept = {};
        trace(std::string("not usable: ") + e.what());
        why = std::string("Lighting was baked again because the kept bake could not be used: ") + e.what() + " (" +
              rsr::path_text(ticket.file) + ").";
    }
    catch (const scene_cache::Miss &)
    {
        kept = {};
        why = "Lighting was baked again because the kept bake could not be hashed (" + rsr::path_text(ticket.file) +
              ").";
    }
    return false;
}

bool store(const Ticket &ticket, const BakedLightingOptions &options, const bsp::Container &before,
           const bsp::Container &after, const BakedLightingInfo &info, std::string &why)
{
    why.clear();
    if (ticket.file.empty())
        return false;
    try
    {
        const Elapsed took{};
        // A kept bake is put back as lumps into the image of a later build, so lumps are all a bake may change.
        if (after.version != before.version || after.map_revision != before.map_revision ||
            after.max_lump != before.max_lump || after.cubemap_volumes != before.cubemap_volumes)
            throw std::runtime_error("the bake changed more of the map than lumps");
        const auto workers = hashing(options);
        ParallelStats stats;
        std::array<std::uint8_t, lump_count> differs{};
        const auto compared = map_parallel_for(lump_count, workers, [&](std::size_t id) {
            const auto &old = before.lumps[id], &baked = after.lumps[id];
            differs[id] = old.version != baked.version || old.four_cc != baked.four_cc || old.bytes != baked.bytes;
        });
        merge_parallel_stats(stats, compared);
        if (compared.cancelled)
            throw std::runtime_error("the build was cancelled");
        std::vector<std::uint8_t> light;
        if (ticket.own_light)
        {
            if (!info.surface_light)
                throw std::runtime_error("the bake left no surface light");
            light = info.surface_light->kept();
        }
        const auto table = lump_table();
        Inputs content;
        content.bytes({}, light.data(), light.size());
        std::vector<std::size_t> ids;
        for (std::size_t id = 0; id < lump_count; ++id)
        {
            if (!differs[id])
                continue;
            if (table.outside[id])
                throw std::runtime_error("the bake changed " + table.name(id) + ", which is not part of its key");
            ids.push_back(id);
            content.bytes({}, after.lumps[id].bytes.data(), after.lumps[id].bytes.size());
        }
        const auto digests = content.finish(workers, stats);

        Bytes list;
        put_inputs(list, ticket.inputs);
        put_inputs(list, read_profiles());
        list.put(std::uint64_t(info.samples));
        list.put(std::uint64_t(info.shadow_rays));
        list.put(std::uint64_t(info.shadowed_rays));
        list.put(std::uint64_t(info.added_pages));
        for (const auto *texts : {&info.warnings, &info.alerts})
        {
            list.put(std::uint64_t(texts->size()));
            for (const auto &text : *texts)
                list.put(std::string_view(text));
        }
        list.put(std::uint8_t(ticket.own_light));
        list.put(std::uint64_t(light.size()));
        list.put(digests[0].second);
        list.put(std::uint64_t(ids.size()));
        for (std::size_t row = 0; row < ids.size(); ++row)
        {
            const auto &lump = after.lumps[ids[row]];
            list.put(std::uint64_t(ids[row]));
            list.put(std::uint32_t(lump.version));
            list.put(std::uint32_t(lump.four_cc));
            list.put(std::uint64_t(lump.bytes.size()));
            list.put(digests[1 + row].second);
        }
        std::vector<std::span<const std::uint8_t>> contents{light};
        for (const auto id : ids)
            contents.push_back(after.lumps[id].bytes);
        const auto written = publish(ticket, magic, list, contents);
        trace("kept: " + std::to_string(written) + " bytes, " + std::to_string(ids.size()) + " lumps in " +
              took.text() + ", of which hashing " + std::to_string(stats.milliseconds) + " ms");
        return true;
    }
    catch (const std::exception &e)
    {
        why = e.what();
    }
    catch (const scene_cache::Miss &)
    {
        why = "the bake could not be hashed";
    }
    trace("not kept: " + why);
    return false;
}

void remember(Session &session, const Ticket &ticket, const std::shared_ptr<const SurfaceLight> &light)
{
    if (!ticket.own_light || ticket.file.empty() || !light)
        return;
    std::lock_guard guard(session.lock);
    session.light = light;
    session.light_key = ticket.key;
    session.given = 0;
}

Ticket admit_probes(Session &session, const CompileResult &scene, const bsp::StaticPropDictionary &props,
                    const bsp::Container &image, const BakedLightingOptions &options, std::size_t samples)
{
    Ticket ticket;
    try
    {
        Inputs inputs;
        if (scene.surface_light)
        {
            std::lock_guard guard(session.lock);
            if (session.light.lock() != scene.surface_light)
                throw std::runtime_error("the surface light the probes were given is not from a bake that has a key");
            inputs.ready("surface light", session.light_key);
        }
        Fold tool, cpu;
        tool_build(tool);
        processor(cpu);
        inputs.ready("tool build", tool.finish());
        inputs.ready("processor", cpu.finish());
        inputs.values("light samples", samples);
        option_inputs(inputs, options);
        scene_inputs(inputs, scene);
        inputs.rows("probe positions", scene.probe_markers);
        inputs.rows("lit models", scene.lit_models);
        const auto &[models, instances, first_transparent, first_alpha_sorted] = props;
        inputs.values("static prop models", models, first_transparent, first_alpha_sorted);
        inputs.rows("static props", instances);
        image_inputs(inputs, image, lump_table());
        ticket.inputs = inputs.finish(hashing(options), ticket.parallel);
        close_key(ticket, probe_magic);
        ticket.file = session.folder / L"probes.rutkept";
    }
    catch (const std::exception &e)
    {
        ticket.file.clear();
        ticket.unusable = e.what();
    }
    catch (const scene_cache::Miss &)
    {
        ticket.file.clear();
        ticket.unusable = "the inputs of the probes could not be hashed";
    }
    return ticket;
}

bool load_probes(const Ticket &ticket, std::span<const unsigned> ids, bsp::Container &image, std::size_t &count,
                 std::vector<std::string> &notes, std::string &why)
{
    why.clear();
    std::error_code failed;
    if (ticket.file.empty() || !std::filesystem::exists(ticket.file, failed))
        return false;
    try
    {
        KeptFile file(ticket.file, probe_magic);
        Reader list{file.list};
        const auto inputs = take_inputs(list), profiles = take_inputs(list);
        if (file.key != ticket.key)
        {
            why = changed(inputs, ticket.inputs, "Light probes were baked again");
            return false;
        }
        if (const auto other = changed_profiles(profiles); !other.empty())
        {
            why = "Light probes were baked again because these data profiles changed: " + other + ".";
            return false;
        }
        const auto probes = static_cast<std::size_t>(list.take<std::uint64_t>());
        std::vector<std::string> told(list.count(text_bytes));
        for (auto &text : told)
            text = list.text();
        std::vector<bsp::Lump> lumps(ids.size());
        for (std::size_t i = 0; i < ids.size(); ++i)
        {
            Reader::need(list.take<std::uint64_t>() == ids[i]);
            lumps[i].version = list.take<std::uint32_t>();
            lumps[i].four_cc = list.take<std::uint32_t>();
            lumps[i].bytes.resize(file.claim(list.take<std::uint64_t>()));
            const auto digest = list.digest();
            file.read(lumps[i].bytes);
            Reader::need(digest_of(lumps[i].bytes) == digest);
        }
        Reader::need(list.bytes.empty() && !file.left);
        for (std::size_t i = 0; i < ids.size(); ++i)
            image.lumps[ids[i]] = std::move(lumps[i]);
        count = probes;
        notes = std::move(told);
        return true;
    }
    catch (const std::exception &e)
    {
        why = std::string("Light probes were baked again because the kept ones could not be used: ") + e.what() +
              " (" + rsr::path_text(ticket.file) + ").";
    }
    catch (const scene_cache::Miss &)
    {
        why = "Light probes were baked again because the kept ones could not be hashed (" +
              rsr::path_text(ticket.file) + ").";
    }
    return false;
}

bool store_probes(const Ticket &ticket, std::span<const unsigned> ids, const bsp::Container &image, std::size_t count,
                  const std::vector<std::string> &notes, std::string &why)
{
    why.clear();
    if (ticket.file.empty())
        return false;
    try
    {
        Bytes list;
        put_inputs(list, ticket.inputs);
        put_inputs(list, read_profiles());
        list.put(std::uint64_t(count));
        list.put(std::uint64_t(notes.size()));
        for (const auto &text : notes)
            list.put(std::string_view(text));
        std::vector<std::span<const std::uint8_t>> contents;
        for (const auto id : ids)
        {
            const auto &lump = image.lumps[id];
            list.put(std::uint64_t(id));
            list.put(std::uint32_t(lump.version));
            list.put(std::uint32_t(lump.four_cc));
            list.put(std::uint64_t(lump.bytes.size()));
            list.put(digest_of(lump.bytes));
            contents.push_back(lump.bytes);
        }
        trace("probes kept: " + std::to_string(publish(ticket, probe_magic, list, contents)) + " bytes");
        return true;
    }
    catch (const std::exception &e)
    {
        why = e.what();
    }
    catch (const scene_cache::Miss &)
    {
        why = "the probes could not be hashed";
    }
    return false;
}

namespace
{
// The entity properties the packing of assets reads. Whoever makes it read another one has to name it here: an edit of
// anything else on an entity (where it stands, who targets it) keeps the packed assets.
std::set<std::string> asset_properties()
{
    std::set<std::string> names{"classname", "model", "skin", "water_material", "fademaxdist", "fadedist"};
    for (const auto &[key, value] : rb_class_placement_keys_s3("prop_dynamic"))
        names.insert(std::string(key));
    return names;
}
// What the packing of assets reads of the map: the names its objects use, not where they are or what shape they have.
Digest asset_document(const Document &document)
{
    Fold fold;
    const auto properties = asset_properties();
    fold.add(std::uint64_t(document.entities.size()));
    for (const auto &entity : document.entities)
    {
        fold.add(entity.id);
        for (const auto &name : properties)
            fold.add(std::string_view(entity.property(name)));
        fold.add(std::uint64_t(entity.brushes.size()));
        for (const auto &brush : entity.brushes)
        {
            fold.all(brush.id, std::uint64_t(brush.faces.size()));
            for (const auto &face : brush.faces)
                fold.add(std::string_view(face.material));
        }
    }
    fold.add(std::uint64_t(document.terrains.size()));
    for (const auto &terrain : document.terrains)
    {
        // Which materials and which pairs of layers its triangles use, and how often.
        std::map<std::uint64_t, std::uint64_t> uses;
        std::map<std::pair<std::uint64_t, std::uint64_t>, std::uint64_t> blends;
        const bool blended = terrain.kind == TerrainMeshKind::Surface && terrain.material_layers.size() >= 2;
        for (const auto &triangle : terrain.triangles)
        {
            ++uses[triangle.material];
            if (blended)
            {
                const auto layers = terrain_triangle_layers(terrain, triangle);
                ++blends[{std::uint64_t(layers.base), std::uint64_t(layers.top)}];
            }
        }
        fold.all(terrain.id, terrain.kind, std::uint64_t(terrain.materials.size()),
                 std::uint64_t(terrain.material_layers.size()), std::uint64_t(uses.size()),
                 std::uint64_t(blends.size()));
        for (const auto *names : {&terrain.materials, &terrain.material_layers})
            for (const auto &name : *names)
                fold.add(std::string_view(name));
        for (const auto &[material, count] : uses)
            fold.all(material, count);
        for (const auto &[pair, count] : blends)
            fold.all(pair.first, pair.second, count);
    }
    return fold.finish();
}
Digest asset_scripts(const Document &document)
{
    Fold fold;
    for (const auto &script : document.scripts)
    {
        const auto &[name, realm, text, level] = script;
        fold.all(std::string_view(name), std::string_view(realm), std::string_view(text), level);
    }
    // What the scripts of the game and of the map compare model names with.
    const auto compared = compared_model_names(document);
    const auto &[names, parts, static_names, static_parts] = *compared;
    for (const auto *list : {&names, &parts, &static_names, &static_parts})
    {
        fold.add(std::uint64_t(list->size()));
        for (const auto &name : *list)
            fold.add(std::string_view(name));
    }
    return fold.finish();
}
// A file as the rest of the tool tells whether it is still the same one: its path, size and time.
void add_file(Fold &fold, const std::filesystem::path &file)
{
    fold.add(std::string_view(rsr::path_text(file)));
    std::error_code failed;
    const auto size = std::filesystem::file_size(file, failed);
    const bool there = !failed;
    fold.all(there, std::uint64_t(there ? size : 0));
    const auto time = std::filesystem::last_write_time(file, failed);
    fold.add(std::int64_t(failed ? 0 : time.time_since_epoch().count()));
}
Digest asset_packages(std::span<const Package> packages)
{
    Fold fold;
    fold.add(std::uint64_t(packages.size()));
    for (const auto &package : packages)
    {
        std::error_code failed;
        const bool file = std::filesystem::is_regular_file(package.path, failed);
        fold.add(file);
        if (file)
            add_file(fold, package.path);
        else
        {
            // Made in memory: its content is all there is to tell it by.
            fold.add(std::string_view(rsr::path_text(package.path)));
            const auto bytes = package.view().bytes;
            fold.add(std::uint64_t(bytes.size()));
            fold.raw(bytes.data(), bytes.size());
        }
        for (const auto *declared : {&package.streaming_paths, &package.optional_streaming_paths})
        {
            fold.add(std::uint64_t(declared->size()));
            for (const auto &name : *declared)
            {
                fold.add(std::string_view(name));
                std::filesystem::path stream;
                try
                {
                    stream = rsr::cached_streaming_companion(package.path, name);
                }
                catch (const std::exception &)
                {
                }
                add_file(fold, stream);
            }
        }
    }
    return fold.finish();
}
// The stream files of the installed game, which packed assets stream from instead of carrying a copy, and the names of
// its surface types.
Digest asset_game()
{
    Fold fold;
    try
    {
        const auto streams = rsr::game_streams_for({});
        fold.add(streams != nullptr);
        if (streams)
            for (const auto &stream : streams->files())
            {
                const auto &[declared, file, optional, bytes] = stream;
                fold.all(std::string_view(declared), optional, bytes);
                add_file(fold, file);
            }
    }
    catch (const std::exception &e)
    {
        fold.add(std::string_view(e.what()));
    }
    for (const auto &type : game_surface_types())
    {
        const auto &[name, base, game_material, id] = type;
        fold.all(std::string_view(name), std::string_view(base), std::string_view(game_material), id);
    }
    return fold.finish();
}

// Puts values into the list of a kept file, or takes them out of it, member by member. Both ways go through the same
// description of each struct, so they cannot differ, and a member added to one of them stops this file from compiling
// until it is named (see Fold).
template <bool taking> class Rows
{
  public:
    Bytes *to{};
    Reader *from{};
    template <class... T> void all(T &...value)
    {
        (row(value), ...);
    }
    template <class T>
        requires(std::is_arithmetic_v<T> || std::is_enum_v<T>)
    void row(T &value)
    {
        raw(&value, sizeof value);
    }
    void row(std::string &value)
    {
        if constexpr (taking)
            value = from->text();
        else
            to->put(std::string_view(value));
    }
    void row(Vec3 &value)
    {
        all(value.x, value.y, value.z);
    }
    template <class A, class B> void row(std::pair<A, B> &value)
    {
        all(value.first, value.second);
    }
    template <class T, std::size_t N> void row(std::array<T, N> &values)
    {
        if constexpr (Flat<T>::value)
            raw(values.data(), sizeof(T) * N);
        else
            for (auto &value : values)
                row(value);
    }
    template <class T> void row(std::vector<T> &values)
    {
        size(values);
        if constexpr (Flat<T>::value)
            raw(values.data(), sizeof(T) * values.size());
        else
            for (auto &value : values)
                row(value);
    }
    template <class K, class V> void row(std::map<K, V> &values)
    {
        std::vector<std::pair<K, V>> list;
        if constexpr (!taking)
            list.assign(values.begin(), values.end());
        row(list);
        if constexpr (taking)
            values = std::map<K, V>(list.begin(), list.end());
    }
    template <class T> void row(std::optional<T> &value)
    {
        bool has = value.has_value();
        row(has);
        if constexpr (taking)
            value = has ? std::optional<T>(T{}) : std::nullopt;
        if (has)
            row(*value);
    }
    // Rows that shared 1 mask share 1 again.
    void row(std::shared_ptr<const LightMask> &value)
    {
        std::uint64_t place = 0; // 0: none
        if constexpr (taking)
        {
            row(place);
            Reader::need(place <= masks.size() + 1);
            if (place == masks.size() + 1)
            {
                LightMask mask;
                row(mask);
                masks.push_back(std::make_shared<const LightMask>(std::move(mask)));
            }
            value = place ? masks[std::size_t(place - 1)] : nullptr;
        }
        else
        {
            const auto at = std::find(masks.begin(), masks.end(), value);
            place = value ? std::uint64_t(at - masks.begin()) + 1 : 0;
            row(place);
            if (value && at == masks.end())
            {
                masks.push_back(value);
                auto copy = *value;
                row(copy);
            }
        }
    }
    // A mask is mostly runs of texels that stop all light or none: as (texel, further ones like it) where that is
    // less than the texels themselves.
    void row(LightMask::Level &value)
    {
        auto &[width, height, share] = value;
        all(width, height);
        std::vector<std::uint8_t> runs;
        auto texels = std::uint64_t(share.size());
        if constexpr (!taking)
            for (std::size_t i = 0; i < share.size() && runs.size() < share.size();)
            {
                std::size_t next = i + 1;
                while (next < share.size() && next - i < 256 && share[next] == share[i])
                    ++next;
                runs.push_back(share[i]);
                runs.push_back(std::uint8_t(next - i - 1));
                i = next;
            }
        bool shorter = runs.size() < share.size();
        all(texels, shorter);
        if (!shorter)
            return row(share);
        row(runs);
        if constexpr (taking)
        {
            Reader::need(runs.size() % 2 == 0 && texels <= std::uint64_t(runs.size() / 2) * 256);
            share.reserve(std::size_t(texels));
            for (std::size_t i = 0; i < runs.size(); i += 2)
                share.insert(share.end(), std::size_t(runs[i + 1]) + 1, runs[i]);
            Reader::need(share.size() == texels);
        }
    }
    void row(LightMask &value)
    {
        auto &[levels, placement] = value;
        all(levels, placement);
    }
    void row(CompileBounds &value)
    {
        auto &[minimum, maximum] = value;
        all(minimum, maximum);
    }
    void row(CompileSurfaceColor &value)
    {
        auto &[albedo, coverage, two_sided] = value;
        all(albedo, coverage, two_sided);
    }
    void row(CompileMaterial &value)
    {
        auto &[name, width, height, drawn, surface_id, low_alpha_surface_id, unpainted_alpha, color, top_color, opaque,
               light_mask] = value;
        all(name, width, height, drawn, surface_id, low_alpha_surface_id, unpainted_alpha, color, top_color, opaque,
            light_mask);
    }
    void row(CompileModelSurface &value)
    {
        auto &[model, triangles, skins, uvs, masks_used, skin_masks] = value;
        all(model, triangles, skins, uvs, masks_used, skin_masks);
    }
    void row(bsp::StaticPropModelBounds &value)
    {
        auto &[model, bounds, skins, provider_sha256, contents, studio_flags, fade_distance, render_groups] = value;
        all(model, bounds, skins, provider_sha256, contents, studio_flags, fade_distance, render_groups);
    }
    void row(bsp::ModelLighting &value)
    {
        auto &[model, origin, bounds] = value;
        all(model, origin, bounds);
    }
    void row(CompileTerrainBlendProvider &value)
    {
        auto &[object, layers, material, package] = value;
        all(object, layers, material, package);
    }
    void row(CompileDiagnostic &value)
    {
        auto &[severity, object, message] = value;
        all(severity, object, message);
    }
    void row(UnpackedAsset &value)
    {
        auto &[type, name, first, uses] = value;
        all(type, name, first, uses);
    }

  private:
    std::vector<std::shared_ptr<const LightMask>> masks;
    void raw(void *value, std::size_t bytes)
    {
        const auto at = static_cast<std::uint8_t *>(value);
        if constexpr (taking)
        {
            Reader::need(from->bytes.size() >= bytes);
            std::copy_n(from->bytes.data(), bytes, at);
            from->bytes = from->bytes.subspan(bytes);
        }
        else
            to->bytes.insert(to->bytes.end(), at, at + bytes);
    }
    template <class T> void size(std::vector<T> &values)
    {
        if constexpr (taking)
            values.resize(from->count(Flat<T>::value ? sizeof(T) : 1));
        else
            to->put(std::uint64_t(values.size()));
    }
};
// What the packing changed of the map: the properties it set, by entity, and the names it gave materials.
struct Renamed
{
    std::vector<std::pair<std::uint64_t, std::vector<std::pair<std::string, std::string>>>> entities;
    std::map<std::string, std::string> materials;
};
void rename(Document &document, const Renamed &renamed)
{
    for (const auto &[at, properties] : renamed.entities)
    {
        Reader::need(at < document.entities.size());
        for (const auto &[key, value] : properties)
            document.entities[std::size_t(at)].set_property(key, value);
    }
    const auto material = [&](std::string &name) {
        if (const auto to = renamed.materials.find(name); to != renamed.materials.end())
            name = to->second;
    };
    for (auto &entity : document.entities)
        for (auto &brush : entity.brushes)
            for (auto &face : brush.faces)
                material(face.material);
    for (auto &terrain : document.terrains)
        for (auto *names : {&terrain.materials, &terrain.material_layers})
            for (auto &name : *names)
                material(name);
}
// Throws when the packing changed more of the map than Renamed can say.
Renamed renames(const Document &before, const Document &after)
{
    const auto need = [](bool same) {
        if (!same)
            throw std::runtime_error("the packing changed more of the map than names");
    };
    Renamed out;
    const auto material = [&](const std::string &from, const std::string &to) {
        if (from != to)
            need(out.materials.try_emplace(from, to).first->second == to);
    };
    need(before.entities.size() == after.entities.size() && before.terrains.size() == after.terrains.size());
    for (std::size_t i = 0; i < before.entities.size(); ++i)
    {
        const auto &was = before.entities[i], &is = after.entities[i];
        need(was.id == is.id && was.brushes.size() == is.brushes.size());
        std::vector<std::pair<std::string, std::string>> set;
        if (was.properties != is.properties)
            for (const auto &property : is.properties)
                if (std::find(was.properties.begin(), was.properties.end(), property) == was.properties.end())
                    set.push_back(property);
        if (!set.empty())
            out.entities.push_back({i, std::move(set)});
        for (std::size_t b = 0; b < was.brushes.size(); ++b)
        {
            need(was.brushes[b].faces.size() == is.brushes[b].faces.size());
            for (std::size_t f = 0; f < was.brushes[b].faces.size(); ++f)
                material(was.brushes[b].faces[f].material, is.brushes[b].faces[f].material);
        }
    }
    for (std::size_t i = 0; i < before.terrains.size(); ++i)
        for (const auto names : {&TerrainMesh::materials, &TerrainMesh::material_layers})
        {
            const auto &was = before.terrains[i].*names, &is = after.terrains[i].*names;
            need(was.size() == is.size());
            for (std::size_t n = 0; n < was.size(); ++n)
                material(was[n], is[n]);
        }
    auto again = before;
    rename(again, out);
    need(again.entities == after.entities && again.next_id == after.next_id && again.scripts == after.scripts);
    for (std::size_t i = 0; i < before.terrains.size(); ++i)
        need(again.terrains[i].materials == after.terrains[i].materials &&
             again.terrains[i].material_layers == after.terrains[i].material_layers);
    return out;
}
// The rows of the list of kept assets. What the caller asked with and what is measured is not kept.
template <bool taking>
void asset_rows(Rows<taking> &rows, bsp::CandidateAssetIsolationOutput &value, Renamed &renamed)
{
    auto &[runtime_document, reclassed, script_models, material_dimensions, surface_only_materials, static_prop_models,
           model_lighting, model_surfaces, files, manifest_json, warnings, alerts, diagnostics, unpacked, assets,
           terrain_blend_providers, bind_terrain_blends, keep_static, cubemap_projections, carried_models,
           projected_shaders, phases] =
        value;
    not_input(runtime_document, files); // as `renamed`, and behind the list
    not_input(bind_terrain_blends, keep_static, cubemap_projections, carried_models, phases);
    rows.all(renamed.entities, renamed.materials, reclassed, script_models, material_dimensions,
             surface_only_materials, static_prop_models, model_lighting, model_surfaces, manifest_json, warnings,
             alerts, diagnostics, unpacked, assets, terrain_blend_providers, projected_shaders);
}
constexpr const char *packed_again = "Assets were packed again";
}

Ticket admit_assets(const std::filesystem::path &folder, const Document &document, std::string_view map_name,
                    std::span<const Package> packages, const bsp::CandidateAssetIsolationOutput &asked,
                    const std::atomic_bool *cancel)
{
    Ticket ticket;
    if (folder.empty())
        return ticket;
    try
    {
        Inputs inputs;
        Fold tool, options;
        tool_build(tool);
        options.all(map_name, asked.bind_terrain_blends, std::uint64_t(asked.keep_static.size()));
        for (const auto id : asked.keep_static)
            options.add(id);
        options.add(std::uint64_t(asked.carried_models.size()));
        for (const auto &name : asked.carried_models)
            options.add(std::string_view(name));
        options.add(std::uint64_t(asked.cubemap_projections.size()));
        for (const auto &box : asked.cubemap_projections)
        {
            const auto &[enabled, axes, center, half, origin] = box;
            options.all(enabled, axes, center, half, origin);
        }
        inputs.ready("tool build", tool.finish());
        inputs.ready("options, cubemap boxes and models the game lacks", options.finish());
        inputs.part("models and materials of the map", [&] { return asset_document(document); });
        inputs.part("scripts", [&] { return asset_scripts(document); });
        inputs.part("game packages", [&] { return asset_packages(packages); });
        inputs.part("game files", [] { return asset_game(); });
        ParallelOptions workers;
        workers.cancel = cancel;
        ticket.inputs = inputs.finish(workers, ticket.parallel);
        close_key(ticket, asset_magic);
        ticket.file = folder / L"assets.rutkept";
    }
    catch (const std::exception &e)
    {
        ticket.file.clear();
        ticket.unusable = e.what();
    }
    catch (const scene_cache::Miss &)
    {
        ticket.file.clear();
        ticket.unusable = "the inputs of the packed assets could not be hashed";
    }
    return ticket;
}

bool load_assets(const Ticket &ticket, const Document &document, bsp::CandidateAssetIsolationOutput &kept,
                 const std::atomic_bool *cancel, std::string &why)
{
    why.clear();
    std::error_code failed;
    if (ticket.file.empty() || !std::filesystem::exists(ticket.file, failed))
        return false;
    try
    {
        const Elapsed took{};
        KeptFile file(ticket.file, asset_magic);
        Reader list{file.list};
        const auto inputs = take_inputs(list), profiles = take_inputs(list);
        if (file.key != ticket.key)
        {
            why = changed(inputs, ticket.inputs, packed_again);
            return false;
        }
        if (const auto other = changed_profiles(profiles); !other.empty())
        {
            why = std::string(packed_again) + " because these data profiles changed: " + other + ".";
            return false;
        }
        bsp::CandidateAssetIsolationOutput next;
        Renamed renamed;
        Rows<true> rows;
        rows.from = &list;
        asset_rows(rows, next, renamed);
        next.files.resize(list.count(text_bytes));
        std::vector<Digest> digests;
        for (auto &one : next.files)
        {
            one.path = list.text();
            one.bytes.resize(file.claim(list.take<std::uint64_t>()));
            digests.push_back(list.digest());
        }
        Reader::need(list.bytes.empty() && !file.left);
        Inputs content;
        for (auto &one : next.files)
        {
            file.read(one.bytes);
            content.bytes({}, one.bytes.data(), one.bytes.size());
        }
        ParallelOptions workers;
        workers.cancel = cancel;
        ParallelStats stats;
        const auto found = content.finish(workers, stats);
        for (std::size_t i = 0; i < digests.size(); ++i)
            Reader::need(found[i].second == digests[i]);
        next.runtime_document = document;
        rename(next.runtime_document, renamed);
        next.bind_terrain_blends = kept.bind_terrain_blends;
        next.keep_static = kept.keep_static;
        next.cubemap_projections = kept.cubemap_projections;
        kept = std::move(next);
        trace("packed assets taken back: " + std::to_string(file.size) + " bytes in " + took.text());
        return true;
    }
    catch (const std::exception &e)
    {
        why = std::string(packed_again) + " because the kept ones could not be used: " + e.what() + " (" +
              rsr::path_text(ticket.file) + ").";
    }
    catch (const scene_cache::Miss &)
    {
        why = std::string(packed_again) + " because the kept ones could not be hashed (" +
              rsr::path_text(ticket.file) + ").";
    }
    return false;
}

bool store_assets(const Ticket &ticket, const Document &document, bsp::CandidateAssetIsolationOutput &made,
                  std::string &why)
{
    why.clear();
    if (ticket.file.empty())
        return false;
    try
    {
        const Elapsed took{};
        auto renamed = renames(document, made.runtime_document);
        Inputs content;
        std::vector<std::span<const std::uint8_t>> contents;
        for (const auto &one : made.files)
        {
            content.bytes({}, one.bytes.data(), one.bytes.size());
            contents.push_back(one.bytes);
        }
        ParallelStats stats;
        const auto digests = content.finish({}, stats);
        Bytes list;
        put_inputs(list, ticket.inputs);
        put_inputs(list, read_profiles());
        Rows<false> rows;
        rows.to = &list;
        asset_rows(rows, made, renamed);
        list.put(std::uint64_t(made.files.size()));
        for (std::size_t i = 0; i < made.files.size(); ++i)
        {
            list.put(std::string_view(made.files[i].path));
            list.put(std::uint64_t(made.files[i].bytes.size()));
            list.put(digests[i].second);
        }
        const auto written = publish(ticket, asset_magic, list, contents);
        trace("packed assets kept: " + std::to_string(written) + " bytes in " + took.text());
        return true;
    }
    catch (const std::exception &e)
    {
        why = e.what();
    }
    catch (const scene_cache::Miss &)
    {
        why = "the packed assets could not be hashed";
    }
    trace("packed assets not kept: " + why);
    return false;
}

namespace
{
void add_found(Fold &fold, const std::vector<LocatedAsset> &found)
{
    fold.add(std::uint64_t(found.size()));
    for (const auto &one : found)
    {
        fold.all(std::string_view(one.type), one.guid, std::string_view(rsr::path_text(one.source.package)));
        fold.add(reference_game_package(one.source.package));
    }
}
Ticket admit_events(const std::filesystem::path &folder, const std::set<std::string> &names,
                    const AssetLocator &index)
{
    Ticket ticket;
    Fold tool, asked;
    tool_build(tool);
    asked.add(std::uint64_t(names.size()));
    for (const auto &name : names)
    {
        asked.add(std::string_view(name));
        add_found(asked, index.find_name(name).candidates);
    }
    ticket.inputs = {{"tool build", tool.finish()}, {"models and animations of the map", asked.finish()}};
    close_key(ticket, event_magic);
    ticket.file = folder / L"events.rutkept";
    return ticket;
}
// What the reading of the animations found behind the names.
Digest event_reads(const AssetLocator &index, const KeptEvents &made)
{
    Fold fold;
    for (const auto guid : made.looked_up)
        add_found(fold, index.find_guid(guid).candidates);
    for (const auto &package : made.opened)
        add_file(fold, package);
    return fold.finish();
}
}

bool load_events(const std::filesystem::path &folder, const std::set<std::string> &names, const AssetLocator &index,
                 std::set<map_scripts::EventName> &events)
{
    std::error_code failed;
    if (folder.empty() || !std::filesystem::exists(folder / L"events.rutkept", failed))
        return false;
    try
    {
        const auto ticket = admit_events(folder, names, index);
        KeptFile file(ticket.file, event_magic);
        Reader list{file.list};
        const auto inputs = take_inputs(list), profiles = take_inputs(list);
        if (file.key != ticket.key || !changed_profiles(profiles).empty())
        {
            trace("event names not taken back: the map or the tool changed");
            return false;
        }
        const auto reads = list.digest();
        KeptEvents kept;
        kept.looked_up.resize(list.count(sizeof(std::uint64_t)));
        for (auto &guid : kept.looked_up)
            guid = list.take<std::uint64_t>();
        kept.opened.resize(list.count(text_bytes));
        for (auto &package : kept.opened)
            package = rsr::path_utf8(list.text());
        for (auto left = list.count(3 * text_bytes); left; --left)
        {
            map_scripts::EventName one;
            one.realm = list.text();
            one.kind = list.text();
            one.name = list.text();
            kept.events.insert(std::move(one));
        }
        Reader::need(list.bytes.empty() && !file.left);
        if (event_reads(index, kept) != reads)
        {
            trace("event names not taken back: an installed package changed");
            return false;
        }
        events = std::move(kept.events);
        return true;
    }
    catch (const std::exception &e)
    {
        trace(std::string("event names not taken back: ") + e.what());
    }
    catch (const scene_cache::Miss &)
    {
        trace("event names not taken back: their inputs could not be hashed");
    }
    return false;
}

void store_events(const std::filesystem::path &folder, const std::set<std::string> &names,
                  const AssetLocator &index, const KeptEvents &made)
{
    if (folder.empty())
        return;
    try
    {
        const auto ticket = admit_events(folder, names, index);
        Bytes list;
        put_inputs(list, ticket.inputs);
        put_inputs(list, read_profiles());
        list.put(event_reads(index, made));
        list.put(std::uint64_t(made.looked_up.size()));
        for (const auto guid : made.looked_up)
            list.put(guid);
        list.put(std::uint64_t(made.opened.size()));
        for (const auto &package : made.opened)
            list.put(std::string_view(rsr::path_text(package)));
        list.put(std::uint64_t(made.events.size()));
        for (const auto &one : made.events)
            for (const auto &text : {one.realm, one.kind, one.name})
                list.put(std::string_view(text));
        trace("event names kept: " + std::to_string(publish(ticket, event_magic, list, {})) + " bytes");
    }
    catch (const std::exception &e)
    {
        trace(std::string("event names not kept: ") + e.what());
    }
    catch (const scene_cache::Miss &)
    {
        trace("event names not kept: their inputs could not be hashed");
    }
}
}
