// Original bounded environment-volume adapter, using our native type8 encoder.
#include "modules/ReBuild/map_source_environment_volume.hpp"
#include "modules/ReBuild/map_tf2_s3_visibility.hpp"
#include "modules/ReBuild/map_water_compile.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
namespace rsr::map
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
void need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
void options(const SourceEnvironmentVolumeOptions &o)
{
    need(o.maximum_volumes > 0 && o.maximum_planes >= 6 && std::isfinite(o.halfspace_error_budget) &&
             o.halfspace_error_budget >= 0 && o.halfspace_error_budget <= .03125,
         "Invalid bounded environment-volume options");
}
std::vector<double> numbers(std::string_view value, std::size_t count)
{
    std::istringstream input{std::string(value)};
    input.imbue(std::locale::classic());
    std::vector<double> out(count);
    for (auto &x : out)
        need(bool(input >> x) && std::isfinite(x) && std::abs(x) <= 1e7,
             "Invalid finite environment-volume coordinate");
    std::string extra;
    need(!(input >> extra), "Excess environment-volume numeric components");
    return out;
}
Vec3 point(std::string_view value)
{
    auto v = numbers(value, 3);
    return {v[0], v[1], v[2]};
}
std::uint32_t index(std::string_view value)
{
    need(value.size() > 1 && value.front() == '*', "Environment index must retain explicit *N source binding");
    std::uint32_t result{};
    const auto [end, error] = std::from_chars(value.data() + 1, value.data() + value.size(), result);
    need(error == std::errc{} && end == value.data() + value.size() &&
             result <= (std::numeric_limits<std::uint16_t>::max)(),
         "Environment index invalid or excessive");
    return result;
}
double axis(Vec3 p, unsigned a)
{
    return a == 0 ? p.x : a == 1 ? p.y : p.z;
}
void bounds(CompileBounds b)
{
    for (unsigned a = 0; a < 3; ++a)
    {
        const auto lo = axis(b.minimum, a), hi = axis(b.maximum, a);
        need(std::isfinite(lo) && std::isfinite(hi) && lo < hi && std::abs(lo) <= 1e7 && std::abs(hi) <= 1e7 &&
                 double(float(lo)) == lo && double(float(hi)) == hi,
             "Environment box bounds must have exact finite float32 positive extents");
    }
}
double box_equivalence(const SourceEnvironmentVolume &v)
{
    bounds(v.local_bounds);
    need(v.planes.size() >= 6, "Environment box has fewer than six source halfspaces");
    std::set<unsigned> sides;
    double violation = 0;
    for (const auto &plane : v.planes)
    {
        const auto n = plane.normal;
        need(std::isfinite(plane.distance) && std::abs(plane.distance) <= 1e7 && std::isfinite(length(n)) &&
                 length(n) > .5 && length(n) < 1.5,
             "Invalid source environment halfspace");
        unsigned nonzero = 0, which = 0;
        for (unsigned a = 0; a < 3; ++a)
            if (axis(n, a) != 0)
            {
                ++nonzero;
                which = a;
            }
        if (nonzero == 1 && std::abs(axis(n, which)) == 1)
        {
            const auto sign = axis(n, which);
            const auto boundary = plane.distance / sign;
            if (boundary == (sign < 0 ? axis(v.local_bounds.minimum, which) : axis(v.local_bounds.maximum, which)))
                sides.insert(which * 2 + unsigned(sign > 0));
        }
        for (unsigned corner = 0; corner < 8; ++corner)
        {
            Vec3 p{corner & 1 ? v.local_bounds.maximum.x : v.local_bounds.minimum.x,
                   corner & 2 ? v.local_bounds.maximum.y : v.local_bounds.minimum.y,
                   corner & 4 ? v.local_bounds.maximum.z : v.local_bounds.minimum.z};
            violation = std::max(violation, dot(n, p) - plane.distance);
        }
    }
    need(sides.size() == 6, "Environment halfspaces do not retain all six exact box boundaries");
    return violation;
}
bool box_admitted(const SourceEnvironmentVolume &v, const SourceEnvironmentVolumeOptions &o)
{
    const auto violation = box_equivalence(v);
    if (violation <= o.halfspace_error_budget)
        return true;
    if (!o.source_float32_redundant_planes || violation > .03125)
        return false;
    for (const auto &plane : v.planes)
        for (unsigned corner = 0; corner < 8; ++corner)
        {
            const std::array<float, 3> p{float(corner & 1 ? v.local_bounds.maximum.x : v.local_bounds.minimum.x),
                                         float(corner & 2 ? v.local_bounds.maximum.y : v.local_bounds.minimum.y),
                                         float(corner & 4 ? v.local_bounds.maximum.z : v.local_bounds.minimum.z)};
            const std::array<float, 3> n{float(plane.normal.x), float(plane.normal.y), float(plane.normal.z)};
            const float distance = float(plane.distance);
            volatile float x = n[0] * p[0], y = n[1] * p[1], z = n[2] * p[2];
            volatile float xy = x + y, xz = x + z, yz = y + z;
            const auto exact = double(n[0]) * p[0] + double(n[1]) * p[1] + double(n[2]) * p[2];
            if (float(xy + z) > distance || float(xz + y) > distance || float(yz + x) > distance ||
                float(exact) > distance)
                return false;
        }
    return true;
}
void word(Bytes &b, std::uint32_t value)
{
    for (unsigned n = 0; n < 4; ++n)
        b.push_back(std::uint8_t(value >> (n * 8)));
}
void put(Bytes &b, std::size_t at, std::uint32_t value)
{
    need(at <= b.size() && b.size() - at >= 4, "Environment native patch outside staged stream");
    for (unsigned n = 0; n < 4; ++n)
        b[at + n] = std::uint8_t(value >> (n * 8));
}
constexpr std::size_t level_model_count = 32; // LevelInfo (lump 0x7B) model count
void native_point(Bytes &b, Vec3 p)
{
    for (double n : {p.x, p.y, p.z})
        word(b, std::bit_cast<std::uint32_t>(float(n)));
}
std::string text(Vec3 p)
{
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o.precision(std::numeric_limits<double>::max_digits10);
    o << p.x << ' ' << p.y << ' ' << p.z;
    return o.str();
}
std::uint32_t read(std::span<const std::uint8_t> b, std::size_t p, unsigned n = 4)
{
    need(p <= b.size() && n <= b.size() - p, "Truncated environment submodel payload");
    std::uint32_t v = 0;
    for (unsigned i = 0; i < n; ++i)
        v |= std::uint32_t(b[p + i]) << (i * 8);
    return v;
}
float real(std::span<const std::uint8_t> b, std::size_t p)
{
    auto x = std::bit_cast<float>(read(b, p));
    need(std::isfinite(x), "Nonfinite environment submodel coordinate");
    return x;
}
void verify(const bsp::Container &before, std::span<const std::uint8_t> models, std::span<const std::uint8_t> nodes,
            std::span<const std::uint8_t> leaves, std::span<const SourceEnvironmentVolume> volumes,
            const SourceEnvironmentVolumeOptions &o)
{
    const auto &old_models = before.lumps[14].bytes;
    const auto &old_nodes = before.lumps[18].bytes;
    const auto &old_leaves = before.lumps[19].bytes;
    need(models.size() == old_models.size() + volumes.size() * 64 &&
             nodes.size() == old_nodes.size() + volumes.size() * 64 &&
             leaves.size() == old_leaves.size() + volumes.size() * 140,
         "Environment native stream extension size differs from actual boxes");
    for (const auto &[prior, actual] :
         std::array<std::pair<std::span<const std::uint8_t>, std::span<const std::uint8_t>>, 3>{
             {{old_models, models}, {old_nodes, nodes}, {old_leaves, leaves}}})
        need(std::equal(prior.begin(), prior.end(), actual.begin()),
             "Environment submodel staging changed existing model/collision bytes");
    for (std::size_t i = 0; i < volumes.size(); ++i)
    {
        const auto &v = volumes[i];
        need(box_admitted(v, o), "Environment source plane budget changed");
        const auto m = old_models.size() + i * 64, n = old_nodes.size() + i * 64, l = old_leaves.size() + i * 140;
        for (unsigned a = 0; a < 3; ++a)
        {
            need(real(models, m + a * 4) == axis(v.local_bounds.minimum, a) &&
                     real(models, m + 12 + a * 4) == axis(v.local_bounds.maximum, a),
                 "Environment model bounds differ from source local bounds");
            need(read(models, m + 48 + a * 4) == 0,
                 "Environment model unexpectedly bakes entity translation into quantization origin");
        }
        need(read(models, m + 24) == 0 && read(models, m + 28) == 0 && read(models, m + 32) == n / 64 &&
                 read(models, m + 36) == 0 && read(models, m + 40) == 0 && read(models, m + 44) == 0,
             "Environment model root or collision-frame fields are invalid");
        const auto scale = real(models, m + 60);
        need(scale > 0, "Invalid environment node quantization scale");
        for (unsigned a = 0; a < 3; ++a)
        {
            const auto low = std::bit_cast<std::int16_t>(std::uint16_t(read(nodes, n + a * 16, 2))),
                       high = std::bit_cast<std::int16_t>(std::uint16_t(read(nodes, n + a * 16 + 8, 2)));
            need(double(low) * 65536 * scale <= axis(v.local_bounds.minimum, a) &&
                     double(high) * 65536 * scale >= axis(v.local_bounds.maximum, a),
                 "Environment query node does not enclose its source box");
            for (unsigned lane = 2; lane < 8; ++lane)
                need(nodes[n + a * 16 + lane] == 0 && nodes[n + a * 16 + 8 + lane] == 0,
                     "Environment query node has stray child bounds");
        }
        need(read(nodes, n + 48) == (l / 4) << 8 && read(nodes, n + 52) == 0 && read(nodes, n + 56) == 0x18 &&
                 read(nodes, n + 60) == 0x11,
             "Environment query root contains unexpected child or leaf addresses");
        need(read(leaves, l, 1) == 8 && read(leaves, l + 1, 1) == 6 && read(leaves, l + 2, 1) == 1 &&
                 read(leaves, l + 3, 1) == 0,
             "Environment type8 inline header differs from the native box profile");
        std::array<Vec3, 8> vertices;
        const auto vertex_scale = real(leaves, l + 16);
        need(vertex_scale > 0, "Environment convex scale is invalid");
        std::set<std::array<double, 3>> unique;
        for (unsigned vertex = 0; vertex < 8; ++vertex)
        {
            std::array<double, 3> p;
            for (unsigned a = 0; a < 3; ++a)
            {
                const auto q =
                    std::bit_cast<std::int16_t>(std::uint16_t(read(leaves, l + 20 + (vertex * 3 + a) * 2, 2)));
                volatile float local = float(int(q) * 65536) * vertex_scale;
                const float decoded = local + real(leaves, l + 4 + a * 4);
                p[a] = decoded;
                need(p[a] == axis(v.local_bounds.minimum, a) || p[a] == axis(v.local_bounds.maximum, a),
                     "Environment decoded convex vertex is not an exact source box corner");
            }
            need(unique.insert(p).second, "Duplicate environment convex box corner");
            vertices[vertex] = {p[0], p[1], p[2]};
        }
        need(read(leaves, l + 86, 2) == 0 && read(leaves, l + 88) == (11u << 12),
             "Environment convex batch property/count or alignment is invalid");
        std::array<unsigned, 6> face_counts{};
        std::array<double, 6> twice_area{};
        std::set<std::array<unsigned, 3>> triangles;
        unsigned previous = 0;
        for (unsigned triangle = 0; triangle < 12; ++triangle)
        {
            const auto value = read(leaves, l + 92 + triangle * 4);
            const unsigned a = previous + (value & 2047), b = a + 1 + ((value >> 11) & 511),
                           c = a + 1 + ((value >> 20) & 511);
            previous = a;
            need(a < 8 && b < 8 && c < 8 && a != b && a != c && b != c && triangles.insert({a, b, c}).second,
                 "Environment native triangle indices are invalid/duplicated");
            const auto normal = cross(vertices[b] - vertices[a], vertices[c] - vertices[a]);
            need(length(normal) > 0, "Degenerate environment native face");
            unsigned sides = 0, side = 0;
            for (unsigned axis_index = 0; axis_index < 3; ++axis_index)
            {
                const auto boundary = axis(vertices[a], axis_index);
                if (boundary == axis(vertices[b], axis_index) && boundary == axis(vertices[c], axis_index))
                {
                    side = axis_index * 2 + unsigned(boundary == axis(v.local_bounds.maximum, axis_index));
                    ++sides;
                    need(axis(normal, axis_index) * (side % 2 ? 1 : -1) > 0,
                         "Environment native face winding is inward");
                }
            }
            need(sides == 1, "Environment triangle is not a source box face");
            ++face_counts[side];
            twice_area[side] += length(normal);
        }
        for (unsigned side = 0; side < 6; ++side)
        {
            const unsigned a = side / 2, u = (a + 1) % 3, w = (a + 2) % 3;
            const auto expected = 2 * (axis(v.local_bounds.maximum, u) - axis(v.local_bounds.minimum, u)) *
                                  (axis(v.local_bounds.maximum, w) - axis(v.local_bounds.minimum, w));
            need(face_counts[side] == 2 && twice_area[side] == expected,
                 "Environment native face coverage differs from source box area");
        }
    }
}
}
bool bind_source_environment_box_volumes(const Document &source, std::string_view sha,
                                         std::vector<SourceEnvironmentVolume> &output, std::string &error,
                                         SourceEnvironmentVolumeOptions o)
{
    error.clear();
    try
    {
        options(o);
        need(sha.size() == 64 && sha.find_first_not_of("0123456789abcdef") == std::string_view::npos,
             "Environment source SHA256 invalid");
        std::vector<SourceEnvironmentVolume> out;
        std::set<ObjectId> entities;
        for (const auto &entity : source.entities)
        {
            if (entity.property("classname") != "light_environment_volume")
                continue;
            need(out.size() < o.maximum_volumes && entity.id && entities.insert(entity.id).second,
                 "Duplicate/excessive source environment volumes");
            need(entity.property("_resource_import_sha256") == sha, "Environment volume source provenance differs");
            need(entity.property("model").empty(),
                 "Source environment volume already has a model binding; conversion required");
            SourceEnvironmentVolume volume;
            volume.entity = entity.id;
            volume.environment_index = index(entity.property("lightEnvironmentIndex"));
            volume.origin = point(entity.property("origin"));
            for (double value : {volume.origin.x, volume.origin.y, volume.origin.z})
                need(double(float(value)) == value, "Environment origin requires explicit float32 conversion");
            need(entity.property("angles").empty() || entity.property("angles") == "0 0 0",
                 "Rotated source environment volume is outside the measured query-submodel profile");
            volume.local_bounds = {point(entity.property("*trigger_bounds_mins")),
                                   point(entity.property("*trigger_bounds_maxs"))};
            std::map<std::size_t, SourceEnvironmentPlane> planes;
            std::set<std::string> keys;
            for (const auto &[key, value] : entity.properties)
            {
                need(keys.insert(key).second, "Duplicate source environment key");
                constexpr std::string_view prefix = "*trigger_brush_0_plane_";
                if (key.starts_with(prefix))
                {
                    std::size_t at{};
                    auto tail = std::string_view(key).substr(prefix.size());
                    const auto [end, ec] = std::from_chars(tail.data(), tail.data() + tail.size(), at);
                    need(ec == std::errc{} && end == tail.data() + tail.size() && at < o.maximum_planes,
                         "Environment plane ordinal outside budget");
                    auto p = numbers(value, 4);
                    need(planes.emplace(at, SourceEnvironmentPlane{{p[0], p[1], p[2]}, p[3]}).second,
                         "Duplicate source environment plane");
                }
                else if (key.starts_with("*trigger_brush_"))
                    throw std::runtime_error(
                        "Multiple/unsupported environment brush groups require convex compilation");
            }
            need(!planes.empty(), "Source environment volume has no retained halfspaces");
            for (const auto &[at, p] : planes)
            {
                need(at == volume.planes.size(), "Sparse source environment plane sequence");
                volume.planes.push_back(p);
            }
            volume.maximum_box_corner_violation = box_equivalence(volume);
            need(
                box_admitted(volume, o),
                "Environment source halfspace cuts the box; preserve convex planes or explicitly admit a bounded "
                "analysis error");
            volume.source_properties = entity;
            out.push_back(std::move(volume));
        }
        output = std::move(out);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool emit_source_environment_box_submodels(std::span<const SourceEnvironmentVolume> volumes, bsp::Container &image,
                                           SourceEnvironmentVolumeAssembly &output, std::string &error,
                                           SourceEnvironmentVolumeOptions o)
{
    error.clear();
    try
    {
        options(o);
        need(image.version == 47 && image.lumps[14].bytes.size() >= 64 && image.lumps[14].bytes.size() % 64 == 0 &&
                 image.lumps[18].bytes.size() % 64 == 0 && image.lumps[19].bytes.size() % 4 == 0,
             "Environment requires a complete native source-analysis model/collision container");
        need(volumes.size() <= o.maximum_volumes && image.lumps[17].bytes.size() >= 8,
             "Environment volume property0 is unavailable");
        Bytes models = image.lumps[14].bytes, nodes = image.lumps[18].bytes, leaves = image.lumps[19].bytes;
        SourceEnvironmentVolumeAssembly result;
        result.admitted_halfspace_error_budget = o.halfspace_error_budget;
        std::set<ObjectId> seen;
        for (const auto &v : volumes)
        {
            need(v.entity && seen.insert(v.entity).second && box_admitted(v, o),
                 "Environment volume no longer matches admitted source halfspaces");
            need(models.size() / 64 < 65536 && nodes.size() / 64 < 0x1000000 && leaves.size() / 4 < 0x1000000,
                 "Environment native model/node/leaf address exceeds bounded native fields");
            WaterCollisionLeaf leaf;
            std::string why;
            if (!compile_water_collision_box(v.local_bounds, 0, leaf, why))
                throw std::runtime_error(why);
            const auto model = std::uint32_t(models.size() / 64), root = std::uint32_t(nodes.size() / 64),
                       first = std::uint32_t(leaves.size() / 4);
            leaves.insert(leaves.end(), leaf.bytes.begin(), leaf.bytes.end());
            while (leaves.size() % 4)
                leaves.push_back(0);
            const auto at = nodes.size();
            nodes.resize(at + 64);
            float quantum = 1;
            double radius = 1;
            for (double n : {v.local_bounds.minimum.x, v.local_bounds.minimum.y, v.local_bounds.minimum.z,
                             v.local_bounds.maximum.x, v.local_bounds.maximum.y, v.local_bounds.maximum.z})
                radius = std::max(radius, std::abs(n));
            while (double(quantum) * 32000 < radius)
                quantum *= 2;
            for (unsigned a = 0; a < 3; ++a)
            {
                const auto lo = int(std::floor(axis(v.local_bounds.minimum, a) / quantum)),
                           hi = int(std::ceil(axis(v.local_bounds.maximum, a) / quantum));
                need(lo >= -32768 && hi <= 32767, "Environment query node quantization exceeds signed16");
                const auto p = at + a * 16;
                nodes[p] = std::uint8_t(lo);
                nodes[p + 1] = std::uint8_t(std::uint16_t(lo) >> 8);
                nodes[p + 8] = std::uint8_t(hi);
                nodes[p + 9] = std::uint8_t(std::uint16_t(hi) >> 8);
            }
            put(nodes, at + 48, first << 8);
            put(nodes, at + 56, 0x18);
            put(nodes, at + 60, 0x11);
            native_point(models, v.local_bounds.minimum);
            native_point(models, v.local_bounds.maximum);
            for (unsigned n = 0; n < 6; ++n)
                word(models, 0);
            put(models, model * 64 + 32, root);
            native_point(models, {0, 0, 0});
            word(models, std::bit_cast<std::uint32_t>(quantum / 65536));
            Entity runtime = v.source_properties;
            runtime.properties.erase(std::remove_if(runtime.properties.begin(), runtime.properties.end(),
                                                    [](const auto &pair) {
                                                        return pair.first.starts_with("_resource_") ||
                                                               pair.first.starts_with("*trigger_");
                                                    }),
                                     runtime.properties.end());
            runtime.set_property("origin", text(v.origin));
            runtime.set_property("model", "*" + std::to_string(model));
            result.volumes.push_back(v);
            result.runtime_entities.push_back(std::move(runtime));
            result.model_indices.push_back(model);
        }
        need(nodes.size() <= 0x1000000ull * 64 && leaves.size() <= 0x1000000ull * 4 && models.size() <= 65536ull * 64,
             "Environment staged collision streams exceed budgets");
        verify(image, models, nodes, leaves, volumes, o);
        // LevelInfo +32 counts the leading model rows with data, which now include the volumes.
        auto level = image.lumps[123].bytes;
        put(level, level_model_count, bsp::tf2_visibility::models_with_data(models));
        image.lumps[123].bytes = std::move(level);
        image.lumps[14].bytes = std::move(models);
        image.lumps[18].bytes = std::move(nodes);
        image.lumps[19].bytes = std::move(leaves);
        output = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_source_environment_box_submodels(const bsp::Container &before, const bsp::Container &after,
                                               std::span<const SourceEnvironmentVolume> volumes, std::string &error,
                                               SourceEnvironmentVolumeOptions o)
{
    error.clear();
    try
    {
        options(o);
        need(before.version == after.version && before.map_revision == after.map_revision &&
                 before.max_lump == after.max_lump,
             "Environment assembly changed BSP header");
        for (unsigned id = 0; id < 128; ++id)
        {
            need(before.lumps[id].version == after.lumps[id].version &&
                     before.lumps[id].four_cc == after.lumps[id].four_cc,
                 "Environment assembly changed a lump descriptor");
            if (id == 123)
            {
                auto level = before.lumps[id].bytes;
                put(level, level_model_count, bsp::tf2_visibility::models_with_data(after.lumps[14].bytes));
                need(level == after.lumps[id].bytes, "Environment assembly changed LevelInfo beyond its model count");
            }
            else if (id != 14 && id != 18 && id != 19)
                need(before.lumps[id].bytes == after.lumps[id].bytes, "Environment assembly changed nonowned data");
        }
        verify(before, after.lumps[14].bytes, after.lumps[18].bytes, after.lumps[19].bytes, volumes, o);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
