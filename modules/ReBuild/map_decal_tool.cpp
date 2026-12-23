// Editable world projection and the standalone planar primitive.
#include "formats/map_decal_tool.hpp"
#include <algorithm>
#include <cmath>

namespace rsr::map
{
namespace
{
bool finite(Vec3 p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}
bool bounded(Vec3 p)
{
    return finite(p) && std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}) <= 1e7;
}
bool material_name(std::string_view text)
{
    if (text.empty() || text.size() > 4096)
        return false;
    for (unsigned char c : text)
        if (c <= 32 || c == '"' || c == '{' || c == '}' || c == '(' || c == ')' || c == '[' || c == ']')
            return false;
    return text.find("//") == text.npos && text.find("/*") == text.npos;
}
TerrainPoint point(Vec3 p)
{
    return {p.x, p.y, p.z};
}
Vec3 renderer_position(Vec3 p)
{
    return {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
}
}
#include "map_decal_projection.inl"
bool generate_decal_mesh(Vec3 hit, Vec3 surface_normal, const DecalOptions &options, TerrainMesh &output,
                         std::string &error)
{
    error.clear();
    auto fail = [&](const char *why) {
        error = why;
        return false;
    };
    if (!bounded(hit) || !finite(surface_normal))
        return fail("Decal hit point or surface normal is nonfinite or outside the editor range");
    const double normal_length = std::hypot(surface_normal.x, surface_normal.y, surface_normal.z);
    if (!std::isfinite(normal_length) || normal_length < 1e-12)
        return fail("Decal placement needs a nonzero surface normal");
    // Upper size is bounded only by the editor coordinate range (corner check below).
    if (!std::isfinite(options.width) || !std::isfinite(options.height) || options.width < .001 ||
        options.height < .001)
        return fail("Decal width and height must be finite and at least 0.001 map units");
    if (!std::isfinite(options.rotation_degrees) || !std::isfinite(options.surface_offset) ||
        options.surface_offset < 0 || options.surface_offset > 16)
        return fail("Decal rotation must be finite and surface offset must be 0..16 map units");
    if (!material_name(options.material))
        return fail(
            "Choose a nonempty decal material path without whitespace, controls or map delimiters (maximum 4096 "
            "bytes)");
    const auto normal = surface_normal * (1 / normal_length);
    // Choosing an axis away from the normal avoids an unstable tangent at poles.
    const auto reference = std::abs(normal.z) > .9 ? Vec3{0, 1, 0} : Vec3{0, 0, 1};
    const auto tangent = normalized(cross(reference, normal));
    const auto bitangent = cross(normal, tangent);
    const double radians = std::remainder(options.rotation_degrees, 360.) * .017453292519943295769;
    const auto u = (tangent * std::cos(radians) + bitangent * std::sin(radians)) * (options.width * .5);
    const auto v = (bitangent * std::cos(radians) - tangent * std::sin(radians)) * (options.height * .5);
    const auto center = hit + normal * options.surface_offset;
    const std::array<Vec3, 4> positions = {center - u - v, center + u - v, center + u + v, center - u + v};
    for (auto p : positions)
        if (!bounded(p))
            return fail("Decal corners exceed the editor coordinate range");
    auto a = renderer_position(positions[0]), b = renderer_position(positions[1]), c = renderer_position(positions[2]);
    if (length(cross(b - a, c - a)) < 1e-10)
        return fail("Decal dimensions collapse at the viewport's floating-point precision; increase its size");
    TerrainMesh staged;
    staged.kind = TerrainMeshKind::Decal;
    staged.materials = {options.material};
    const std::array<std::array<double, 2>, 4> uv = {{{0, 1}, {1, 1}, {1, 0}, {0, 0}}};
    for (std::size_t i = 0; i < positions.size(); ++i)
        staged.vertices.push_back({point(positions[i]), uv[i], point(normal)});
    staged.triangles = {{{0, 1, 2}, 0}, {{0, 2, 3}, 0}};
    if (!validate_terrain(staged, error))
        return false;
    output = std::move(staged);
    return true;
}
}
