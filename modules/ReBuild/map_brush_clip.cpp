// Original plane-based brush clipping; no third-party clipping implementation.
#include "modules/ReBuild/map_brush_clip.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>
namespace rsr::map
{
namespace
{
bool finite_clip(Vec3 p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
           std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}) <= 1e7;
}
bool material_clip(std::string_view text)
{
    if (text.empty() || text.size() > 4096)
        return false;
    for (unsigned char c : text)
        if (c <= 32 || c == '"' || c == '{' || c == '}' || c == '(' || c == ')' || c == '[' || c == ']')
            return false;
    return text.find("//") == text.npos && text.find("/*") == text.npos;
}
constexpr double epsilon = 1e-5;
// Staging memory comes from the RAM available now; plane work is bounded by the brush plane limit.
std::size_t clip_memory()
{
    return std::size_t(
        (std::min<std::uint64_t>)(rsr::available_physical_memory(), (std::numeric_limits<std::size_t>::max)()));
}
void charge_clip(std::size_t &bytes, std::size_t limit, std::size_t count, std::size_t stride = 1)
{
    if (bytes > limit || count > (limit - bytes) / stride)
        throw std::runtime_error("Brush clip staging exceeds the available memory");
    bytes += count * stride;
}
std::size_t brush_work(std::size_t faces)
{
    if (faces < brush_min_planes)
        throw std::runtime_error("Brush clipping requires at least " + std::to_string(brush_min_planes) + " planes");
    // 3 (f+1)^4 / 6, saturated so a brush with more planes than the work budget fails admission.
    constexpr auto most = (std::numeric_limits<std::size_t>::max)();
    std::size_t work = 3, side = faces + 1;
    for (int i = 0; i < 4; ++i)
    {
        if (work > most / side)
            return most;
        work *= side;
    }
    return work / 6;
}
}
bool clip_brush(const Brush &source, const BrushClipOptions &options, Brush &output, std::string &error)
{
    error.clear();
    try
    {
        if (!finite_clip(options.normal) || !std::isfinite(options.distance) || std::abs(options.distance) > 1e7 ||
            !material_clip(options.cap_material))
            throw std::runtime_error("Clip plane or cap material is invalid");
        auto magnitude = length(options.normal);
        if (magnitude < 1e-8 || !std::isfinite(magnitude))
            throw std::runtime_error("Clip plane needs a nonzero normal");
        auto n = options.normal * (1 / magnitude);
        auto distance = options.distance / magnitude;
        if (!options.keep_negative)
        {
            n = n * -1;
            distance = -distance;
        }
        brush_work(source.faces.size());
        std::vector<FacePolygon> original;
        if (!polygons(source, original, error))
            return false;
        double low = INFINITY, high = -INFINITY;
        for (const auto &face : original)
            for (auto point : face.vertices)
            {
                auto side = dot(n, point) - distance;
                low = std::min(low, side);
                high = std::max(high, side);
            }
        if (high <= epsilon)
            return false;
        if (low >= -epsilon)
            throw std::runtime_error("Clip would erase the complete brush; use Delete explicitly");
        Brush staged;
        staged.id = source.id;
        std::vector<Vec3> intersections;
        for (const auto &face : original)
        {
            std::vector<Vec3> clipped;
            auto previous = face.vertices.back();
            auto previous_side = dot(n, previous) - distance;
            for (auto current : face.vertices)
            {
                auto side = dot(n, current) - distance;
                if ((previous_side < 0 && side > 0) || (previous_side > 0 && side < 0))
                {
                    auto point = previous + (current - previous) * (previous_side / (previous_side - side));
                    clipped.push_back(point);
                    if (std::none_of(intersections.begin(), intersections.end(),
                                     [&](Vec3 p) { return length(p - point) < epsilon; }))
                        intersections.push_back(point);
                }
                if (side <= 0)
                {
                    clipped.push_back(current);
                    if (std::abs(side) <= epsilon &&
                        std::none_of(intersections.begin(), intersections.end(),
                                     [&](Vec3 p) { return length(p - current) < epsilon; }))
                        intersections.push_back(current);
                }
                previous = current;
                previous_side = side;
            }
            Vec3 area{};
            if (clipped.size() >= 3)
                for (std::size_t j = 1; j + 1 < clipped.size(); ++j)
                    area = area + cross(clipped[j] - clipped[0], clipped[j + 1] - clipped[0]);
            if (length(area) > 1e-7)
                staged.faces.push_back(source.faces[face.face_index]);
        }
        Face cap;
        cap.material = options.cap_material;
        bool cap_ready = false;
        if (intersections.size() >= 3)
            for (std::size_t j = 1; j + 1 < intersections.size(); ++j)
            {
                auto a = intersections[0], b = intersections[j], c = intersections[j + 1];
                auto normal = cross(c - a, b - a);
                if (length(normal) <= 1e-7)
                    continue;
                if (dot(normal, n) < 0)
                    std::swap(b, c);
                cap.points = {a, b, c};
                cap_ready = true;
                break;
            }
        if (!cap_ready)
            throw std::runtime_error("Clip produces an ambiguous or collapsed cap");
        staged.faces.push_back(std::move(cap));
        std::vector<FacePolygon> checked;
        if (!polygons(staged, checked, error))
            return false;
        for (const auto &face : checked)
            for (auto point : face.vertices)
                if (!finite_clip(point) || dot(n, point) > distance + 1e-4)
                    throw std::runtime_error("Clipped brush exceeds coordinate or plane precision limits");
        // Refuse cuts which would disappear or invert in native float coordinates.
        for (const auto &face : checked)
        {
            auto a = face.vertices[0];
            Vec3 area{}, original_area{};
            for (std::size_t j = 1; j + 1 < face.vertices.size(); ++j)
            {
                original_area = original_area + cross(face.vertices[j] - a, face.vertices[j + 1] - a);
                auto fp = [](Vec3 p) {
                    return Vec3{double(float(p.x)), double(float(p.y)), double(float(p.z))};
                };
                area = area + cross(fp(face.vertices[j]) - fp(a), fp(face.vertices[j + 1]) - fp(a));
            }
            if (length(area) <= 1e-7 || dot(area, original_area) <= 0)
                throw std::runtime_error("Clip collapses or inverts a face at engine float precision");
        }
        output = std::move(staged);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool clip_selected_brushes(Editor &editor, const BrushClipOptions &options, std::string &error)
{
    error.clear();
    if (editor.selection().empty())
    {
        error = "Select one or more individual brushes to clip";
        return false;
    }
    std::set<ObjectId> wanted(editor.selection().begin(), editor.selection().end());
    std::size_t count = 0;
    for (const auto &entity : editor.document().entities)
        for (const auto &brush : entity.brushes)
            count += wanted.contains(brush.id);
    if (count != wanted.size())
    {
        error = "Clip supports individual brushes only; select brush entries instead of entities or terrain";
        return false;
    }
    try
    {
        const auto limit = clip_memory();
        std::size_t bytes = 1024 * 1024, work = 0;
        charge_clip(bytes, limit, editor.document().entities.capacity(), sizeof(Entity));
        charge_clip(bytes, limit, editor.document().terrains.capacity(), sizeof(TerrainMesh));
        for (const auto &entity : editor.document().entities)
        {
            charge_clip(bytes, limit, entity.properties.capacity(), sizeof(std::pair<std::string, std::string>));
            for (const auto &property : entity.properties)
            {
                charge_clip(bytes, limit, property.first.capacity());
                charge_clip(bytes, limit, property.second.capacity());
                charge_clip(bytes, limit, 128);
            }
            charge_clip(bytes, limit, entity.brushes.capacity(), sizeof(Brush));
            for (const auto &brush : entity.brushes)
            {
                charge_clip(bytes, limit, brush.faces.capacity(), sizeof(Face));
                for (const auto &face : brush.faces)
                    charge_clip(bytes, limit, face.material.capacity() + 64);
                if (wanted.contains(brush.id))
                {
                    const auto add = brush_work(brush.faces.size());
                    work = add > (std::numeric_limits<std::size_t>::max)() - work
                               ? (std::numeric_limits<std::size_t>::max)()
                               : work + add;
                }
            }
        }
        for (const auto &terrain : editor.document().terrains)
        {
            charge_clip(bytes, limit, terrain.vertices.capacity(), sizeof(TerrainVertex));
            charge_clip(bytes, limit, terrain.triangles.capacity(), sizeof(TerrainTriangle));
            charge_clip(bytes, limit, terrain.materials.capacity(), sizeof(std::string));
            for (const auto &material : terrain.materials)
                charge_clip(bytes, limit, material.capacity() + 64);
        }
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
    // Editor's bounded undo admission validates the complete staged document.
    auto staged = editor.document();
    bool changed = false;
    for (auto &entity : staged.entities)
        for (auto &brush : entity.brushes)
            if (wanted.contains(brush.id))
            {
                Brush next;
                if (clip_brush(brush, options, next, error))
                {
                    brush = std::move(next);
                    changed = true;
                }
                else if (!error.empty())
                    return false;
            }
    if (!changed)
        return false;
    return editor.apply_document(std::move(staged), error);
}
}
