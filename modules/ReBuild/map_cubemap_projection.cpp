#include "formats/map_cubemap_projection.hpp"
#include "formats/map_material_audit.hpp"
#include "foundation/model_material_indexed.hpp"
#include "modules/ReBuild/map_world_view.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <numbers>
#include <optional>

namespace rsr::map
{
namespace
{
constexpr const char *cubemap_class = "env_cubemap";

// ---- Boxes --------------------------------------------------------------------------------------------------------
std::optional<Vec3> vector_value(const std::string &text)
{
    double v[3];
    const char *at = text.data(), *end = at + text.size();
    const auto space = [&] {
        while (at != end && (*at == ' ' || *at == '\t'))
            ++at;
    };
    for (double &x : v)
    {
        space();
        const auto read = std::from_chars(at, end, x);
        if (read.ec != std::errc{} || !std::isfinite(x))
            return std::nullopt;
        at = read.ptr;
    }
    space();
    if (at != end)
        return std::nullopt;
    return Vec3{v[0], v[1], v[2]};
}
bool switched_on(const std::string &text)
{
    double v = 0;
    const auto read = std::from_chars(text.data(), text.data() + text.size(), v);
    return read.ec == std::errc{} && v != 0;
}
std::string number(double v)
{
    return std::to_string(std::llround(v));
}
// Entity axes for Source pitch, yaw, roll.
std::array<Vec3, 3> angle_axes(Vec3 angles)
{
    const double k = std::numbers::pi / 180, cp = cos(angles.x * k), sp = sin(angles.x * k), cy = cos(angles.y * k),
                 sy = sin(angles.y * k), cr = cos(angles.z * k), sr = sin(angles.z * k);
    return {Vec3{cp * cy, cp * sy, -sp}, Vec3{sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, sr * cp},
            Vec3{cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp}};
}
// Surfaces the player sees: drawn faces of every brush and drawn terrain triangles. Tool surfaces (sky, triggers,
// clips) and decals are not room walls.
MapWorldPick room_surfaces(const Document &document)
{
    std::vector<std::array<float, 9>> triangles;
    const auto add = [&](const Vec3 &a, const Vec3 &b, const Vec3 &c) {
        triangles.push_back({float(a.x), float(a.y), float(a.z), float(b.x), float(b.y), float(b.z), float(c.x),
                             float(c.y), float(c.z)});
    };
    std::map<std::string, bool> editor_only;
    const auto drawn = [&](const std::string &material) {
        const auto [row, added] = editor_only.try_emplace(material);
        if (added)
            row->second = world_material_editor_only(material);
        return !row->second;
    };
    for (const auto &entity : document.entities)
        for (const auto &brush : entity.brushes)
        {
            std::vector<FacePolygon> faces;
            std::string error;
            if (!polygons(brush, faces, error))
                continue; // the compile reports a broken brush
            for (const auto &face : faces)
                if (face.face_index < brush.faces.size() && drawn(brush.faces[face.face_index].material))
                    for (std::size_t k = 1; k + 1 < face.vertices.size(); ++k)
                        add(face.vertices[0], face.vertices[k], face.vertices[k + 1]);
        }
    for (const auto &mesh : document.terrains)
        if (mesh.kind != TerrainMeshKind::Decal)
            for (const auto &triangle : mesh.triangles)
            {
                if (triangle.material < mesh.materials.size() && !drawn(mesh.materials[triangle.material]))
                    continue;
                if (std::any_of(std::begin(triangle.indices), std::end(triangle.indices),
                                [&](auto i) { return i >= mesh.vertices.size(); }))
                    continue;
                const auto at = [&](int i) {
                    const auto &p = mesh.vertices[triangle.indices[i]].position;
                    return Vec3{p.x, p.y, p.z};
                };
                add(at(0), at(1), at(2));
            }
    return MapWorldPick(std::move(triangles));
}
// Box of the room around a point. Rays spread evenly over the sphere; each surface they meet counts by the angle it
// fills as seen from the point. The box turns with the walls (yaw), and each side sits at the median distance of the
// surfaces facing it, so furniture, pillars and doorways that fill less than half a side do not move it.
bool fit_room(const MapWorldPick &room, Vec3 origin, CubemapProjection &out, std::string &problem)
{
    constexpr int rays = 4096; // sampling density only: 1 ray per 0.003 sr, about 3 degrees apart
    struct Hit
    {
        Vec3 offset, normal;
    };
    std::vector<Hit> hits;
    std::vector<Vec3> open;
    double turn_x = 0, turn_y = 0;
    for (int i = 0; i < rays; ++i)
    {
        const double z = 1 - (2. * i + 1) / rays, r = sqrt(1 - z * z), a = i * std::numbers::pi * (3 - sqrt(5.));
        const Vec3 direction{r * cos(a), r * sin(a), z};
        const auto hit = room.ray({origin.x, origin.y, origin.z}, {direction.x, direction.y, direction.z});
        if (!hit)
        {
            open.push_back(direction);
            continue;
        }
        Vec3 normal = normalized({hit->normal[0], hit->normal[1], hit->normal[2]});
        if (!std::isfinite(dot(normal, normal)))
            continue;
        if (dot(normal, direction) > 0)
            normal = normal * -1.;
        hits.push_back({direction * hit->distance, normal});
        // Walls 90 degrees apart agree at 4 times their angle; floors and ceilings weigh nothing.
        const double flat = normal.x * normal.x + normal.y * normal.y, angle = 4 * atan2(normal.y, normal.x);
        turn_x += flat * cos(angle);
        turn_y += flat * sin(angle);
    }
    const double yaw = turn_x == 0 && turn_y == 0 ? 0 : atan2(turn_y, turn_x) / 4;
    out.axes = {Vec3{cos(yaw), sin(yaw), 0}, Vec3{-sin(yaw), cos(yaw), 0}, Vec3{0, 0, 1}};
    const auto side_of = [&](Vec3 v) {
        int best = 0;
        double most = -1;
        for (int axis = 0; axis < 3; ++axis)
        {
            const double d = dot(v, out.axes[axis]);
            if (std::abs(d) > most)
            {
                most = std::abs(d);
                best = axis * 2 + (d > 0);
            }
        }
        return best;
    };
    std::array<std::vector<double>, 6> distances;
    std::array<std::size_t, 6> closed{}, escaped{};
    for (const auto &hit : hits)
    {
        const int side = side_of(hit.normal * -1.);
        distances[side].push_back(dot(hit.offset, out.axes[side / 2]) * (side & 1 ? 1 : -1));
        ++closed[side_of(hit.offset)];
    }
    for (const auto &direction : open)
        ++escaped[side_of(direction)];
    static constexpr const char *names[6]{"back", "front", "right", "left", "bottom", "top"};
    std::array<double, 6> reach{};
    std::string missing;
    for (int side = 0; side < 6; ++side)
    {
        auto &d = distances[side];
        if (!d.empty())
        {
            const auto middle = d.begin() + std::ptrdiff_t(d.size() / 2);
            std::nth_element(d.begin(), middle, d.end());
            reach[side] = *middle;
        }
        if (d.empty() || escaped[side] > closed[side] || !(reach[side] > 0))
            missing += (missing.empty() ? "" : ", ") + std::string(names[side]);
    }
    if (!missing.empty())
    {
        problem = "the room around it is open or has no wall on these sides: " + missing +
                  ". Set mins and maxs by hand, or move it inside a closed room";
        return false;
    }
    const auto middle = [&](int axis) { return (reach[axis * 2 + 1] - reach[axis * 2]) / 2; };
    const auto half = [&](int axis) { return (reach[axis * 2 + 1] + reach[axis * 2]) / 2; };
    out.center = origin + out.axes[0] * middle(0) + out.axes[1] * middle(1) + out.axes[2] * middle(2);
    out.half = {half(0), half(1), half(2)};
    out.origin = origin;
    out.enabled = true;
    return true;
}
bool authored_box(const Entity &entity)
{
    return !entity.property("mins").empty() || !entity.property("maxs").empty();
}
bool authored_projection(const Entity &entity)
{
    return entity.property("classname") == cubemap_class &&
           (authored_box(entity) || switched_on(entity.property(cubemap_projection_fit_key)));
}

// ---- Shader program ------------------------------------------------------------------------------------------------
using Words = std::vector<std::uint32_t>;
constexpr std::uint32_t four(char a, char b, char c, char d)
{
    return std::uint32_t(std::uint8_t(a)) | std::uint32_t(std::uint8_t(b)) << 8 | std::uint32_t(std::uint8_t(c)) << 16 |
           std::uint32_t(std::uint8_t(d)) << 24;
}
std::uint32_t word(std::span<const std::uint8_t> bytes, std::size_t at)
{
    std::uint32_t v;
    if (at > bytes.size() || bytes.size() - at < 4)
        throw Error("a shader field lies outside the shader");
    std::memcpy(&v, bytes.data() + at, 4);
    return v;
}
// d3d11TokenizedProgramFormat opcodes and operand types.
enum : unsigned
{
    op_add = 0,
    op_and = 1,
    op_div = 14,
    op_dp3 = 16,
    op_dp4 = 17,
    op_ftou = 28,
    op_lt = 49,
    op_mad = 50,
    op_min = 51,
    op_max = 52,
    op_custom = 53,
    op_mov = 54,
    op_movc = 55,
    op_mul = 56,
    op_nop = 58,
    op_resinfo = 61,
    op_round_even = 64,
    op_sample = 69,
    op_sample_level = 72,
    op_sample_bias = 74,
    op_dcl_resource = 88,
    op_dcl_constant_buffer = 89,
    op_dcl_temps = 104,
    op_dcl_global_flags = 106,
};
enum : unsigned
{
    type_temp = 0,
    type_input = 1,
    type_immediate = 4,
    type_immediate64 = 5,
    type_resource = 7,
    type_constant_buffer = 8,
    type_immediate_buffer = 9,
};
constexpr unsigned immediate_buffer_class = 3, texture_cube_array = 10;
constexpr std::uint32_t pixel_model_5 = 0x50; // program version word: pixel shader, 5.0
constexpr unsigned cubemap_slot = 40, camera_buffer = 2, position_semantic = 4;
bool is_declaration(unsigned op)
{
    return (op >= 88 && op <= 106) || (op >= 143 && op <= 162) || op == op_custom;
}
struct Instruction
{
    std::size_t at{}, size{};
    unsigned op{};
};
struct Operand
{
    std::size_t at{}, size{};
    std::uint32_t token{};
    bool modified{}, relative{};
    std::vector<std::uint32_t> index;
    unsigned type() const { return (token >> 12) & 0xff; }
    // Component the operand supplies for destination component c.
    unsigned component(unsigned c) const
    {
        if ((token & 3) != 2)
            return 0;
        const unsigned mode = (token >> 2) & 3;
        return mode == 1 ? (token >> (4 + 2 * c)) & 3 : mode == 2 ? (token >> 4) & 3 : c;
    }
    unsigned mask() const { return (token >> 4) & 15; }
};
Operand read_operand(const Words &w, std::size_t at, std::size_t end)
{
    const auto next = [&](std::size_t &i) {
        if (i >= end)
            throw Error("an operand runs past its instruction");
        return w[i++];
    };
    Operand o;
    o.at = at;
    std::size_t i = at;
    o.token = next(i);
    for (bool more = o.token >> 31; more;)
    {
        const auto extension = next(i);
        o.modified = o.modified || (extension & 63) == 1;
        more = extension >> 31;
    }
    if (o.type() == type_immediate || o.type() == type_immediate64)
        i += ((o.token & 3) == 2 ? 4 : 1) * (o.type() == type_immediate64 ? 2 : 1);
    else
        for (unsigned d = 0; d < ((o.token >> 20) & 3); ++d)
        {
            const unsigned kind = (o.token >> (22 + 3 * d)) & 7;
            if (kind > 4)
                throw Error("an operand uses an unknown index form");
            if (kind == 0 || kind == 3)
                o.index.push_back(next(i));
            else if (kind == 1 || kind == 4)
            {
                (void)next(i);
                o.index.push_back(next(i));
            }
            else
                o.index.push_back(0);
            if (kind >= 2)
            {
                o.relative = true;
                i += read_operand(w, i, end).size;
            }
        }
    if (i > end)
        throw Error("an operand runs past its instruction");
    o.size = i - at;
    return o;
}
std::vector<Instruction> read_program(const Words &w)
{
    std::vector<Instruction> out;
    for (std::size_t i = 2; i < w.size();)
    {
        Instruction n{i, (w[i] >> 24) & 127, w[i] & 0x7ff};
        if (n.op == op_custom)
        {
            if (i + 1 >= w.size())
                throw Error("a data block is cut off");
            n.size = w[i + 1];
            if (n.size < 2)
                throw Error("a data block has no valid size");
        }
        if (!n.size || n.size > w.size() - i)
            throw Error("an instruction has no valid size");
        out.push_back(n);
        i += n.size;
    }
    return out;
}
std::vector<Operand> read_operands(const Words &w, const Instruction &n)
{
    std::size_t i = n.at + 1;
    const auto end = n.at + n.size;
    for (bool more = w[n.at] >> 31; more; ++i)
    {
        if (i >= end)
            throw Error("an instruction runs past its size");
        more = w[i] >> 31;
    }
    std::vector<Operand> out;
    while (i < end)
    {
        out.push_back(read_operand(w, i, end));
        i += out.back().size;
    }
    return out;
}

// Writes instructions for the block in front of a cubemap read.
constexpr unsigned X = 1, Y = 2, Z = 4, W = 8, XYZ = 7, XYZW = 15;
constexpr unsigned swizzle(unsigned a, unsigned b, unsigned c, unsigned d)
{
    return a | b << 2 | c << 4 | d << 6;
}
constexpr unsigned same = swizzle(0, 1, 2, 3);
constexpr unsigned all(unsigned c)
{
    return swizzle(c, c, c, c);
}
constexpr unsigned negate = 1, absolute = 2;
struct Source
{
    Words words;
};
Source with_modifier(std::uint32_t token, unsigned modifier, std::initializer_list<std::uint32_t> rest)
{
    Source s{{modifier ? token | 1u << 31 : token}};
    if (modifier)
        s.words.push_back(1u | modifier << 6);
    s.words.insert(s.words.end(), rest);
    return s;
}
Source temp(unsigned r, unsigned swz = same, unsigned modifier = 0)
{
    return with_modifier(2u | 1u << 2 | swz << 4 | type_temp << 12 | 1u << 20, modifier, {r});
}
Source constant(float v)
{
    const auto bits = std::bit_cast<std::uint32_t>(v);
    return {{2u | 1u << 2 | same << 4 | type_immediate << 12, bits, bits, bits, bits}};
}
struct Writer
{
    Words words;
    std::vector<unsigned> ops;
    void operator()(unsigned op, unsigned r, unsigned mask, std::initializer_list<Source> sources)
    {
        const auto at = words.size();
        words.push_back(op);
        words.insert(words.end(), {2u | mask << 4 | type_temp << 12 | 1u << 20, r});
        for (const auto &s : sources)
            words.insert(words.end(), s.words.begin(), s.words.end());
        words[at] |= std::uint32_t(words.size() - at) << 24;
        ops.push_back(op);
    }
};
constexpr unsigned block_temps = 5, table_rows = 5;
// lump 0x2A holds whole units, so a surface can lie this far outside a box authored to the same walls.
constexpr float wall_margin = 1;
// Registers: r0 point (w: inside), r1 point in the box (w: table row), r2 ray, r3 the coordinate, r4 work.
Writer projection_block(unsigned base, unsigned table, std::size_t cubes, const Source &coordinate,
                        const Source &position, const Source &camera)
{
    const unsigned r0 = base, r1 = base + 1, r2 = base + 2, r3 = base + 3, r4 = base + 4;
    const auto row = [&](unsigned k, unsigned swz = same, unsigned modifier = 0) {
        // Immediate constant buffer, 1 index: a number plus r1.w.
        return with_modifier(2u | 1u << 2 | swz << 4 | type_immediate_buffer << 12 | 1u << 20 | 3u << 22, modifier,
                             {table + k, 2u | 2u << 2 | 3u << 4 | type_temp << 12 | 1u << 20, r1});
    };
    Writer w;
    w(op_mov, r3, XYZW, {coordinate});
    w(op_add, r0, XYZ, {position, camera});
    w(op_mov, r0, W, {constant(1)});
    // Same cube as the hardware picks: nearest whole number, held inside the array.
    w(op_round_even, r1, W, {temp(r3, all(3))});
    w(op_min, r1, W, {temp(r1, all(3)), constant(float(cubes - 1))});
    w(op_mul, r1, W, {temp(r1, all(3)), constant(float(table_rows))});
    w(op_ftou, r1, W, {temp(r1, all(3))});
    for (unsigned k = 0; k < 3; ++k)
        w(op_dp4, r1, 1u << k, {temp(r0), row(k)});
    for (unsigned k = 0; k < 3; ++k)
        w(op_dp3, r2, 1u << k, {temp(r3), row(k)});
    w(op_add, r4, XYZ, {row(4), row(4, all(3))});
    w(op_lt, r4, XYZ, {temp(r1, same, absolute), temp(r4)});
    w(op_and, r4, X, {temp(r4, all(0)), temp(r4, all(1))});
    w(op_and, r0, W, {temp(r4, all(0)), temp(r4, all(2))});
    w(op_max, r1, XYZ, {temp(r1), row(4, same, negate)});
    w(op_min, r1, XYZ, {temp(r1), row(4)});
    // Distance to the wall the ray meets on each axis. An axis the ray does not move along gives infinity or no
    // number, and min drops both.
    w(op_div, r2, XYZ, {constant(1), temp(r2)});
    w(op_mul, r4, XYZ, {temp(r2, same, absolute), row(4)});
    w(op_mad, r4, XYZ, {temp(r1, same, negate), temp(r2), temp(r4)});
    w(op_min, r4, X, {temp(r4, all(0)), temp(r4, all(1))});
    w(op_min, r4, X, {temp(r4, all(0)), temp(r4, all(2))});
    w(op_mad, r0, XYZ, {temp(r3), temp(r4, all(0)), temp(r0)});
    w(op_add, r0, XYZ, {temp(r0), row(3, same, negate)});
    w(op_movc, r3, XYZ, {temp(r0, all(3)), temp(r0), temp(r3)});
    return w;
}
Words projection_table(std::span<const CubemapProjection> projections)
{
    Words out;
    const auto row = [&](double x, double y, double z, double w) {
        for (double v : {x, y, z, w})
            out.push_back(std::bit_cast<std::uint32_t>(float(v)));
    };
    for (const auto &p : projections)
    {
        for (const auto &axis : p.axes)
            row(axis.x, axis.y, axis.z, -dot(axis, p.center));
        row(p.origin.x, p.origin.y, p.origin.z, 0);
        // Without a box no point is inside, so the original coordinate is kept.
        if (p.enabled)
            row(p.half.x, p.half.y, p.half.z, wall_margin);
        else
            row(0, 0, 0, -1);
    }
    return out;
}
// Register and first component of the pixel shader input that carries the camera-relative position.
struct PositionInput
{
    std::uint32_t reg{};
    unsigned first{};
};
std::optional<PositionInput> position_input(std::span<const std::uint8_t> signature, std::size_t stride,
                                            std::size_t name_at)
{
    const auto count = word(signature, 0);
    if (count > signature.size() / stride)
        throw Error("the input list is cut off");
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto at = 8 + i * stride + name_at;
        const auto name = word(signature, at);
        constexpr std::string_view semantic = "TEXCOORD";
        if (name > signature.size() || signature.size() - name <= semantic.size() ||
            std::memcmp(signature.data() + name, semantic.data(), semantic.size()) ||
            signature[name + semantic.size()] || word(signature, at + 4) != position_semantic)
            continue;
        const unsigned mask = word(signature, at + 20) & 15;
        if (std::popcount(mask) < 3)
            return std::nullopt;
        return PositionInput{word(signature, at + 16), unsigned(std::countr_zero(mask))};
    }
    return std::nullopt;
}
struct Chunk
{
    std::uint32_t name{};
    std::span<const std::uint8_t> bytes;
};
std::vector<Chunk> read_container(std::span<const std::uint8_t> code)
{
    if (word(code, 0) != four('D', 'X', 'B', 'C') || word(code, 24) != code.size())
        throw Error("it is not a complete shader container");
    std::uint32_t digest[4];
    dxbc_checksum(code.data(), code.size(), digest);
    if (std::memcmp(digest, code.data() + 4, sizeof digest))
        throw Error("its checksum does not match its contents");
    std::vector<Chunk> out;
    const auto count = word(code, 28);
    if (count > code.size() / 4)
        throw Error("its chunk table is cut off");
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const auto at = word(code, 32 + std::size_t(i) * 4);
        const auto size = word(code, std::size_t(at) + 4);
        if (size > code.size() - at - 8)
            throw Error("a chunk is cut off");
        out.push_back({word(code, at), code.subspan(std::size_t(at) + 8, size)});
    }
    return out;
}
CubemapShaderPatch rewrite(std::span<const std::uint8_t> code, std::span<const CubemapProjection> projections,
                           Bytes &out)
{
    auto chunks = read_container(code);
    const auto find = [&](std::initializer_list<std::uint32_t> names) -> const Chunk * {
        for (const auto &c : chunks)
            if (std::find(names.begin(), names.end(), c.name) != names.end())
                return &c;
        return nullptr;
    };
    const auto *program = find({four('S', 'H', 'E', 'X'), four('S', 'H', 'D', 'R')});
    if (!program || program->bytes.size() % 4 || program->bytes.size() < 8)
        throw Error("it has no readable program");
    Words w(program->bytes.size() / 4);
    std::memcpy(w.data(), program->bytes.data(), program->bytes.size());
    if (w[1] != w.size())
        throw Error("its program size is wrong");
    const auto list = read_program(w);

    // Declarations.
    std::size_t body = list.size();
    std::optional<std::size_t> temps_at, table_at, flags_at;
    bool cubemaps = false, camera = false;
    for (std::size_t i = 0; i < list.size(); ++i)
    {
        const auto &n = list[i];
        if (n.op == op_nop)
            continue; // edited shaders are padded with these between declarations
        if (!is_declaration(n.op))
        {
            body = i;
            break;
        }
        if (n.op == op_custom)
        {
            if (w[n.at] >> 11 == immediate_buffer_class)
                table_at = i;
        }
        else if (n.op == op_dcl_temps)
            temps_at = i;
        else if (n.op == op_dcl_global_flags)
            flags_at = i;
        else if (n.op == op_dcl_resource || n.op == op_dcl_constant_buffer)
        {
            const auto o = read_operand(w, n.at + 1, n.at + n.size);
            if (n.op == op_dcl_resource)
                cubemaps = cubemaps || (!o.index.empty() && o.index[0] == cubemap_slot &&
                                        ((w[n.at] >> 11) & 31) == texture_cube_array);
            else
                camera = camera || (o.index.size() == 2 && o.index[0] == camera_buffer && o.index[1] >= 1);
        }
    }
    if (!cubemaps)
        return CubemapShaderPatch::Unrelated;
    if (w[0] != pixel_model_5)
        throw Error("it reads the cubemaps but is not a shader model 5.0 pixel shader");

    // Cubemap reads, and the sum that proves which input is the position the camera origin is added to.
    struct Read
    {
        std::size_t instruction;
        Operand coordinate;
    };
    std::vector<Read> reads;
    std::optional<PositionInput> input;
    if (const auto *c = find({four('I', 'S', 'G', 'N')}))
        input = position_input(c->bytes, 24, 0);
    else if (const auto *c1 = find({four('I', 'S', 'G', '1')}))
        input = position_input(c1->bytes, 32, 4);
    bool proven = false;
    for (std::size_t i = body; i < list.size(); ++i)
    {
        const auto &n = list[i];
        if (n.op == op_custom)
            continue;
        const auto operands = read_operands(w, n);
        const bool reads_cubemap = std::any_of(operands.begin(), operands.end(), [](const Operand &o) {
            return o.type() == type_resource && !o.index.empty() && o.index[0] == cubemap_slot;
        });
        if (reads_cubemap && n.op != op_resinfo)
        {
            if ((n.op != op_sample && n.op != op_sample_level && n.op != op_sample_bias) || operands.size() < 4 ||
                operands[2].type() != type_resource)
                throw Error("it reads the cubemaps with an instruction other than sample (opcode " +
                            std::to_string(n.op) + ")");
            reads.push_back({i, operands[1]});
        }
        if (n.op == op_add && input && camera && operands.size() == 3)
            for (int order = 0; order < 2; ++order)
            {
                const auto &v = operands[1 + order], &c = operands[2 - order];
                if (v.type() != type_input || v.modified || v.relative || v.index.size() != 1 ||
                    v.index[0] != input->reg || c.type() != type_constant_buffer || c.modified || c.relative ||
                    c.index.size() != 2 || c.index[0] != camera_buffer || c.index[1] != 0)
                    continue;
                unsigned seen = 0;
                bool straight = true;
                for (unsigned k = 0; k < 4; ++k)
                    if (operands[0].mask() >> k & 1)
                    {
                        const unsigned from = v.component(k), axis = from - input->first;
                        straight = straight && from >= input->first && axis < 3 && c.component(k) == axis + 1;
                        if (axis < 3)
                            seen |= 1u << axis;
                    }
                proven = proven || (straight && seen == XYZ);
            }
    }
    if (reads.empty())
        return CubemapShaderPatch::Unrelated;
    if (!proven)
        throw Error("it does not compute the world position as TEXCOORD4 plus the camera origin");

    // Table and temporaries.
    const auto table = projection_table(projections);
    const std::size_t old_table = table_at ? (list[*table_at].size - 2) / 4 : 0;
    if (old_table + table.size() / 4 > D3D11_REQ_IMMEDIATE_CONSTANT_BUFFER_ELEMENT_COUNT)
        throw Error("its constant table has no room for " + std::to_string(projections.size()) + " cubemaps (" +
                    std::to_string(old_table) + " of the " +
                    std::to_string(D3D11_REQ_IMMEDIATE_CONSTANT_BUFFER_ELEMENT_COUNT) + " rows Direct3D allows are used)");
    const unsigned base = temps_at ? w[list[*temps_at].at + 1] : 0;
    if (base + block_temps > D3D11_COMMONSHADER_TEMP_REGISTER_COUNT)
        throw Error("it has no free temporary registers");
    const auto spread = [&](unsigned a, unsigned b, unsigned c) { return swizzle(a, b, c, c); };
    const Source position{{2u | 1u << 2 | spread(input->first, input->first + 1, input->first + 2) << 4 |
                               type_input << 12 | 1u << 20,
                           input->reg}};
    const Source camera_origin{
        {2u | 1u << 2 | spread(1, 2, 3) << 4 | type_constant_buffer << 12 | 2u << 20, camera_buffer, 0}};

    std::map<std::size_t, Operand> replaced;
    std::map<std::size_t, Words> inserted;
    for (const auto &read : reads)
    {
        const auto copy = [&](const Operand &o) {
            return Source{Words(w.begin() + std::ptrdiff_t(o.at), w.begin() + std::ptrdiff_t(o.at + o.size))};
        };
        auto coordinate = copy(read.coordinate);
        if ((read.coordinate.token & 3) != 2)
            throw Error("its cubemap coordinate is not a vector");
        // A shader taken from a map RUT already built carries the boxes of that map. Its block starts by copying the
        // original coordinate, so this map's block starts from that one and the old result is not used.
        const auto shape = projection_block(0, 0, 1, coordinate, position, camera_origin).ops;
        if (read.instruction >= body + shape.size() && read.coordinate.type() == type_temp &&
            !read.coordinate.modified)
        {
            const auto first = read.instruction - shape.size();
            bool own = true;
            for (std::size_t k = 0; own && k < shape.size(); ++k)
                own = list[first + k].op == shape[k];
            if (own)
            {
                const auto old = read_operands(w, list[first]);
                if (old.size() == 2 && old[0].index == read.coordinate.index && old[0].mask() == XYZW)
                    coordinate = copy(old[1]);
            }
        }
        inserted.emplace(read.instruction,
                         projection_block(base, unsigned(old_table), projections.size(), coordinate, position,
                                          camera_origin)
                             .words);
        replaced.emplace(read.instruction, read.coordinate);
    }

    // Write the program again.
    Words p{w[0], 0};
    const auto write_table = [&](std::size_t at) {
        p.push_back(op_custom | immediate_buffer_class << 11);
        p.push_back(std::uint32_t(2 + old_table * 4 + table.size()));
        if (old_table)
            p.insert(p.end(), w.begin() + std::ptrdiff_t(at + 2), w.begin() + std::ptrdiff_t(at + 2 + old_table * 4));
        p.insert(p.end(), table.begin(), table.end());
    };
    if (!table_at && !flags_at)
        write_table(0);
    for (std::size_t i = 0; i < list.size(); ++i)
    {
        const auto &n = list[i];
        const auto begin = w.begin() + std::ptrdiff_t(n.at), end = begin + std::ptrdiff_t(n.size);
        if (i == body && !temps_at)
            p.insert(p.end(), {op_dcl_temps | 2u << 24, block_temps});
        if (table_at == i)
            write_table(n.at);
        else if (temps_at == i)
            p.insert(p.end(), {w[n.at], base + block_temps});
        else if (const auto swap = replaced.find(i); swap != replaced.end())
        {
            const auto &block = inserted.at(i);
            p.insert(p.end(), block.begin(), block.end());
            const auto at = p.size();
            const auto &o = swap->second;
            const auto result = temp(base + 3).words;
            p.insert(p.end(), begin, w.begin() + std::ptrdiff_t(o.at));
            p.insert(p.end(), result.begin(), result.end());
            p.insert(p.end(), w.begin() + std::ptrdiff_t(o.at + o.size), end);
            p[at] = (p[at] & ~(127u << 24)) | std::uint32_t(p.size() - at) << 24;
        }
        else
            p.insert(p.end(), begin, end);
        if (!table_at && flags_at == i)
            write_table(0);
    }
    p[1] = std::uint32_t(p.size());

    // Container with the new program, every other chunk unchanged.
    Bytes next(32 + chunks.size() * 4);
    const auto set = [&](std::size_t at, std::uint32_t v) { std::memcpy(next.data() + at, &v, 4); };
    std::copy_n(code.begin(), 32, next.begin());
    for (std::size_t i = 0; i < chunks.size(); ++i)
    {
        const bool own = &chunks[i] == program;
        const auto bytes = own ? std::span(reinterpret_cast<const std::uint8_t *>(p.data()), p.size() * 4)
                               : chunks[i].bytes;
        const auto at = next.size();
        next.resize(at + 8);
        set(32 + i * 4, std::uint32_t(at));
        set(at, chunks[i].name);
        set(at + 4, std::uint32_t(bytes.size()));
        next.insert(next.end(), bytes.begin(), bytes.end());
    }
    set(24, std::uint32_t(next.size()));
    std::uint32_t digest[4];
    dxbc_checksum(next.data(), next.size(), digest);
    std::memcpy(next.data() + 4, digest, sizeof digest);
    out = std::move(next);
    return CubemapShaderPatch::Patched;
}
}
bool cubemap_projection_authored(const Document &document)
{
    return std::any_of(document.entities.begin(), document.entities.end(), authored_projection);
}
std::unordered_map<ObjectId, std::size_t> cubemap_entity_rows(const Document &document,
                                                              std::span<const std::uint8_t> sample_rows)
{
    std::map<std::array<std::int32_t, 3>, std::vector<std::size_t>> rows;
    for (std::size_t i = 0; i < sample_rows.size() / 16; ++i)
    {
        std::array<std::int32_t, 3> at;
        std::memcpy(at.data(), sample_rows.data() + i * 16, sizeof at);
        rows[at].push_back(i);
    }
    std::map<std::array<std::int32_t, 3>, std::size_t> taken;
    std::unordered_map<ObjectId, std::size_t> out;
    for (const auto &entity : document.entities)
    {
        if (entity.property("classname") != cubemap_class)
            continue;
        const auto origin = entity.origin();
        std::array<std::int32_t, 3> key{};
        bool representable = true;
        const double values[3]{origin.x, origin.y, origin.z};
        for (int a = 0; a < 3; ++a)
        {
            const double v = std::round(values[a]);
            representable = representable && v >= INT32_MIN && v <= INT32_MAX;
            key[a] = representable ? std::int32_t(v) : 0;
        }
        const auto row = representable ? rows.find(key) : rows.end();
        const auto order = row == rows.end() ? 0 : taken[key]++;
        if (row != rows.end() && order < row->second.size())
            out.emplace(entity.id, row->second[order]);
    }
    return out;
}
std::vector<CubemapProjection> resolve_cubemap_projections(const Document &document,
                                                           std::span<const std::uint8_t> sample_rows,
                                                           CubemapProjectionReport &report)
{
    const auto rows = cubemap_entity_rows(document, sample_rows);
    std::vector<CubemapProjection> out(sample_rows.size() / 16);
    std::optional<MapWorldPick> room;
    bool any = false;
    for (const auto &entity : document.entities)
    {
        if (entity.property("classname") != cubemap_class || !authored_projection(entity))
            continue;
        const auto origin = entity.origin();
        const auto row = rows.find(entity.id);
        const auto refuse = [&](const std::string &why) {
            report.problems.emplace_back(entity.id, "This cubemap's projection box is not used, so its reflections "
                                                    "stay flat: " + why + ".");
        };
        if (row == rows.end())
        {
            refuse("the cubemap samples of this build have no cubemap at its position");
            continue;
        }
        CubemapProjection box;
        std::string why;
        if (authored_box(entity))
        {
            const auto lo = vector_value(entity.property("mins")), hi = vector_value(entity.property("maxs"));
            const auto turned = entity.property("angles");
            const auto angles = turned.empty() ? Vec3{} : vector_value(turned);
            if (!lo || !hi)
                why = "mins and maxs both need 3 numbers";
            else if (!angles)
                why = "angles needs 3 numbers";
            else if (!(lo->x < 0 && lo->y < 0 && lo->z < 0 && hi->x > 0 && hi->y > 0 && hi->z > 0))
                why = "the box must hold the cubemap itself, so every mins number is below 0 and every maxs number "
                      "above 0";
            else
            {
                box.axes = angle_axes(*angles);
                const auto middle = (*lo + *hi) * .5;
                box.center = origin + box.axes[0] * middle.x + box.axes[1] * middle.y + box.axes[2] * middle.z;
                box.half = (*hi - *lo) * .5;
                box.origin = origin;
                box.enabled = true;
            }
        }
        else
        {
            if (!room)
                room = room_surfaces(document);
            if (fit_room(*room, origin, box, why))
                report.notes.push_back("Cubemap at " + number(origin.x) + " " + number(origin.y) + " " +
                                       number(origin.z) + ": projection box fitted to the room, " +
                                       number(box.half.x * 2) + " x " + number(box.half.y * 2) + " x " +
                                       number(box.half.z * 2) + " units, turned " +
                                       number(atan2(box.axes[0].y, box.axes[0].x) * 180 / std::numbers::pi) +
                                       " degrees.");
        }
        if (!box.enabled)
        {
            refuse(why);
            continue;
        }
        out[row->second] = box;
        any = true;
    }
    if (!any)
        out.clear();
    return out;
}
CubemapShaderPatch project_cubemap_shader(std::span<const std::uint8_t> code,
                                          std::span<const CubemapProjection> projections, Bytes &out,
                                          std::string &reason)
{
    reason.clear();
    if (projections.empty())
        return CubemapShaderPatch::Unrelated;
    try
    {
        return rewrite(code, projections, out);
    }
    catch (const std::exception &e)
    {
        reason = e.what();
        return CubemapShaderPatch::Mismatch;
    }
}
Vec3 cubemap_projection_direction(const CubemapProjection &box, Vec3 point, Vec3 reflection)
{
    if (!box.enabled)
        return reflection;
    const double half[3]{box.half.x, box.half.y, box.half.z};
    double nearest = std::numeric_limits<double>::infinity();
    for (int a = 0; a < 3; ++a)
    {
        const double q = dot(box.axes[a], point - box.center), d = dot(box.axes[a], reflection);
        if (!(std::abs(q) < half[a] + wall_margin))
            return reflection;
        if (d != 0)
            nearest = std::min(nearest, ((d > 0 ? half[a] : -half[a]) - std::clamp(q, -half[a], half[a])) / d);
    }
    return point + reflection * nearest - box.origin;
}
}
