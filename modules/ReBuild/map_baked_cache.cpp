// Kept lighting bakes: the key of a bake and the file it is kept in (map_baked_cache.hpp).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "modules/ReBuild/map_baked_cache.hpp"
#include "foundation/core.hpp"
#include "foundation/load_trace.hpp"
#include "foundation/map_naming.hpp"
#include "foundation/publish_rename.hpp"
#include "foundation/rb_profile.hpp"
#include "foundation/runtime_settings.hpp"
#include "modules/ReBuild/map_baked_bounce.hpp"
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <limits>
#include <mutex>
#include <optional>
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
constexpr std::uint64_t magic = 0x31454b4142545552ull; // the bytes "RUTBAKE1"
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
    not_input(probe_markers, lit_models); // read by the probe bake, which runs after this one and is not kept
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
std::string changed(const std::vector<Input> &before, const std::vector<Input> &now)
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
        return "Lighting was baked again because the kept bake has another key.";
    std::string text = "Lighting was baked again because these inputs changed: ";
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
// The fewest bytes of 1 row of the list: a named digest, a text, a lump.
constexpr std::size_t named_digest_bytes = 8 + 32, text_bytes = 8, lump_row_bytes = 8 + 4 + 4 + 8 + 32;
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
        Fold key;
        key.all(magic, layout, std::uint64_t(ticket.inputs.size()));
        for (const auto &[name, digest] : ticket.inputs)
        {
            key.add(std::string_view(name));
            key.add(digest);
        }
        ticket.key = key.finish();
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
        const std::uint64_t size = std::filesystem::file_size(ticket.file, failed);
        std::ifstream in(ticket.file, std::ios::binary);
        if (failed || !in)
            throw std::runtime_error("its file could not be opened");
        const auto read_exact = [&in](std::uint8_t *to, std::size_t count) {
            in.read(reinterpret_cast<char *>(to), std::streamsize(count));
            Reader::need(in && std::size_t(in.gcount()) == count);
        };
        Reader::need(size >= head_bytes);
        std::array<std::uint8_t, head_bytes> head_raw{};
        read_exact(head_raw.data(), head_raw.size());
        Reader head{head_raw};
        const auto file_magic = head.take<std::uint64_t>(), file_layout = head.take<std::uint64_t>();
        if (file_magic != magic || file_layout != layout)
            throw std::runtime_error("its file has another layout");
        const auto key = head.digest();
        const auto list_bytes = head.take<std::uint64_t>();
        const auto list_digest = head.digest();
        Reader::need(list_bytes <= size - head_bytes);
        std::vector<std::uint8_t> list_raw(static_cast<std::size_t>(list_bytes));
        read_exact(list_raw.data(), list_raw.size());
        Reader::need(digest_of(list_raw) == list_digest);
        Reader list{list_raw};
        std::vector<Input> inputs(list.count(named_digest_bytes));
        for (auto &input : inputs)
        {
            input.first = list.text();
            input.second = list.digest();
        }
        std::vector<Input> profiles(list.count(named_digest_bytes));
        for (auto &profile : profiles)
        {
            profile.first = list.text();
            profile.second = list.digest();
        }
        if (key != ticket.key)
        {
            why = changed(inputs, ticket.inputs);
            return false;
        }
        // The data profiles a bake of this process would read are the ones the kept bake read.
        std::string other_profiles;
        for (const auto &profile : profiles)
            if (profile_digest(profile.first) != profile.second)
                other_profiles += (other_profiles.empty() ? "" : ", ") + profile.first;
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
        // Every size is taken off what the file still holds before anything of that size is allocated.
        std::uint64_t left = size - head_bytes - list_bytes;
        const auto claim = [&left](std::uint64_t bytes) {
            Reader::need(bytes <= left);
            left -= bytes;
            return static_cast<std::size_t>(bytes);
        };
        kept.surface_light.resize(claim(light_bytes));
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
            lump.bytes.resize(claim(bytes));
        }
        Reader::need(list.bytes.empty() && !left);
        read_exact(kept.surface_light.data(), kept.surface_light.size());
        for (auto &lump : kept.lumps)
            read_exact(lump.second.bytes.data(), lump.second.bytes.size());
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
        list.put(std::uint64_t(ticket.inputs.size()));
        for (const auto &input : ticket.inputs)
        {
            list.put(std::string_view(input.first));
            list.put(input.second);
        }
        // Every data profile this process has read by now, which holds every one the bake read.
        const auto profiles = rb_profile_names();
        list.put(std::uint64_t(profiles.size()));
        for (const auto &name : profiles)
        {
            list.put(std::string_view(name));
            list.put(profile_digest(name));
        }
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
        Bytes head;
        head.put(magic);
        head.put(layout);
        head.put(ticket.key);
        head.put(std::uint64_t(list.bytes.size()));
        head.put(digest_of(list.bytes));

        // Written beside the kept file and put in its place when it is whole, so a build that stops here leaves the
        // bake kept before as it was. The name is always the same: a file left behind is written over next time.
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
            const auto append = [&](const std::vector<std::uint8_t> &bytes) {
                out.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
                written += bytes.size();
            };
            append(head.bytes);
            append(list.bytes);
            append(light);
            for (const auto id : ids)
                append(after.lumps[id].bytes);
            out.flush();
            if (!out)
                throw problem("its file could not be written", unfinished);
        }
        std::error_code unmoved;
        rsr::publish_rename(unfinished, ticket.file, unmoved);
        if (unmoved)
            throw problem("its file could not be put in place, error " + std::to_string(unmoved.value()), ticket.file);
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
}
