// Original RMAX v3 serializer from the r-ex/rika public field declarations.
// Format reference: saved core/mdl/rmax.h. Targeted offset assignments establish
// file-relative header arrays, record-relative names/animation data, and global
// array element indices in Mesh/Vertex records. No exporter implementation copied.
#include "formats/rmax_export.hpp"
#include "formats/parallel_open.hpp"
#include <bit>
#include <cmath>
#include <functional>
#include <map>
#include <set>
namespace rsr
{
namespace
{
using U = std::uint64_t;
U limit()
{
    return available_physical_memory();
} // the whole RMAX image is built in memory

[[noreturn]] void bad(std::string_view why)
{
    throw Error("RMAX export: " + std::string(why));
}
struct Output
{
    Bytes bytes = Bytes(104);
    struct Name
    {
        U base, field;
        std::string text;
    };
    std::vector<Name> names;
    U alloc(U count, U stride)
    {
        if (stride && count > limit() / stride)
            bad("array exceeds available memory");
        const U size = count * stride;
        if (size > limit() - bytes.size())
            bad("file exceeds available memory");
        const U start = bytes.size();
        bytes.resize(size_t(start + size));
        return start;
    }
    void put(U at, U value, unsigned width = 4)
    {
        if (at > bytes.size() || width > bytes.size() - at)
            bad("write outside allocated record");
        for (unsigned i = 0; i < width; ++i)
            bytes[size_t(at + i)] = std::uint8_t(value >> (i * 8));
    }
    void scalar(U at, float value)
    {
        if (!std::isfinite(value))
            bad("nonfinite source value");
        put(at, std::bit_cast<std::uint32_t>(value));
    }
    void relative(U field, U base, U destination)
    {
        if (base > INT32_MAX || destination > INT32_MAX)
            bad("relative offset exceeds signed 32 bits");
        const auto delta = std::int64_t(destination) - std::int64_t(base);
        if (delta < INT32_MIN || delta > INT32_MAX)
            bad("relative offset overflow");
        put(field, std::uint32_t(std::int32_t(delta)));
    }
    void array(U field, U count, U offset)
    {
        if (count > INT32_MAX || offset > INT32_MAX)
            bad("header count/offset exceeds signed 32 bits");
        put(field, count);
        put(field + 4, count ? offset : 0);
    }
    void name(U base, U field, std::string text)
    {
        if (text.find('\0') != std::string::npos)
            bad("name contains NUL");
        names.push_back({base, field, std::move(text)});
    }
    void finish()
    {
        std::map<std::string, U> table;
        for (const auto &name : names)
        {
            auto it = table.find(name.text);
            if (it == table.end())
            {
                const U at = alloc(name.text.size() + 1, 1);
                std::copy(name.text.begin(), name.text.end(), bytes.begin() + size_t(at));
                it = table.emplace(name.text, at).first;
            }
            relative(name.field, name.base, it->second);
        }
    }
};
void vector(Output &out, U at, std::span<const float> values)
{
    for (auto v : values)
    {
        out.scalar(at, v);
        at += 4;
    }
}
void quaternion(std::span<const float> q)
{
    double length = 0;
    for (auto value : q)
    {
        if (!std::isfinite(value))
            bad("nonfinite quaternion");
        length += double(value) * value;
    }
    if (std::abs(length - 1) > 1e-3)
        bad("source quaternion is not normalized");
}
std::string leaf(const BlenderTransferAsset &asset)
{
    auto stem = path_text(path_utf8(asset.name.empty() ? asset.model->name : asset.name).stem());
    if (stem.empty() || stem == "." || stem == "..")
        stem = "asset";
    return path_text(checked_relative(stem + ".rmax"));
}
struct Selected
{
    const PreviewSubmesh *mesh = nullptr;
    unsigned material = 0, collection = 0;
    U first_vertex = 0, first_face = 0, first_weight = 0; // global record indices of this mesh
};
struct Collection
{
    std::string name;
    unsigned meshes = 0;
};
}
ExportResult export_blender_rmax(const BlenderTransferAsset &asset, BlenderTransferOptions options)
{
    if (!asset.model)
        bad("missing decoded model");
    const auto &model = *asset.model;
    if (model.bones.size() > 65535 || model.materials.size() > 32767)
        bad("model exceeds the RMAX 16-bit bone and material index range");
    Output out;
    out.put(0, 0x78616d72);
    out.put(4, 3, 1);
    out.put(5, 2, 1);
    const auto filename = leaf(asset);
    out.name(0, 8, filename);
    out.name(0, 12, model.name);
    std::set<std::string> bone_names;
    std::vector<unsigned char> state(model.bones.size());
    std::function<void(unsigned)> check = [&](unsigned i) {
        if (state[i] == 2)
            return;
        if (state[i] == 1)
            bad("cyclic source skeleton");
        state[i] = 1;
        const auto parent = model.bones[i].parent;
        if (parent < -1 || parent >= int(model.bones.size()))
            bad("invalid parent bone");
        if (parent >= 0)
            check(unsigned(parent));
        state[i] = 2;
    };
    const auto bone_at = out.alloc(model.bones.size(), 48);
    out.array(16, model.bones.size(), bone_at);
    for (unsigned i = 0; i < model.bones.size(); ++i)
    {
        check(i);
        const auto &bone = model.bones[i];
        if (bone.name.empty() || !bone_names.insert(lower(bone.name)).second)
            bad("missing or ambiguous bone name");
        quaternion(bone.rotation);
        const U at = bone_at + U(i) * 48;
        out.name(at, at, bone.name);
        out.put(at + 4, std::uint32_t(bone.parent));
        vector(out, at + 8, bone.position);
        vector(out, at + 20, bone.rotation);
        vector(out, at + 36, bone.scale);
    }
    const auto material_at = out.alloc(model.materials.size(), 8);
    out.array(32, model.materials.size(), material_at);
    for (unsigned i = 0; i < model.materials.size(); ++i)
        out.name(material_at + U(i) * 8, material_at + U(i) * 8, model.materials[i].name);
    std::vector<Selected> selected;
    std::vector<Collection> collections;
    std::map<std::pair<unsigned, unsigned>, unsigned> collection_ids;
    U vertices = 0, faces = 0, weights = 0;
    if (!asset.animation)
    {
        if (options.skin >= std::max<std::size_t>(1, model.skin_families.size()))
            bad("selected skin outside source families");
        for (const auto &mesh : model.submeshes)
        {
            if (mesh.lod != options.lod || (options.bodypart && mesh.bodypart != *options.bodypart) ||
                (options.bodymodel && mesh.bodymodel != *options.bodymodel))
                continue;
            if (mesh.vertex_count > 65535)
                bad("mesh exceeds 65535 vertices; RMAX 16-bit face indices require splitting before export");
            if (mesh.first_vertex > model.vertices.size() ||
                mesh.vertex_count > model.vertices.size() - mesh.first_vertex ||
                mesh.first_index > model.indices.size() || mesh.index_count > model.indices.size() - mesh.first_index ||
                mesh.index_count % 3)
                bad("invalid mesh ranges");
            auto material = mesh.material_slot;
            if (!model.skin_families.empty())
            {
                if (material >= model.skin_families[options.skin].size())
                    bad("material outside selected skin");
                material = model.skin_families[options.skin][material];
            }
            if (material >= model.materials.size())
                bad("mesh material is absent");
            const auto key = std::pair{mesh.bodypart, mesh.bodymodel};
            auto it = collection_ids.find(key);
            if (it == collection_ids.end())
            {
                if (collections.size() >= 32767)
                    bad("collection index exceeds signed 16 bits");
                std::string name = "body" + std::to_string(mesh.bodypart) + "_model" + std::to_string(mesh.bodymodel);
                if (mesh.bodypart < model.bodyparts.size())
                {
                    const auto &part = model.bodyparts[mesh.bodypart];
                    name = part.name;
                    if (mesh.bodymodel < part.models.size())
                        name += "/" + part.models[mesh.bodymodel];
                }
                it = collection_ids.emplace(key, unsigned(collections.size())).first;
                collections.push_back({std::move(name), 0});
            }
            ++collections[it->second].meshes;
            selected.push_back({&mesh, material, it->second, vertices, faces, weights});
            vertices += mesh.vertex_count;
            faces += mesh.index_count / 3;
            for (unsigned i = 0; i < mesh.vertex_count; ++i)
                weights += model.vertices[mesh.first_vertex + i].influences.size();
        }
        if (!model.submeshes.empty() && selected.empty())
            bad("selected LOD/body filters have no meshes");
    }
    const U collection_at = out.alloc(collections.size(), 8), mesh_at = out.alloc(selected.size(), 32),
            face_at = out.alloc(faces, 8), vertex_at = out.alloc(vertices, 32), color_at = out.alloc(vertices, 4),
            uv_at = out.alloc(vertices * 3, 8), weight_at = out.alloc(weights, 8);
    out.array(48, collections.size(), collection_at);
    out.array(40, selected.size(), mesh_at);
    out.array(56, faces, face_at);
    out.array(64, vertices, vertex_at);
    out.array(72, vertices, color_at);
    out.array(80, vertices * 3, uv_at);
    out.array(88, weights, weight_at);
    for (unsigned i = 0; i < collections.size(); ++i)
    {
        const U at = collection_at + U(i) * 8;
        out.name(at, at, collections[i].name);
        out.put(at + 4, collections[i].meshes);
    }
    // Meshes write disjoint, preallocated record ranges, so parallel output is byte-identical to a serial pass.
    parallel_for_budgeted(selected.size(), nullptr, 0, [&](std::size_t m) {
        const auto &item = selected[m];
        U vertex_index = item.first_vertex, face_index = item.first_face, weight_index = item.first_weight;
        const auto &mesh = *item.mesh;
        const U at = mesh_at + U(m) * 32;
        out.put(at, item.material, 2);
        out.put(at + 2, item.collection, 2);
        out.put(at + 4, mesh.vertex_count);
        out.put(at + 8, vertex_index);
        out.put(at + 12, vertex_index);
        out.put(at + 16, vertex_index * 3);
        out.put(at + 20, 3, 2);
        out.put(at + 22, 13, 2);
        out.put(at + 24, mesh.index_count / 3);
        out.put(at + 28, face_index);
        for (unsigned i = 0; i < mesh.vertex_count; ++i, ++vertex_index)
        {
            const auto &vertex = model.vertices[mesh.first_vertex + i];
            const U v = vertex_at + vertex_index * 32;
            vector(out, v, vertex.position);
            vector(out, v + 12, vertex.normal);
            out.put(v + 24, vertex.influences.size());
            out.put(v + 28, weight_index);
            out.put(color_at + vertex_index * 4, vertex.color);
            vector(out, uv_at + vertex_index * 24, vertex.uv);
            vector(out, uv_at + vertex_index * 24 + 8, vertex.uv2);
            vector(out, uv_at + vertex_index * 24 + 16, vertex.uv3);
            double total = 0;
            for (const auto &influence : vertex.influences)
            {
                if (influence.bone >= model.bones.size() || !std::isfinite(influence.weight) || influence.weight < 0)
                    bad("invalid vertex influence");
                out.put(weight_at + weight_index * 8, influence.bone);
                out.scalar(weight_at + weight_index * 8 + 4, influence.weight);
                total += influence.weight;
                ++weight_index;
            }
            if (total != 0 && std::abs(total - 1) > 1e-3)
                bad("vertex influences are not normalized");
        }
        for (unsigned i = 0; i < mesh.index_count; i += 3, ++face_index)
        {
            const U f = face_at + face_index * 8;
            for (unsigned j = 0; j < 3; ++j)
            {
                const auto index = model.indices[mesh.first_index + i + j];
                if (index < mesh.first_vertex || index - mesh.first_vertex >= mesh.vertex_count)
                    bad("face index outside mesh vertex range");
                out.put(f + j * 2, index - mesh.first_vertex, 2);
            }
            out.put(f + 6, 0xffff, 2);
        }
    });
    if (asset.animation)
    {
        const auto &info = animation_info(*asset.animation);
        if (!info.frames || info.frames > 65535 || !std::isfinite(info.fps) || info.fps <= 0 ||
            U(info.frames) * model.bones.size() > limit() / 40)
            bad("animation frame/track extent exceeds RMAX profile");
        if (info.delta && !asset.base_animation)
            bad("additive export requires an explicit base animation");
        const U anim = out.alloc(1, 16), tracks = out.alloc(model.bones.size(), 8),
                data = out.alloc(U(model.bones.size()) * info.frames, 40);
        out.array(96, 1, anim);
        out.name(anim, anim, asset.name.empty() ? info.name : asset.name);
        out.put(anim + 6, info.frames, 2);
        out.scalar(anim + 8, info.fps);
        out.relative(anim + 12, anim, tracks);
        for (unsigned bone = 0; bone < model.bones.size(); ++bone)
        {
            const U track = tracks + U(bone) * 8;
            out.put(track, 7, 2);
            out.put(track + 2, bone, 2);
            out.relative(track + 4, track, data + U(bone) * info.frames * 40);
        }
        // Frames sample independently into preallocated, disjoint records (allocation finished above),
        // so parallel output is byte-identical to a serial pass.
        parallel_for_budgeted(info.frames, nullptr, 0, [&](std::size_t frame) {
            const double time = double(frame) / info.fps;
            const auto pose =
                info.delta ? sample_animation_additive(*asset.animation, time,
                                                       sample_animation(*asset.base_animation, time, false), 1, false)
                           : sample_animation(*asset.animation, time, false);
            if (pose.local.size() != model.bones.size())
                bad("sampled animation skeleton differs from model");
            for (unsigned bone = 0; bone < model.bones.size(); ++bone)
            {
                const auto &t = pose.local[bone];
                quaternion(t.rotation);
                const U at = data + (U(bone) * info.frames + frame) * 40;
                vector(out, at, t.position);
                vector(out, at + 12, t.rotation);
                vector(out, at + 28, t.scale);
            }
        });
    }
    out.finish();
    ExportResult result;
    result.files.push_back({filename, std::move(out.bytes)});
    result.warnings.push_back(
        "RMAX v3 preserves native SourceXYZ bones/TRS, selected meshes/collections/material names, colors, three "
        "decoded UV slots and every influence. Material texture slots are empty because ModelPreview does not "
        "contain authoritative texture bindings.");
    if (asset.animation)
        result.warnings.push_back(
            "Animation exports sampled absolute local TRS at stored FPS; additive clips bake over the explicit "
            "selected base. Native game IK/controllers are not exported.");
    return result;
}
}
