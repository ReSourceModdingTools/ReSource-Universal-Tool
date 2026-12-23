// Original bounded readers from declarative ReSource phyfile/BVH schemas.
// Binary-format research credit: r-ex/rexx, rika and Valve IVP disk declarations.
// No unchanged stock collision decoder/exporter implementation is incorporated.
#include "formats/collision.hpp"
#include <bit>
#include <cmath>
#include <set>
#include <sstream>
#include <iomanip>
#include <functional>
namespace rsr
{
namespace
{
using U = std::uint64_t;
[[noreturn]] void bad(std::string_view reason)
{
    throw Error("collision: " + std::string(reason));
}
std::int32_t signed32(View v, U at)
{
    return std::bit_cast<std::int32_t>(v.u32(at));
}
float real(View v, U at)
{
    auto n = std::bit_cast<float>(v.u32(at));
    if (!std::isfinite(n) || std::abs(n) > 1e10f)
        bad("nonfinite or excessive coordinate");
    return n;
}
PreviewVec3 point(View v, U at)
{
    return {real(v, at), real(v, at + 4), real(v, at + 8)};
}
U relative(View v, U base, std::int64_t offset, U width = 0)
{
    // Negate in unsigned arithmetic so INT64_MIN cannot overflow.
    const U magnitude = offset < 0 ? U(0) - U(offset) : U(offset);
    if (offset < 0 && magnitude > base)
        bad("relative offset precedes buffer");
    const U at = offset < 0 ? base - magnitude : base + magnitude;
    if (at < base && offset >= 0)
        bad("relative offset overflow");
    v.require(at, width);
    return at;
}
void tri(CollisionMesh &out, PreviewVec3 a, PreviewVec3 b, PreviewVec3 c, unsigned contents, unsigned solid)
{
    out.triangles.push_back({a, b, c, contents, solid});
}
PreviewVec3 normal(const CollisionTriangle &t)
{
    PreviewVec3 n{(t.b[1] - t.a[1]) * (t.c[2] - t.a[2]) - (t.b[2] - t.a[2]) * (t.c[1] - t.a[1]),
                  (t.b[2] - t.a[2]) * (t.c[0] - t.a[0]) - (t.b[0] - t.a[0]) * (t.c[2] - t.a[2]),
                  (t.b[0] - t.a[0]) * (t.c[1] - t.a[1]) - (t.b[1] - t.a[1]) * (t.c[0] - t.a[0])};
    const auto length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (length > 1e-20f)
        for (auto &c : n)
            c /= length;
    return n;
}
CollisionMesh respawn_phy(View v)
{
    v.require(0, 52);
    if (v.u32(0) != 20 || v.u32(4) != 1)
        bad("unsupported Respawn PHY header");
    CollisionMesh out;
    out.profile = "Respawn PHY20 hulls";
    const U groups = v.u32(8), ptr = 20;
    const U groupsAt = relative(v, ptr, std::bit_cast<std::int64_t>(v.u64(ptr)), groups * 144);
    const auto property = v.u32(16);
    if (property)
    {
        v.require(property, 1);
        (void)v.cstring(property, static_cast<std::size_t>(v.size() - property));
    }
    unsigned solidNumber = 0;
    for (U g = 0; g < groups; ++g)
    {
        const auto at = groupsAt + g * 144, count = v.u64(at + 8);
        if (count > v.size() / 64)
            bad("PHY hull count exceeds the file");
        const auto solids = relative(v, ptr, std::bit_cast<std::int64_t>(v.u64(at)), count * 64);
        for (U i = 0; i < count; ++i, ++solidNumber)
        {
            const U s = solids + i * 64, nv = v.u64(s + 24), nf = v.u64(s + 40), ne = v.u64(s + 56);
            // Face vertex indices are u8 with 255 as terminator, so a hull holds at most 255 vertices.
            if (nv > 255 || !nv || nf > v.size() / 32 || ne > v.size() / 2)
                bad("invalid PHY hull counts");
            const auto verts = relative(v, ptr, std::bit_cast<std::int64_t>(v.u64(s + 16)), nv * 12),
                       faces = relative(v, ptr, std::bit_cast<std::int64_t>(v.u64(s + 32)), nf * 32);
            if (ne)
                (void)relative(v, ptr, std::bit_cast<std::int64_t>(v.u64(s + 48)), ne * 2);
            std::vector<unsigned> indices;
            indices.reserve(32);
            for (U face = 0; face < nf; ++face)
            {
                indices.clear();
                for (unsigned n = 0; n < 32; ++n)
                {
                    const auto index = v.u8(faces + face * 32 + n);
                    if (index == 255)
                        break;
                    if (index >= nv)
                        bad("PHY face index exceeds hull vertices");
                    indices.push_back(index);
                }
                if (indices.size() < 3)
                    bad("PHY hull face has fewer than three vertices");
                const auto a = point(v, verts + indices[0] * 12);
                for (std::size_t n = 1; n + 1 < indices.size(); ++n)
                    tri(out, a, point(v, verts + indices[n] * 12), point(v, verts + indices[n + 1] * 12), 0,
                        solidNumber);
            }
        }
    }
    if (out.triangles.empty())
        bad("PHY has no polygon hull geometry");
    return out;
}
CollisionMesh valve_phy(View v)
{
    v.require(0, 16);
    if (v.u32(0) != 16 || v.u32(4) != 0)
        bad("unsupported Valve PHY header");
    const auto solids = v.u32(8);
    if (!solids)
        bad("invalid Valve PHY solid count");
    CollisionMesh out;
    out.profile = "Valve VPHY/IVPS compact ledges (stored IVP coordinates)";
    U surface = 16;
    for (unsigned solid = 0; solid < solids; ++solid)
    {
        v.require(surface, 32);
        const auto size = v.u32(surface), id = v.u32(surface + 4);
        if (size < 76 || (id != 0x59485056 && id != 0x53505649) || v.u16(surface + 8) != 0x100 ||
            v.u16(surface + 10) != 0)
            bad("unsupported Valve compact surface profile");
        v.require(surface, U(size) + 4);
        const auto legacy = surface + 32;
        const U legacyBytes = v.u32(legacy + 28) >> 8;
        if (legacyBytes < 48 || legacyBytes > size - 28)
            bad("Valve legacy surface extent is invalid");
        const auto limit = legacy + legacyBytes;
        auto span = [&](U at, U n) {
            if (at < legacy || at > limit || n > limit - at)
                bad("Valve ledge reference leaves its declared surface");
            v.require(at, n);
        };
        const auto root = relative(v, legacy, signed32(v, legacy + 32), 28);
        std::set<U> active, ledges;
        std::function<void(U, unsigned)> node = [&](U at, unsigned depth) {
            if (depth > 128 || !active.insert(at).second)
                bad("Valve ledge tree cycle or excessive depth");
            span(at, 28);
            const auto right = signed32(v, at);
            if (right)
            {
                node(at + 28, depth + 1);
                node(relative(v, at, right, 28), depth + 1);
            }
            else
            {
                const auto offset = signed32(v, at + 4);
                if (!offset)
                    bad("Valve terminal node lacks a compact ledge");
                const auto ledge = relative(v, at, offset, 16);
                span(ledge, 16);
                if (!ledges.insert(ledge).second)
                    bad("Valve terminal ledge referenced more than once");
                const auto count = std::bit_cast<std::int16_t>(v.u16(ledge + 12));
                if (count <= 0)
                    bad("invalid Valve ledge triangle count");
                span(ledge + 16, U(count) * 16);
                const auto points = relative(v, ledge, signed32(v, ledge));
                for (int i = 0; i < count; ++i)
                {
                    const U triangle = ledge + 16 + U(i) * 16;
                    PreviewVec3 vertices[3];
                    for (unsigned n = 0; n < 3; ++n)
                    {
                        const auto index = v.u16(triangle + 4 + n * 4);
                        span(points + U(index) * 16, 16);
                        vertices[n] = point(v, points + U(index) * 16);
                    }
                    tri(out, vertices[0], vertices[1], vertices[2], (v.u32(triangle) >> 24) & 127, solid);
                }
            }
            active.erase(at);
        };
        node(root, 0);
        surface += U(size) + 4;
    }
    if (out.triangles.empty())
        bad("Valve PHY has no terminal ledge triangles");
    out.warnings.push_back("Valve IVP vertices retain their stored physics coordinates; model-unit/axis conversion "
                           "and per-solid bone placement require explicit native evidence before a model overlay "
                           "is asserted.");
    return out;
}
}
CollisionMesh decode_phy(std::span<const std::uint8_t> bytes)
{
    View v{bytes};
    v.require(0, 16);
    if (v.u32(4) == 1)
        return respawn_phy(v);
    return valve_phy(v);
}
CollisionMesh decode_bvh4(std::span<const std::uint8_t> bytes, unsigned version)
{
    if (version != 8 && version != 12)
        bad("BVH4 header profile must be explicitly v8 or v12");
    View v{bytes};
    v.require(0, 16);
    const U masks = v.u32(0), headers = v.u32(12), stride = version == 8 ? 32 : 40;
    if (!headers)
        bad("invalid BVH4 hull count");
    v.require(16, headers * stride);
    CollisionMesh out;
    out.profile = "Respawn BVH4 header v" + std::to_string(version);
    std::set<U> boundaries{U(bytes.size())};
    for (auto at : {0u, 4u, 8u})
        if (v.u32(at))
            boundaries.insert(v.u32(at));
    for (U h = 0; h < headers; ++h)
        for (auto at : {4u, 8u, 12u})
        {
            const U offset = v.u32(16 + h * stride + at);
            if (offset < 16 + headers * stride || offset >= v.size())
                bad("BVH4 section index leaves hull metadata");
            boundaries.insert(offset);
        }
    auto end = [&](U at) {
        auto found = boundaries.upper_bound(at);
        return found == boundaries.end() ? U(bytes.size()) : *found;
    };
    if (masks < 16 + headers * stride || masks >= v.size())
        bad("BVH4 content-mask table is absent");
    const U maskEnd = end(masks);
    for (unsigned hull = 0; hull < headers; ++hull)
    {
        const U h = 16 + U(hull) * stride, nodes = v.u32(h + 4), verts = v.u32(h + 8), leaves = v.u32(h + 12),
                nodeEnd = end(nodes), vertEnd = end(verts), leafEnd = end(leaves);
        const auto origin = point(v, h + (version == 8 ? 16 : 24));
        const float scaleValue = real(v, h + (version == 8 ? 28 : 36));
        if (scaleValue < 0)
            bad("negative BVH4 packed decode scale");
        auto mask = [&](unsigned index) {
            if (U(index) * 4 + 4 > maskEnd - masks)
                bad("BVH4 mask index exceeds table");
            return v.u32(masks + U(index) * 4);
        };
        auto bounded = [&](U at, U size, U begin, U limit) {
            if (at < begin || at > limit || size > limit - at)
                bad("BVH4 primitive leaves its declared section");
            v.require(at, size);
        };
        std::set<std::pair<unsigned, U>> active;
        // A tree visits each node once (4 child references each) and each grouped-leaf word once; shared
        // subtrees beyond that budget would multiply traversal work without bound.
        const U visitBudget = 1 + (nodeEnd - nodes) / 64 * 4 + (leafEnd - leaves) / 4;
        U visited = 0;
        auto vertex = [&](U index, bool packed, U start, U finish, const PreviewVec3 &decodeOrigin, float decodeScale) {
            const U size = packed ? 6 : 12;
            if (index > (UINT64_MAX - start) / size)
                bad("BVH4 vertex offset overflow");
            const auto at = start + index * size;
            bounded(at, size, start, finish);
            if (!packed)
                return point(v, at);
            PreviewVec3 outPoint;
            for (unsigned n = 0; n < 3; ++n)
            {
                // Packed words are signed Int16 bit patterns: origin + word * 65536 * scale (BVH v7 notes).
                const double coordinate =
                    decodeOrigin[n] + double(std::bit_cast<std::int16_t>(v.u16(at + n * 2))) * 65536. * decodeScale;
                if (!std::isfinite(coordinate) || std::abs(coordinate) > 1e10)
                    bad("invalid packed BVH4 coordinate");
                outPoint[n] = static_cast<float>(coordinate);
            }
            return outPoint;
        };
        auto polygons = [&](U at, bool quad, bool packed, U vertexStart, U vertexLimit, const PreviewVec3 &decodeOrigin,
                            float decodeScale, U limit) {
            bounded(at, 4, leaves, limit);
            const auto word = v.u32(at);
            const U count = ((word >> 12) & 15) + 1;
            U base = U(word >> 16) << 10;
            bounded(at + 4, count * 4, leaves, limit);
            for (U p = 0; p < count; ++p)
            {
                const auto encoded = v.u32(at + 4 + p * 4);
                const unsigned aBits = quad ? 10 : 11;
                const U a = encoded & ((1u << aBits) - 1), b = (encoded >> aBits) & 511,
                        c = (encoded >> (aBits + 9)) & 511;
                base += a;
                const auto va = vertex(base, packed, vertexStart, vertexLimit, decodeOrigin, decodeScale),
                           vb = vertex(base + 1 + b, packed, vertexStart, vertexLimit, decodeOrigin, decodeScale),
                           vc = vertex(base + 1 + c, packed, vertexStart, vertexLimit, decodeOrigin, decodeScale);
                tri(out, va, vb, vc, 0, hull);
                if (quad)
                {
                    PreviewVec3 fourth;
                    for (unsigned n = 0; n < 3; ++n)
                        fourth[n] = vb[n] + vc[n] - va[n];
                    tri(out, vb, fourth, vc, 0, hull);
                }
            }
            return U(4) + count * 4;
        };
        std::function<void(unsigned, U, unsigned, U, unsigned)> walk;
        walk = [&](unsigned type, U index, unsigned contents, U limit, unsigned depth) {
            if (depth > 128 || ++visited > visitBudget || !active.emplace(type, index).second)
                bad("BVH4 node/leaf cycle or excessive traversal");
            const auto first = out.triangles.size();
            if (type == 1)
            {
            }
            else if (type == 0)
            {
                if (index > (nodeEnd - nodes) / 64)
                    bad("BVH4 node index overflow");
                const U at = nodes + index * 64;
                bounded(at, 64, nodes, nodeEnd);
                const auto word0 = v.u32(at + 48), word1 = v.u32(at + 52), word2 = v.u32(at + 56),
                           word3 = v.u32(at + 60);
                const unsigned flags = mask(word0 & 255);
                const unsigned types[]{word2 & 15, (word2 >> 4) & 15, word3 & 15, (word3 >> 4) & 15};
                const U indices[]{word0 >> 8, word1 >> 8, word2 >> 8, word3 >> 8};
                for (unsigned n = 0; n < 4; ++n)
                    walk(types[n], indices[n], flags, leafEnd, depth + 1);
            }
            else
            {
                if (index > (leafEnd - leaves) / 4)
                    bad("BVH4 leaf index overflow");
                const auto at = leaves + index * 4;
                bounded(at, 4, leaves, limit);
                if (type == 3)
                {
                    const U count = v.u32(at);
                    bounded(at + 4, count * 4, leaves, limit);
                    U data = at + 4 + count * 4;
                    for (U i = 0; i < count; ++i)
                    {
                        const U description = at + 4 + i * 4, length = U(v.u16(description + 2)) * 4;
                        const auto childType = v.u8(description + 1);
                        if (!length || childType == 0)
                            bad("unsupported grouped BVH4 leaf node reference");
                        bounded(data, length, leaves, limit);
                        walk(childType, (data - leaves) / 4, mask(v.u8(description)), data + length, depth + 1);
                        data += length;
                    }
                }
                else if (type >= 4 && type <= 7)
                {
                    (void)polygons(at, type >= 6, (type & 1) != 0, verts, vertEnd, origin, scaleValue, limit);
                }
                else if (type == 8)
                {
                    bounded(at, 20, leaves, limit);
                    const U nv = v.u8(at), faces = v.u8(at + 1), triGroups = v.u8(at + 2), quadGroups = v.u8(at + 3),
                            vertexStart = at + 20;
                    if (!nv)
                        bad("BVH4 inline hull lacks vertices");
                    bounded(vertexStart, nv * 6 + faces * 3, leaves, limit);
                    const auto inlineOrigin = point(v, at + 4);
                    const auto inlineScale = real(v, at + 16);
                    if (inlineScale < 0)
                        bad("negative inline BVH scale");
                    U data = vertexStart + ((nv * 6 + faces * 3 + 3) & ~U(3));
                    for (U p = 0; p < triGroups + quadGroups; ++p)
                        data += polygons(data, p >= triGroups, true, vertexStart, vertexStart + nv * 6, inlineOrigin,
                                         inlineScale, limit);
                }
                else
                    bad("unsupported native BVH4 child type " + std::to_string(type));
            }
            if (type != 0 && type != 3)
                for (auto n = first; n < out.triangles.size(); ++n)
                    out.triangles[n].contents = contents;
            active.erase({type, index});
        };
        walk(0, 0, 0, leafEnd, 0);
    }
    if (out.triangles.empty())
        bad("BVH4 contains no supported triangle/quad primitives");
    return out;
}
namespace
{
struct ModelStudio
{
    U header{}, end{}; // the studio header and the end of the page that holds it
};
U model_pointer(const Package &package, U field, U size)
{
    const auto v = package.view();
    const U page = v.u32(field), offset = v.u32(field + 4);
    if (page >= package.segments.size())
        bad("model collision PagePtr is absent");
    const auto &segment = package.segments[page];
    if (offset > segment.size || size > segment.size - offset)
        bad("model collision PagePtr crosses page");
    return segment.file_offset + offset;
}
ModelStudio model_studio(const Package &package, const Asset &asset)
{
    if (package.format != "rpak" || asset.type != "mdl_" || asset.version != 10 || asset.header.size != 120 ||
        asset.index >= package.assets.size() || package.assets[asset.index].guid != asset.guid)
        bad("model collision requires an owned S3 mdl_ v10/header120");
    const auto studio = model_pointer(package, asset.header.offset, 536);
    const auto &segment = package.segments[package.view().u32(asset.header.offset)];
    return {studio, segment.file_offset + segment.size};
}
} // namespace
std::span<const std::uint8_t> model_collision_block(const Package &package, const Asset &asset)
{
    const auto v = package.view();
    const auto [studio, end] = model_studio(package, asset);
    const U bvh = v.u32(studio + 532);
    if (!bvh)
        return {};
    if (bvh >= end - studio)
        bad("model BVH4 block leaves its page");
    return v.slice(studio + bvh, end - studio - bvh).bytes;
}
CollisionMesh model_collision(const Package &package, const Asset &asset)
{
    // Traces against a placed model use the BVH4 block its studio header points at; the PHY payload is the
    // fallback. A model with neither has no collision, which is an empty mesh and not a read failure.
    if (const auto block = model_collision_block(package, asset); !block.empty())
        return decode_bvh4(block, 8);
    const auto v = package.view();
    const auto studio = model_studio(package, asset).header;
    const U bytes = v.u32(studio + 476);
    if (!bytes)
    {
        CollisionMesh none;
        none.profile = "no collision";
        return none;
    }
    // PagePtr validation bounds the payload to its owning page; no separate size cap is needed.
    const auto at = model_pointer(package, asset.header.offset + 32, bytes);
    return decode_phy(v.slice(at, bytes).bytes);
}
ModelPreview collision_preview(const CollisionMesh &mesh, std::string_view name)
{
    if (mesh.triangles.empty())
        bad("collision preview has no bounded triangles");
    ModelPreview out;
    out.name = std::string(name);
    out.materials.push_back({"Collision geometry (native hull faces)", 0});
    out.vertices.reserve(mesh.triangles.size() * 3);
    out.indices.reserve(mesh.triangles.size() * 3);
    bool bounds = false;
    for (const auto &t : mesh.triangles)
    {
        const auto n = normal(t);
        for (const auto &point : {t.a, t.b, t.c})
        {
            PreviewVertex vertex;
            vertex.position = point;
            vertex.normal = n;
            out.indices.push_back(static_cast<unsigned>(out.vertices.size()));
            out.vertices.push_back(vertex);
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                if (!bounds)
                    out.bounds_min[axis] = out.bounds_max[axis] = point[axis];
                else
                {
                    out.bounds_min[axis] = std::min(out.bounds_min[axis], point[axis]);
                    out.bounds_max[axis] = std::max(out.bounds_max[axis], point[axis]);
                }
            }
            bounds = true;
        }
    }
    PreviewSubmesh sub;
    sub.vertex_count = static_cast<unsigned>(out.vertices.size());
    sub.index_count = static_cast<unsigned>(out.indices.size());
    out.submeshes.push_back(sub);
    out.warnings = mesh.warnings;
    return out;
}
ExportResult export_collision(const CollisionMesh &mesh, std::string_view name, std::string_view requested)
{
    if (mesh.triangles.empty())
        bad("collision export has no bounded triangles");
    auto format = lower(std::string(requested));
    const auto path = checked_relative(std::string(name) + "." + format);
    Bytes bytes;
    if (format == "obj")
    {
        std::ostringstream text;
        text.imbue(std::locale::classic());
        text << std::setprecision(9) << "# Original ReSource collision export\n";
        for (const auto &t : mesh.triangles)
            for (const auto &v : {t.a, t.b, t.c})
                text << "v " << v[0] << ' ' << v[1] << ' ' << v[2] << '\n';
        for (std::size_t i = 0; i < mesh.triangles.size(); ++i)
            text << "f " << i * 3 + 1 << ' ' << i * 3 + 2 << ' ' << i * 3 + 3 << '\n';
        const auto data = text.str();
        bytes.assign(data.begin(), data.end());
    }
    else if (format == "stl")
    {
        bytes.resize(84 + mesh.triangles.size() * 50);
        const std::string caption = "ReSource native collision hulls";
        std::copy(caption.begin(), caption.end(), bytes.begin());
        auto put = [&](std::size_t at, std::uint32_t word) {
            for (unsigned n = 0; n < 4; ++n)
                bytes[at + n] = static_cast<std::uint8_t>(word >> (n * 8));
        };
        put(80, static_cast<unsigned>(mesh.triangles.size()));
        for (std::size_t i = 0; i < mesh.triangles.size(); ++i)
        {
            const auto &t = mesh.triangles[i];
            auto at = 84 + i * 50;
            for (const auto &p : {normal(t), t.a, t.b, t.c})
                for (auto value : p)
                {
                    put(at, std::bit_cast<std::uint32_t>(value));
                    at += 4;
                }
        }
    }
    else
        bad("collision export format must be OBJ or STL");
    return {{{path_text(path), std::move(bytes)}}, mesh.warnings};
}
}
