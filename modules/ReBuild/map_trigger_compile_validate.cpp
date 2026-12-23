#include "formats/map_lighting_volumes.hpp"
#include "formats/rb_triggers_io.hpp"
#include "formats/map_entity_output.hpp"
#include "modules/ReBuild/map_entity_partition_header.hpp"
#include "formats/rb_triggers_io.hpp"
// Independent original trigger blob/context/partition validation.
#include "formats/map_trigger_compile.hpp"
#include "formats/map_trigger_designer.hpp"
#include "modules/ReBuild/map_brush_collision.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <locale>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
namespace rsr::map::bsp
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
void check(bool v, const char *why)
{
    if (!v)
        throw std::runtime_error(why);
}
std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t p)
{
    check(p <= b.size() && b.size() - p >= 4, "Truncated trigger integer");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
int i16(std::span<const std::uint8_t> b, std::size_t p)
{
    check(p + 2 <= b.size(), "Truncated trigger signed vertex");
    return int(std::bit_cast<std::int16_t>(std::uint16_t(std::uint16_t(b[p]) | std::uint16_t(b[p + 1]) << 8)));
}
double number(std::span<const std::uint8_t> b, std::size_t p)
{
    auto x = std::bit_cast<float>(u32(b, p));
    check(std::isfinite(x), "Nonfinite trigger field");
    return x;
}
Vec3 point(std::span<const std::uint8_t> b, std::size_t p)
{
    return {number(b, p), number(b, p + 4), number(b, p + 8)};
}
std::array<double, 3> xyz(Vec3 p)
{
    return {p.x, p.y, p.z};
}
Vec3 vector(std::string text)
{
    std::istringstream s(text);
    s.imbue(std::locale::classic());
    Vec3 v;
    std::string tail;
    check(bool(s >> v.x >> v.y >> v.z) && !(s >> tail), "Malformed trigger origin");
    for (auto x : xyz(v))
        check(std::isfinite(x) && double(float(x)) == x, "Trigger origin is not an exact float32 value");
    return v;
}
Bytes decode(std::string_view text)
{
    check(!text.empty() && text.size() % 4 == 0, "Invalid trigger base64 length");
    Bytes bytes;
    auto digit = [](char c) {
        if (c >= 'A' && c <= 'Z')
            return c - 'A';
        if (c >= 'a' && c <= 'z')
            return c - 'a' + 26;
        if (c >= '0' && c <= '9')
            return c - '0' + 52;
        if (c == '+')
            return 62;
        if (c == '/')
            return 63;
        return -1;
    };
    for (std::size_t p = 0; p < text.size(); p += 4)
    {
        auto a = digit(text[p]), b = digit(text[p + 1]), c = text[p + 2] == '=' ? 0 : digit(text[p + 2]),
             d = text[p + 3] == '=' ? 0 : digit(text[p + 3]);
        check(a >= 0 && b >= 0 && c >= 0 && d >= 0, "Invalid trigger base64 character");
        bool pad2 = text[p + 2] == '=', pad1 = text[p + 3] == '=';
        check((!pad2 || pad1) && (!(pad1 || pad2) || p + 4 == text.size()) && (!pad2 || (b & 15) == 0) &&
                  (!pad1 || pad2 || (c & 3) == 0),
              "Invalid trigger base64 padding");
        auto n = unsigned(a << 18 | b << 12 | c << 6 | d);
        bytes.push_back(std::uint8_t(n >> 16));
        if (!pad2)
            bytes.push_back(std::uint8_t(n >> 8));
        if (!pad1)
            bytes.push_back(std::uint8_t(n));
    }
    return bytes;
}
}
bool validate_trigger_collision_box(std::span<const std::uint8_t> b, std::string_view classname, CompileBounds &output,
                                    std::string &error)
{
    try
    {
        check(find_trigger_class(classname) != nullptr && !rb_triggers::draft_only(classname),
              "Unsupported trigger class");
        check(b.size() >= 256 && b.size() <= 1024 && b.size() % 64 == 0, "Trigger blob exceeds admitted box profile");
        check(u32(b, 0) == 56 && u32(b, 4) == 48 && u32(b, 8) == 60 && u32(b, 12) == 1 && u32(b, 16) == 0,
              "Trigger relative header/table/flags mismatch");
        const auto node = u32(b, 20), leaf = u32(b, 24);
        check(u32(b, 28) == leaf && node + 64 == b.size() && node % 64 == 0 && leaf >= 80 && leaf + 140 <= node,
              "Trigger node/leaf offsets invalid");
        check(point(b, 32).x == 0 && point(b, 32).y == 0 && point(b, 32).z == 0,
              "Trigger root origin must be local zero");
        const auto scale = number(b, 44);
        check(scale > 0 && scale <= 1, "Trigger root scale invalid");
        check(u32(b, 48) == 0x400 && u32(b, 52) == 0 && u32(b, 56) == 0xeb1280,
              "Trigger contents/property mapping differs from stock S3 profile");
        // The surface the compiler writes for this class (wrap_trigger_leaf): the same triggers.json tool_materials
        // data, so every class the profile maps (TOOLSTRIGGER_SLIP, TOOLSSKYBOX, ...) validates without a name list here.
        const std::string name(rb_triggers::trigger_profile().tool_material(classname));
        check(!name.empty(), "Trigger tool material is missing from the trigger profile");
        check(leaf == ((60 + name.size() + 1 + 3) & ~std::size_t(3)), "Trigger surface-name extent mismatch");
        check(std::equal(name.begin(), name.end(), b.begin() + 60), "Trigger surface identity mismatch");
        for (auto i = 60 + name.size(); i < leaf; ++i)
            check(b[i] == 0, "Trigger surface padding invalid");
        check(b[leaf] == 8 && b[leaf + 1] == 6 && b[leaf + 2] == 1 && b[leaf + 3] == 0,
              "Trigger convex header is not the supported eight-vertex box");
        const auto origin = point(b, leaf + 4);
        const auto vertex_scale = number(b, leaf + 16);
        check(vertex_scale > 0 && vertex_scale <= 1, "Trigger packed vertex scale invalid");
        std::array<Vec3, 8> vertices;
        double inf = std::numeric_limits<double>::infinity();
        CompileBounds bounds{{inf, inf, inf}, {-inf, -inf, -inf}};
        std::set<std::array<double, 3>> unique;
        for (unsigned v = 0; v < 8; ++v)
        {
            auto o = xyz(origin);
            double p[3];
            for (unsigned a = 0; a < 3; ++a)
            {
                volatile float local = float(i16(b, leaf + 20 + v * 6 + a * 2) * 65536) * float(vertex_scale);
                p[a] = local + float(o[a]);
                check(std::isfinite(p[a]), "Trigger packed position is not finite");
            }
            vertices[v] = {p[0], p[1], p[2]};
            check(unique.insert(xyz(vertices[v])).second, "Trigger has duplicate packed corners");
            bounds.minimum = {std::min(bounds.minimum.x, p[0]), std::min(bounds.minimum.y, p[1]),
                              std::min(bounds.minimum.z, p[2])};
            bounds.maximum = {std::max(bounds.maximum.x, p[0]), std::max(bounds.maximum.y, p[1]),
                              std::max(bounds.maximum.z, p[2])};
        }
        check(bounds.minimum.x < bounds.maximum.x && bounds.minimum.y < bounds.maximum.y &&
                  bounds.minimum.z < bounds.maximum.z,
              "Trigger convex box collapsed");
        auto lo = xyz(bounds.minimum), hi = xyz(bounds.maximum);
        for (auto p : unique)
            for (unsigned a = 0; a < 3; ++a)
                check(p[a] == lo[a] || p[a] == hi[a], "Trigger packed hull is not an axis-aligned box");
        std::set<unsigned> planes;
        for (unsigned f = 0; f < 6; ++f)
        {
            std::array<Vec3, 3> p;
            for (unsigned v = 0; v < 3; ++v)
            {
                const auto index = b[leaf + 68 + f * 3 + v];
                check(index < 8, "Trigger plane vertex out of range");
                p[v] = vertices[index];
            }
            auto normal = cross(p[1] - p[0], p[2] - p[0]);
            auto n = xyz(normal);
            unsigned count = 0, side = 0;
            for (unsigned a = 0; a < 3; ++a)
                if (n[a] != 0)
                {
                    ++count;
                    side = a * 2 + unsigned(n[a] > 0);
                    check(xyz(p[0])[a] == (n[a] > 0 ? hi[a] : lo[a]), "Trigger plane points inward");
                }
            check(count == 1 && planes.insert(side).second, "Trigger plane is duplicated or not axial");
        }
        check(b[leaf + 86] == 0 && b[leaf + 87] == 0 && u32(b, leaf + 88) == (11u << 12),
              "Trigger polygon property/count mismatch");
        std::map<unsigned, std::set<std::set<unsigned>>> face_triangles;
        unsigned running = 0;
        for (unsigned t = 0; t < 12; ++t)
        {
            auto word = u32(b, leaf + 92 + t * 4);
            auto a = running + (word & 2047), c = a + ((word >> 20) & 511) + 1, d = a + ((word >> 11) & 511) + 1;
            running = a;
            check(a < 8 && c < 8 && d < 8 && ((word >> 29) & 7) != 0, "Trigger polygon index/features invalid");
            std::array<unsigned, 3> ordered = {a, d, c};
            unsigned expected_mask = 0;
            for (unsigned edge = 0; edge < 3; ++edge)
            {
                auto p = xyz(vertices[ordered[edge]]), q = xyz(vertices[ordered[(edge + 1) % 3]]);
                unsigned changed = 0;
                for (unsigned axis = 0; axis < 3; ++axis)
                    changed += p[axis] != q[axis];
                check(changed == 1 || changed == 2, "Trigger polygon edge is not on its box face");
                if (changed == 1)
                    expected_mask |= 1u << edge;
            }
            check((word >> 29) == expected_mask, "Trigger boundary/diagonal contact feature mask mismatch");
            auto normal = cross(vertices[d] - vertices[a], vertices[c] - vertices[a]);
            auto n = xyz(normal);
            unsigned count = 0, side = 0;
            for (unsigned axis = 0; axis < 3; ++axis)
                if (n[axis] != 0)
                {
                    ++count;
                    side = axis * 2 + unsigned(n[axis] > 0);
                    check(xyz(vertices[a])[axis] == (n[axis] > 0 ? hi[axis] : lo[axis]),
                          "Trigger polygon winding points inward");
                }
            check(count == 1 && face_triangles[side].insert({a, c, d}).second, "Trigger polygon is nonaxial/duplicate");
        }
        for (const auto &[side, tris] : face_triangles)
        {
            check(tris.size() == 2, "Trigger face lacks two complementary triangles");
            std::set<unsigned> corners;
            for (auto tri : tris)
                corners.insert(tri.begin(), tri.end());
            check(corners.size() == 4, "Trigger face triangles do not cover four corners");
            auto first = tris.begin(), second = std::next(first);
            std::vector<unsigned> shared;
            std::set_intersection(first->begin(), first->end(), second->begin(), second->end(),
                                  std::back_inserter(shared));
            check(shared.size() == 2, "Trigger face triangles do not share one edge");
            auto a = xyz(vertices[shared[0]]), b = xyz(vertices[shared[1]]);
            unsigned differences = 0;
            for (unsigned axis = 0; axis < 3; ++axis)
                differences += a[axis] != b[axis];
            check(differences == 2,
                  "Trigger face triangles overlap or leave a hole instead of sharing the face diagonal");
        }
        check(face_triangles.size() == 6, "Trigger has missing convex faces");
        for (auto p = leaf + 140; p < node; ++p)
            check(b[p] == 0, "Nonzero trigger leaf alignment padding");
        check(u32(b, node + 48) == 0 && u32(b, node + 52) == 0 && u32(b, node + 56) == 0x18 &&
                  u32(b, node + 60) == 0x11,
              "Trigger BVH must contain exactly one type8 leaf and three empty children");
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            auto low = double(i16(b, node + axis * 16)) * 65536 * scale,
                 high = double(i16(b, node + axis * 16 + 8)) * 65536 * scale;
            check(low <= lo[axis] && high >= hi[axis], "Trigger root bounds shrink the convex volume");
            for (unsigned child = 1; child < 4; ++child)
                check(i16(b, node + axis * 16 + child * 2) == 0 && i16(b, node + axis * 16 + 8 + child * 2) == 0,
                      "Trigger empty-child bounds are noncanonical");
        }
        output = bounds;
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool decode_trigger_collision_text(std::string_view base64, std::vector<std::uint8_t> &output, std::string &error)
{
    try
    {
        output = decode(base64);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool decode_trigger_collision(std::span<const std::uint8_t> b, std::vector<TriggerHull> &output, std::string &error)
{
    try
    {
        const auto byte = [&](std::size_t p) {
            check(p < b.size(), "Truncated trigger collision");
            return b[p];
        };
        check(u32(b, 0) == 56 && u32(b, 4) == 48 && u32(b, 8) == 60, "Trigger relative header/table mismatch");
        const std::size_t root = u32(b, 20), leaves = u32(b, 24);
        check(root % 64 == 0 && root < b.size() && b.size() - root >= 64 && leaves % 4 == 0 && leaves >= 60 &&
                  leaves < root,
              "Trigger node/leaf offsets invalid");
        check(point(b, 32).x == 0 && point(b, 32).y == 0 && point(b, 32).z == 0,
              "Trigger root origin must be local zero");
        std::vector<TriggerHull> hulls;
        std::set<std::size_t> seen{root}, seen_leaves;
        std::vector<std::size_t> open{root};
        while (!open.empty())
        {
            const auto at = open.back();
            open.pop_back();
            for (unsigned lane = 0; lane < 4; ++lane)
            {
                // Child type nibbles and 24-bit addresses: nodes count 64-byte records from the root, convex
                // leaves count DWORDs from the leaf stream.
                const unsigned kind = (byte(at + 56 + (lane / 2) * 4) >> (4 * (lane % 2))) & 15u;
                const std::size_t address = std::size_t(byte(at + 49 + 4 * lane)) |
                                            std::size_t(byte(at + 50 + 4 * lane)) << 8 |
                                            std::size_t(byte(at + 51 + 4 * lane)) << 16;
                if (kind == 1)
                    continue;
                if (kind == 0)
                {
                    const auto child = root + address * 64;
                    check(child < b.size() && b.size() - child >= 64, "Trigger BVH child is outside the blob");
                    // Stock trees name one node from several lanes (each lane bounds part of it): walk it once.
                    if (seen.insert(child).second)
                        open.push_back(child);
                    continue;
                }
                check(kind == 8, "Trigger BVH child is not a convex leaf");
                const auto leaf = leaves + address * 4;
                if (!seen_leaves.insert(leaf).second)
                    continue;
                const std::size_t vertices = byte(leaf), faces = byte(leaf + 1);
                check(vertices >= 4 && faces >= 4 && leaf + 20 + vertices * 6 + faces * 3 <= root,
                      "Trigger convex leaf is outside the leaf stream");
                const auto origin = point(b, leaf + 4);
                const auto scale = number(b, leaf + 16);
                check(scale > 0, "Trigger packed vertex scale invalid");
                auto &hull = hulls.emplace_back();
                Vec3 middle{};
                for (std::size_t v = 0; v < vertices; ++v)
                {
                    const auto p = leaf + 20 + v * 6;
                    hull.vertices.push_back({origin.x + double(i16(b, p)) * 65536 * scale,
                                             origin.y + double(i16(b, p + 2)) * 65536 * scale,
                                             origin.z + double(i16(b, p + 4)) * 65536 * scale});
                    middle = middle + hull.vertices.back();
                }
                middle = middle * (1.0 / double(vertices));
                for (std::size_t f = 0; f < faces; ++f)
                {
                    const auto p = leaf + 20 + vertices * 6 + f * 3;
                    std::array<std::uint32_t, 3> face{byte(p), byte(p + 1), byte(p + 2)};
                    check(face[0] < vertices && face[1] < vertices && face[2] < vertices,
                          "Trigger plane vertex out of range");
                    const auto a = hull.vertices[face[0]];
                    const auto normal = cross(hull.vertices[face[1]] - a, hull.vertices[face[2]] - a);
                    const auto side = dot(normal, a - middle);
                    check(side != 0, "Trigger plane is degenerate");
                    if (side < 0)
                        std::swap(face[1], face[2]);
                    hull.faces.push_back(face);
                }
            }
        }
        check(!hulls.empty(), "Trigger collision has no convex leaf");
        output = std::move(hulls);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_trigger_entity(const Entity &entity, std::size_t allocated, std::uint32_t &model, std::string &error,
                             CompileBounds *local)
{
    try
    {
        if (carries_brush_collision(entity))
        {
            const auto name = entity.property("model");
            std::uint32_t id{};
            check(name.size() > 1 && name.front() == '*', "Brush entity model reference missing");
            const auto read = std::from_chars(name.data() + 1, name.data() + name.size(), id);
            check(read.ec == std::errc{} && id > 0 && id < allocated && name == "*" + std::to_string(id),
                  "Brush entity references the world or an unallocated model");
            // Chunks as the engine joins them: numbered in order without gaps, 160 characters each but the last.
            unsigned chunk = 0;
            std::size_t last = 160;
            for (const auto &[key, value] : entity.properties)
                if (key.starts_with("*coll"))
                {
                    check(key == "*coll" + std::to_string(chunk++) && !value.empty() && value.size() <= 160 &&
                              value.size() % 4 == 0 && last == 160,
                          "Brush entity collision chunks are missing, reordered or oversized");
                    last = value.size();
                }
            Bytes block;
            collision::Surface surface;
            check(collision::entity_block(entity.properties, block, error) &&
                      collision::check_block(block, surface, error),
                  error.c_str());
            if (local)
                *local = {{surface.mins[0], surface.mins[1], surface.mins[2]},
                          {surface.maxs[0], surface.maxs[1], surface.maxs[2]}};
            model = id;
            error.clear();
            return true;
        }
        const bool recovered =
            has_trigger_planes(entity) && (find_trigger_class(entity.property("classname")) != nullptr ||
                                           rb_triggers::trigger_profile().client_volume(entity.property("classname")));
        check((recovered || (!rb_triggers::draft_only(entity.property("classname")) &&
                             find_trigger_class(entity.property("classname")) != nullptr)) &&
                  entity.brushes.empty(),
              "Generated trigger must be a curated collision-only entity");
        auto name = entity.property("model");
        check(name.size() > 1 && name.front() == '*', "Trigger model reference missing");
        std::uint32_t id{};
        auto converted = std::from_chars(name.data() + 1, name.data() + name.size(), id);
        check(converted.ec == std::errc{} && converted.ptr == name.data() + name.size() && id > 0 && id < allocated &&
                  name == "*" + std::to_string(id),
              "Trigger aliases world0 or references an unallocated/noncanonical model");
        std::string encoded;
        unsigned chunk = 0;
        std::set<std::string> keys;
        TriggerDraft draft;
        draft.classname = entity.property("classname");
        auto origin = vector(entity.property("origin"));
        for (auto &[key, value] : entity.properties)
        {
            check(keys.insert(key).second ||
                      (entity_output::event_key(key, draft.classname) || rb_triggers::output(draft.classname, key)),
                  "Duplicate generated trigger key");
            if (key.starts_with("*coll"))
            {
                check(key == "*coll" + std::to_string(chunk++) && !value.empty() && value.size() <= 160 &&
                          value.size() % 4 == 0,
                      "Trigger collision chunks are missing, reordered or oversized");
                if (!encoded.empty())
                    check(encoded.size() % 160 == 0, "Nonfinal trigger chunk is shorter than 160");
                encoded += value;
                check(encoded.size() <= 1024 * 1024, "Trigger collision text exceeds native text budget");
            }
            else if (rb_triggers::output(draft.classname, key))
                draft.outputs.emplace_back(key, value);
            else if (key != "classname" && key != "model" && key != "origin" &&
                     !(entity_output::event_key(key, draft.classname)))
                check(draft.properties.emplace(key, value).second, "Duplicate trigger property");
        }
        CompileBounds bounds;
        auto bytes = decode(encoded);
        if (recovered)
        {
            Bytes expected;
            if (!encode_trigger_halfspaces(entity, expected, bounds, error))
                return false;
            check(expected == bytes, "Inline collision differs from recovered halfspaces");
            if (local)
                *local = bounds;
            model = id;
            error.clear();
            return true;
        }
        check(validate_trigger_collision_box(bytes, draft.classname, bounds, error), error.c_str());
        draft.minimum = bounds.minimum + origin;
        draft.maximum = bounds.maximum + origin;
        check(validate_trigger_draft(draft, error), error.c_str());
        if (local)
            *local = bounds;
        model = id;
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
namespace
{
// Native empty model box: FLT_MAX to -FLT_MAX on every axis.
bool unset_bounds(const std::array<double, 3> &lo, const std::array<double, 3> &hi)
{
    constexpr double limit = (std::numeric_limits<float>::max)();
    return std::all_of(lo.begin(), lo.end(), [](double v) { return v == limit; }) &&
           std::all_of(hi.begin(), hi.end(), [](double v) { return v == -limit; });
}
// Placeholder-model proof shared by normalization and sidecar validation; reads the model table in place.
void check_trigger_models(std::span<const std::uint8_t> models)
{
    check(models.size() >= 64 && models.size() % 64 == 0, "Trigger model-table size exceeds bounded profile");
    // Rows with meshes or BVH data lead the table; every row after them is a placeholder.
    for (std::size_t m = leading_model_rows(models); m < models.size() / 64; ++m)
    {
        check(!model_row_has_data(models, m), "Model with meshes or collision data follows a placeholder model");
        auto lo = xyz(point(models, m * 64)), hi = xyz(point(models, m * 64 + 12));
        for (unsigned a = 0; a < 3; ++a)
            check((lo[a] < hi[a] && std::isfinite(lo[a]) && std::isfinite(hi[a])) || unset_bounds(lo, hi),
                  "Trigger placeholder bounds invalid");
    }
}
// Lump 0x7B holds the number of leading rows with data at +0x20, or at +0x1C before file version 46.
void check_level_model_count(const Container &image)
{
    const auto &level = image.lumps[0x7b].bytes;
    check(level.size() >= 36, "LevelInfo is shorter than the 36 bytes the engine reads");
    const std::size_t at = image.version < 46 ? 28 : 32;
    std::uint32_t count = 0;
    for (unsigned i = 0; i < 4; ++i)
        count |= std::uint32_t(level[at + i]) << (8 * i);
    check(count == leading_model_rows(image.lumps[0x0e].bytes),
          "LevelInfo model count differs from the models with meshes or collision data");
}
}
bool normalize_trigger_models(const Container &image, Container &output, std::string &error)
{
    try
    {
        check_trigger_models(image.lumps[0x0e].bytes);
        auto next = image;
        const auto rows = leading_model_rows(next.lumps[0x0e].bytes);
        next.lumps[0x0e].bytes.resize(rows * 64);
        keep_probe_parents(next, rows);
        output = std::move(next);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_trigger_sidecars(const Container &image, std::span<const EntitySidecar> sidecars, std::string &error)
{
    try
    {
        const auto model_bytes = image.lumps[0x0e].bytes.size();
        check(model_bytes >= 64 && model_bytes % 64 == 0, "Trigger model-table size exceeds bounded profile");
        const auto allocated = model_bytes / 64;
        check_trigger_models(image.lumps[0x0e].bytes); // same proof as normalize_trigger_models, without its copy
        check_level_model_count(image);
        const auto drawn = leading_model_rows(image.lumps[0x0e].bytes);
        // The engine keeps entity_io::engine_text_blocks entity text blocks: every .ent file, plus lump 0 when the
        // partition list names it (*). One more stops the game, so a candidate with more is refused.
        const auto &partitions = image.lumps[0x18].bytes;
        const bool lump_text = std::find(partitions.begin(), partitions.end(), std::uint8_t('*')) != partitions.end();
        if (const auto problem = entity_io::text_block_problem(sidecars.size(), lump_text))
            throw std::runtime_error(*problem);
        const std::string header = entity_partition_header_line(drawn);
        std::set<std::uint32_t> used;
        for (const auto &sidecar : sidecars)
        {
            const std::string text(sidecar.bytes.begin(), sidecar.bytes.end());
            check(text.starts_with(header) && !text.empty() && text.back() == 0,
                  "Trigger sidecar header/base rendered model count mismatch");
            Document doc;
            auto wrapped = std::string("{\n\"classname\" \"worldspawn\"\n}\n") +
                           text.substr(header.size(), text.size() - header.size() - 1);
            check(entity_output::parse_body(wrapped, doc, error), error.c_str());
            for (std::size_t i = 1; i < doc.entities.size(); ++i)
            {
                const auto &entity = doc.entities[i];
                if (entity.property("classname").starts_with("trigger_") || entity.property("model").starts_with('*'))
                {
                    const auto reference = entity.property("model");
                    std::uint32_t model{};
                    if (reference.starts_with('*'))
                    {
                        const auto end = reference.data() + reference.size();
                        const auto read = std::from_chars(reference.data() + 1, end, model);
                        check(read.ec == std::errc{} && read.ptr == end && model < allocated,
                              "Entity references a model outside the model table");
                        // A brush model carries its own meshes and collision, so it needs no *coll keys.
                        if (model && model < drawn)
                            continue;
                    }
                    CompileBounds bounds;
                    if (!validate_trigger_entity(entity, allocated, model, error, &bounds))
                        return false;
                    check(used.insert(model).second, "Multiple triggers alias a collision model slot");
                    auto at = std::size_t(model) * 64;
                    const auto lo = xyz(point(image.lumps[0x0e].bytes, at)),
                               hi = xyz(point(image.lumps[0x0e].bytes, at + 12));
                    check((lo == xyz(bounds.minimum) && hi == xyz(bounds.maximum)) || unset_bounds(lo, hi),
                          "Trigger context bounds differ from inline collision");
                }
            }
        }
        check(used.size() == allocated - drawn, "Allocated collision-only model has no matching trigger sidecar");
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
