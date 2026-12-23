// Original CAST v1 writer from public format declarations (DTZxPorter/CAST).
// https://github.com/dtzxporter/cast/blob/master/libraries/python/cast.py
// No stock RSX CAST writer or third-party serializer implementation is copied.
#include "formats/cast_export.hpp"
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
constexpr U limit = (std::numeric_limits<std::uint32_t>::max)(); // Cast node and property sizes are 32-bit fields
[[noreturn]] void bad(std::string_view s)
{
    throw Error("CAST export: " + std::string(s));
}
void integer(Bytes &b, U value, unsigned bytes)
{
    if (bytes > limit - b.size())
        bad("output exceeds the 32-bit Cast node size");
    for (unsigned i = 0; i < bytes; ++i)
        b.push_back(std::uint8_t(value >> (i * 8)));
}
void number(Bytes &b, float n)
{
    if (!std::isfinite(n))
        bad("nonfinite decoded value");
    integer(b, std::bit_cast<std::uint32_t>(n), 4);
}
void string(Bytes &b, std::string_view s)
{
    // Cast string values are NUL-terminated with no length field; only property names carry a 16-bit size.
    if (s.find('\0') != std::string_view::npos)
        bad("string value contains NUL");
    if (s.size() + 1 > limit - b.size())
        bad("output exceeds the 32-bit Cast node size");
    b.insert(b.end(), s.begin(), s.end());
    b.push_back(0);
}
struct Property
{
    std::string name;
    std::uint16_t type = 0;
    std::uint32_t count = 0;
    Bytes data;
};
struct Node
{
    std::uint32_t kind = 0;
    U hash = 0;
    std::vector<Property> properties;
    std::vector<Node> children;
};
struct Writer
{
    U next = 0x5253520000000001ull; // "RSR" prefix; hashes only need to be unique within one file
    Node node(std::uint32_t kind)
    {
        Node n;
        n.kind = kind;
        n.hash = next++;
        return n;
    }
};
void property(Node &n, std::string name, std::uint16_t type, std::uint32_t count, Bytes data)
{
    if (name.empty() || name.size() > 65535)
        bad("invalid property name");
    n.properties.push_back({std::move(name), type, count, std::move(data)});
}
void text(Node &n, std::string name, std::string_view value)
{
    Bytes b;
    string(b, value);
    property(n, std::move(name), 's', 1, std::move(b));
}
void value(Node &n, std::string name, U v, unsigned width = 4)
{
    Bytes b;
    integer(b, v, width);
    property(n, std::move(name), width == 1 ? 'b' : width == 2 ? 'h' : width == 8 ? 'l' : 'i', 1, std::move(b));
}
void vector(Node &n, std::string name, std::span<const float> values)
{
    Bytes b;
    for (auto f : values)
        number(b, f);
    property(n, std::move(name), std::uint16_t('v' << 8) | std::uint16_t('0' + values.size()), 1, std::move(b));
}
void real(Node &n, std::string name, float f)
{
    Bytes b;
    number(b, f);
    property(n, std::move(name), 'f', 1, std::move(b));
}
// Appends the node in place and backfills its size, so child payloads are copied once
// (not once per tree level). integer() bounds the whole buffer by the 32-bit size field.
void encode(const Node &n, Bytes &b)
{
    const auto start = b.size();
    integer(b, n.kind, 4);
    integer(b, 0, 4);
    integer(b, n.hash, 8);
    integer(b, n.properties.size(), 4);
    integer(b, n.children.size(), 4);
    for (const auto &p : n.properties)
    {
        integer(b, p.type, 2);
        integer(b, p.name.size(), 2);
        integer(b, p.count, 4);
        b.insert(b.end(), p.name.begin(), p.name.end());
        if (p.data.size() > limit - b.size())
            bad("property exceeds output budget");
        b.insert(b.end(), p.data.begin(), p.data.end());
    }
    for (const auto &child : n.children)
        encode(child, b);
    const auto size = U(b.size() - start);
    if (size > limit)
        bad("nodes exceed output budget");
    for (unsigned i = 0; i < 4; ++i)
        b[start + 4 + i] = std::uint8_t(size >> (8 * i));
}
// Encoded size of a node tree, used to size the output buffer once.
U encoded_size(const Node &n)
{
    U total = 24;
    for (const auto &p : n.properties)
        total += 8 + p.name.size() + p.data.size();
    for (const auto &child : n.children)
        total += encoded_size(child);
    return total;
}
void quaternion(std::span<const float> q)
{
    double length = 0;
    for (auto f : q)
    {
        if (!std::isfinite(f))
            bad("invalid quaternion");
        length += double(f) * f;
    }
    if (std::abs(length - 1) > 1e-3)
        bad("decoded quaternion is not normalized");
}
Node skeleton(Writer &writer, const ModelPreview &model)
{
    auto skel = writer.node(0x6c656b73);
    std::vector<unsigned> state(model.bones.size());
    std::set<std::string> names;
    // Iterative parent walk: deep chains cannot exhaust the stack. 1 = on the current walk, 2 = verified.
    std::vector<unsigned> walk;
    const auto check = [&](unsigned first) {
        walk.clear();
        for (unsigned i = first; state[i] != 2;)
        {
            if (state[i] == 1)
                bad("cyclic bone hierarchy");
            state[i] = 1;
            walk.push_back(i);
            const auto parent = model.bones[i].parent;
            if (parent < -1 || parent >= int(model.bones.size()))
                bad("invalid bone parent");
            if (parent < 0)
                break;
            i = unsigned(parent);
        }
        for (auto i : walk)
            state[i] = 2;
    };
    for (unsigned i = 0; i < model.bones.size(); ++i)
    {
        check(i);
        const auto &b = model.bones[i];
        if (b.name.empty() || !names.insert(lower(b.name)).second)
            bad("missing or ambiguous bone name");
        quaternion(b.rotation);
        auto node = writer.node(0x656e6f62);
        text(node, "n", b.name);
        value(node, "p", std::uint32_t(b.parent));
        vector(node, "lp", b.position);
        vector(node, "lr", b.rotation);
        vector(node, "s", b.scale);
        skel.children.push_back(std::move(node));
    }
    return skel;
}
Node model_node(Writer &writer, const ModelPreview &model, BlenderTransferOptions options,
                const std::optional<std::map<unsigned, unsigned>> &bodies)
{
    auto out = writer.node(0x6c646f6d);
    text(out, "n", model.name);
    out.children.push_back(skeleton(writer, model));
    std::vector<U> materials;
    for (const auto &m : model.materials)
    {
        auto node = writer.node(0x6c74616d);
        text(node, "n", m.name);
        text(node, "t", "pbr");
        materials.push_back(node.hash);
        out.children.push_back(std::move(node));
    }
    if (options.skin >= std::max<std::size_t>(1, model.skin_families.size()))
        bad("selected skin is outside source families");
    struct MeshJob
    {
        std::size_t ordinal = 0, slot = 0;
        unsigned influences = 0;
        U hash = 0;
    };
    std::vector<MeshJob> jobs;
    bool selected = false;
    U aggregate_bytes = 0;
    // Serial pass: selection, extents, materials, size bounds and node hashes in submesh order.
    for (std::size_t ordinal = 0; ordinal < model.submeshes.size(); ++ordinal)
    {
        const auto &mesh = model.submeshes[ordinal];
        if (mesh.lod != options.lod)
            continue;
        if (bodies)
        {
            const auto body = bodies->find(mesh.bodypart);
            if (mesh.bodymodel != (body != bodies->end() ? body->second : 0u))
                continue;
        }
        selected = true;
        if (mesh.first_vertex > model.vertices.size() ||
            mesh.vertex_count > model.vertices.size() - mesh.first_vertex ||
            mesh.first_index > model.indices.size() || mesh.index_count > model.indices.size() - mesh.first_index ||
            mesh.index_count % 3)
            bad("submesh extent is invalid");
        std::size_t slot = mesh.material_slot;
        if (!model.skin_families.empty())
        {
            if (slot >= model.skin_families[options.skin].size())
                bad("material outside skin family");
            slot = model.skin_families[options.skin][slot];
        }
        if (slot >= materials.size())
            bad("mesh has no declared material");
        unsigned influence_count = 0;
        for (unsigned i = 0; i < mesh.vertex_count; ++i)
            influence_count =
                std::max(influence_count, unsigned(model.vertices[mesh.first_vertex + i].influences.size()));
        if (influence_count > 255)
            bad("CAST supports at most 255 influences per vertex");
        const U expected = U(mesh.vertex_count) * (52 + U(influence_count) * 8) + U(mesh.index_count) * 4;
        if (expected > limit - aggregate_bytes)
            bad("mesh buffers exceed the 32-bit Cast node size");
        aggregate_bytes += expected;
        jobs.push_back({ordinal, slot, influence_count, writer.next++});
    }
    // Meshes encode independently and are appended in submesh order: output equals a serial pass.
    std::vector<Node> meshes(jobs.size());
    parallel_for_budgeted(jobs.size(), nullptr, 0, [&](std::size_t job_index) {
        const auto &job = jobs[job_index];
        const auto &mesh = model.submeshes[job.ordinal];
        const auto influence_count = job.influences;
        auto &node = meshes[job_index];
        node.kind = 0x6873656d;
        node.hash = job.hash;
        text(node, "n",
             "body" + std::to_string(mesh.bodypart) + "_model" + std::to_string(mesh.bodymodel) + "_mesh" +
                 std::to_string(job.ordinal));
        text(node, "sm", "linear");
        value(node, "m", materials[job.slot], 8);
        value(node, "ul", 3, 1);
        value(node, "cl", 1, 1);
        value(node, "mi", influence_count, 1);
        Bytes positions, normals, uv0, uv1, uv2, colors, bones, weights, faces;
        const std::size_t vertices = mesh.vertex_count, weighted = vertices * influence_count;
        positions.reserve(vertices * 12);
        normals.reserve(vertices * 12);
        uv0.reserve(vertices * 8);
        uv1.reserve(vertices * 8);
        uv2.reserve(vertices * 8);
        colors.reserve(vertices * 4);
        bones.reserve(weighted * 4);
        weights.reserve(weighted * 4);
        faces.reserve(std::size_t(mesh.index_count) * 4);
        for (unsigned i = 0; i < mesh.vertex_count; ++i)
        {
            const auto &v = model.vertices[mesh.first_vertex + i];
            for (auto n : v.position)
                number(positions, n);
            for (auto n : v.normal)
                number(normals, n);
            for (auto n : v.uv)
                number(uv0, n);
            for (auto n : v.uv2)
                number(uv1, n);
            for (auto n : v.uv3)
                number(uv2, n);
            integer(colors, v.color, 4);
            double total = 0;
            for (unsigned j = 0; j < influence_count; ++j)
            {
                if (j < v.influences.size())
                {
                    const auto &influence = v.influences[j];
                    if (influence.bone >= model.bones.size() || !std::isfinite(influence.weight) ||
                        influence.weight < 0)
                        bad("invalid vertex influence");
                    integer(bones, influence.bone, 4);
                    number(weights, influence.weight);
                    total += influence.weight;
                }
                else
                {
                    integer(bones, 0, 4);
                    number(weights, 0);
                }
            }
            if (total != 0 && std::abs(total - 1) > 1e-3)
                bad("vertex influences are not normalized");
        }
        for (unsigned i = 0; i < mesh.index_count; ++i)
        {
            const auto index = model.indices[mesh.first_index + i];
            if (index < mesh.first_vertex || index - mesh.first_vertex >= mesh.vertex_count)
                bad("mesh index exceeds declared vertex range");
            integer(faces, index - mesh.first_vertex, 4);
        }
        property(node, "vp", 0x7633, mesh.vertex_count, std::move(positions));
        property(node, "vn", 0x7633, mesh.vertex_count, std::move(normals));
        property(node, "u0", 0x7632, mesh.vertex_count, std::move(uv0));
        property(node, "u1", 0x7632, mesh.vertex_count, std::move(uv1));
        property(node, "u2", 0x7632, mesh.vertex_count, std::move(uv2));
        property(node, "c0", 'i', mesh.vertex_count, std::move(colors));
        property(node, "wb", 'i', mesh.vertex_count * influence_count, std::move(bones));
        property(node, "wv", 'f', mesh.vertex_count * influence_count, std::move(weights));
        property(node, "f", 'i', mesh.index_count, std::move(faces));
    });
    for (auto &mesh : meshes)
        out.children.push_back(std::move(mesh));
    if (!model.submeshes.empty() && !selected)
        bad("selected LOD has no meshes");
    return out;
}
Node animation_node(Writer &writer, const BlenderTransferAsset &asset)
{
    const auto &info = animation_info(*asset.animation);
    const auto &model = *asset.model;
    if (!info.frames || !std::isfinite(info.fps) || info.fps <= 0 || U(info.frames) * model.bones.size() > limit / 96)
        bad("animation exceeds bounded frame/pose profile");
    if (info.delta && !asset.base_animation)
        bad("additive animation requires an explicit base clip");
    auto out = writer.node(0x6d696e61);
    text(out, "n", asset.name.empty() ? info.name : asset.name);
    real(out, "fr", info.fps);
    value(out, "lo", info.looping ? 1 : 0, 1);
    out.children.push_back(skeleton(writer, model));
    struct Tracks
    {
        Bytes rotation;
        std::array<Bytes, 6> scalar;
    };
    // Frames sample independently: each worker writes its frame's values at fixed offsets, so the
    // encoded curves are identical to a serial pass regardless of completion order.
    std::vector<Tracks> tracks(model.bones.size());
    for (auto &track : tracks)
    {
        track.rotation.resize(std::size_t(info.frames) * 16);
        for (auto &scalar : track.scalar)
            scalar.resize(std::size_t(info.frames) * 4);
    }
    const auto store = [](Bytes &b, std::size_t at, float n) {
        if (!std::isfinite(n))
            bad("nonfinite decoded value");
        const auto bits = std::bit_cast<std::uint32_t>(n);
        for (unsigned i = 0; i < 4; ++i)
            b[at + i] = std::uint8_t(bits >> (i * 8));
    };
    parallel_for_budgeted(info.frames, nullptr, 0, [&](std::size_t frame) {
        const auto seconds = double(frame) / info.fps;
        auto pose = info.delta
                        ? sample_animation_additive(*asset.animation, seconds,
                                                    sample_animation(*asset.base_animation, seconds, false), 1, false)
                        : sample_animation(*asset.animation, seconds, false);
        if (pose.local.size() != model.bones.size())
            bad("animation targets a different skeleton");
        for (std::size_t i = 0; i < pose.local.size(); ++i)
        {
            const auto &transform = pose.local[i];
            quaternion(transform.rotation);
            for (unsigned k = 0; k < 4; ++k)
                store(tracks[i].rotation, frame * 16 + k * 4, transform.rotation[k]);
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                store(tracks[i].scalar[axis], frame * 4, transform.position[axis]);
                store(tracks[i].scalar[axis + 3], frame * 4, transform.scale[axis]);
            }
        }
    });
    Bytes keys;
    for (unsigned i = 0; i < info.frames; ++i)
        integer(keys, i, 4);
    constexpr const char *channels[] = {"rq", "tx", "ty", "tz", "sx", "sy", "sz"};
    for (std::size_t bone = 0; bone < model.bones.size(); ++bone)
        for (unsigned channel = 0; channel < 7; ++channel)
        {
            auto curve = writer.node(0x76727563);
            text(curve, "nn", model.bones[bone].name);
            text(curve, "kp", channels[channel]);
            text(curve, "m", "absolute");
            property(curve, "kb", 'i', info.frames, keys);
            property(curve, "kv", channel ? std::uint16_t('f') : 0x7634, info.frames,
                     channel ? std::move(tracks[bone].scalar[channel - 1]) : std::move(tracks[bone].rotation));
            out.children.push_back(std::move(curve));
        }
    return out;
}
}
ExportResult export_blender_cast(const BlenderTransferAsset &asset, BlenderTransferOptions options)
{
    if (!asset.model)
        bad("missing decoded model");
    const auto &model = *asset.model;
    if (model.bones.size() > 65535)
        bad("asset exceeds the 16-bit Cast bone index range");
    Writer writer;
    auto root = writer.node(0x746f6f72);
    root.children.push_back(asset.animation ? animation_node(writer, asset)
                                            : model_node(writer, model, options, asset.bodies));
    const auto total = encoded_size(root);
    if (total > limit - 16)
        bad("file exceeds the 32-bit Cast size");
    Bytes output;
    output.reserve(std::size_t(16 + total));
    integer(output, 0x74736163, 4);
    integer(output, 1, 4);
    integer(output, 1, 4);
    integer(output, 0, 4);
    encode(root, output);
    auto stem = path_text(path_utf8(asset.name.empty() ? model.name : asset.name).stem());
    if (stem.empty() || stem == "." || stem == "..")
        stem = "asset";
    ExportResult result;
    result.files.push_back({path_text(checked_relative(stem + ".cast")), std::move(output)});
    result.warnings.push_back(
        "CAST retains decoded SourceXYZ local skeleton/geometry, all influences, normals/colors and three decoded "
        "UV slots. Selected LOD includes all body models; material names are retained, native game shaders are not "
        "converted.");
    if (asset.animation)
        result.warnings.push_back(
            "Stored FPS and sampled absolute local quaternion/translation/scale curves are retained; additive clips "
            "bake over the explicit selected base. Native IK/procedural game controllers are not exported.");
    return result;
}
}
