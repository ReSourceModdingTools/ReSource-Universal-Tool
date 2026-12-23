#include "formats/map_lighting_volumes.hpp"
#include "formats/map_cubemap_projection.hpp"
#include "formats/rb_triggers_profile.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "modules/ReBuild/map_brush_collision.hpp"
#include "modules/ReBuild/map_entity_io_partition.hpp"
#include "modules/ReBuild/map_water_candidate_validate.hpp"
#include "modules/ReBuild/rb_compile_lumps_s3.hpp"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <stdexcept>
namespace rsr::map::bsp
{
namespace
{
constexpr std::string_view cubemap_class = "env_cubemap", cubemap_volume_class = "envmap_volume",
                           stream_hint_class = "stream_hint_point", probe_volume_class = "light_probe_volume";
constexpr std::size_t parent_row_bytes = 28; // LightProbeParent, lump 0x04
// A point this close to a side counts as inside, so a prop that sits on the volume's floor is held by it.
constexpr double side_tolerance = 1. / 32;

void grow(CompileBounds &bounds, Vec3 p, bool first)
{
    if (first)
        bounds = {p, p};
    bounds.minimum = {std::min(bounds.minimum.x, p.x), std::min(bounds.minimum.y, p.y), std::min(bounds.minimum.z, p.z)};
    bounds.maximum = {std::max(bounds.maximum.x, p.x), std::max(bounds.maximum.y, p.y), std::max(bounds.maximum.z, p.z)};
}
// The convex pieces of a volume: its brushes, else the plane or collision keys an imported map has instead.
void volume_shape(const Entity &entity, CubemapVolume &out)
{
    bool first = true;
    if (!entity.brushes.empty())
    {
        for (const auto &brush : entity.brushes)
        {
            std::vector<FacePolygon> sides;
            std::string why;
            if (!polygons(brush, sides, why))
                throw std::runtime_error("brush " + std::to_string(brush.id) + ": " + why);
            for (const auto &side : sides)
                for (const auto &v : side.vertices)
                    grow(out.bounds, v, first), first = false;
            auto &planes = out.convexes.emplace_back();
            for (const auto &face : brush.faces)
            {
                const auto n = normalized(cross(face.points[2] - face.points[0], face.points[1] - face.points[0]));
                planes.push_back({n, dot(n, face.points[0])});
            }
        }
    }
    else
    {
        std::vector<std::uint8_t> collision;
        std::string why;
        CompileBounds local;
        if (!(has_trigger_planes(entity) ? encode_trigger_halfspaces(entity, collision, local, why)
                                         : collision::entity_block(entity.properties, collision, why)))
            throw std::runtime_error(why.empty() ? "it has no brush" : why);
        std::vector<TriggerHull> hulls;
        if (!decode_trigger_collision(collision, hulls, why))
            throw std::runtime_error(why);
        const auto origin = entity.origin();
        for (const auto &hull : hulls)
        {
            for (const auto &v : hull.vertices)
                grow(out.bounds, v + origin, first), first = false;
            auto &planes = out.convexes.emplace_back();
            for (const auto &face : hull.faces)
            {
                const auto a = hull.vertices.at(face[0]), b = hull.vertices.at(face[1]), c = hull.vertices.at(face[2]);
                const auto n = normalized(cross(b - a, c - a));
                planes.push_back({n, dot(n, a + origin)});
            }
        }
    }
    if (first)
        throw std::runtime_error("it has no brush");
    const auto size = out.bounds.maximum - out.bounds.minimum;
    out.size = size.x * size.y * size.z;
}
bool holds(const CubemapVolume &volume, Vec3 p)
{
    const auto &lo = volume.bounds.minimum, &hi = volume.bounds.maximum;
    if (p.x < lo.x - side_tolerance || p.y < lo.y - side_tolerance || p.z < lo.z - side_tolerance ||
        p.x > hi.x + side_tolerance || p.y > hi.y + side_tolerance || p.z > hi.z + side_tolerance)
        return false;
    return std::any_of(volume.convexes.begin(), volume.convexes.end(), [&](const auto &planes) {
        return std::all_of(planes.begin(), planes.end(), [&](const auto &plane) {
            return dot(plane.normal, p) - plane.distance <= side_tolerance;
        });
    });
}
std::array<std::int32_t, 3> row_position(std::span<const std::uint8_t> rows, std::size_t row)
{
    std::array<std::int32_t, 3> at;
    std::memcpy(at.data(), rows.data() + row * s3_lumps::cube_row_bytes, sizeof at);
    return at;
}
void need(bool good, const std::string &why)
{
    if (!good)
        throw std::runtime_error(why);
}
}

std::vector<CubemapVolume> resolve_cubemap_volumes(const Document &document, std::span<const std::uint8_t> sample_rows,
                                                   LightingVolumeProblems &problems)
{
    std::vector<CubemapVolume> out;
    if (std::none_of(document.entities.begin(), document.entities.end(),
                     [](const Entity &e) { return e.property("classname") == cubemap_volume_class; }))
        return out;
    if (sample_rows.empty())
    {
        // One finding for the build, not one for each volume.
        const auto first = std::find_if(document.entities.begin(), document.entities.end(),
                                        [](const Entity &e) { return e.property("classname") == cubemap_volume_class; });
        problems.emplace_back(first->id, "The envmap_volume entities are not used: this build has no captured cubemaps. "
                                         "Fix: turn on baked lighting and build from the editor.");
        return out;
    }
    const auto rows = cubemap_entity_rows(document, sample_rows);
    std::vector<bool> placed(sample_rows.size() / s3_lumps::cube_row_bytes);
    for (const auto &[entity, row] : rows)
        placed[row] = true;
    std::map<std::string, std::vector<const Entity *>> named;
    for (const auto &entity : document.entities)
        if (const auto name = entity.property("targetname"); entity.property("classname") == cubemap_class && !name.empty())
            named[name].push_back(&entity);
    for (const auto &entity : document.entities)
    {
        if (entity.property("classname") != cubemap_volume_class)
            continue;
        try
        {
            CubemapVolume volume;
            volume.entity = entity.id;
            const auto target = entity.property("target");
            need(!target.empty(), "set target to the name of an env_cubemap");
            if (const auto cube = named.find(target); cube != named.end())
            {
                need(cube->second.size() == 1, std::to_string(cube->second.size()) + " env_cubemaps are named " + target);
                const auto row = rows.find(cube->second.front()->id);
                need(row != rows.end(), "the cubemap samples of this build have no cubemap at the position of " + target);
                volume.row = row->second;
            }
            else
            {
                // A shipped map keeps the row of its own samples file and no env_cubemap. The row counts only while no
                // env_cubemap of this map owns it.
                const auto text = entity.property("cubeMapIndex");
                const auto *end = text.data() + text.size();
                const auto read = std::from_chars(text.data(), end, volume.row);
                need(!text.empty() && read.ec == std::errc{} && read.ptr == end && volume.row < placed.size() &&
                         !placed[volume.row],
                     "no env_cubemap is named " + target);
            }
            volume.cube = row_position(sample_rows, volume.row);
            if (const auto text = entity.property("priority"); !text.empty())
            {
                const auto *end = text.data() + text.size();
                const auto read = std::from_chars(text.data(), end, volume.priority);
                need(read.ec == std::errc{} && read.ptr == end && std::isfinite(volume.priority),
                     "priority must be a number");
            }
            volume_shape(entity, volume);
            out.push_back(std::move(volume));
        }
        catch (const std::exception &e)
        {
            problems.emplace_back(entity.id, "This envmap_volume is not used, so things inside it reflect the nearest "
                                             "cubemap: " + std::string(e.what()) + ".");
        }
    }
    return out;
}
std::optional<std::size_t> cubemap_volume_row(const Container &image, Vec3 point, std::size_t rows)
{
    if (!image.cubemap_volumes)
        return {};
    const auto &samples = image.lumps[0x2a].bytes;
    rows = std::min(rows, samples.size() / s3_lumps::cube_row_bytes);
    const CubemapVolume *best = nullptr;
    for (const auto &volume : *image.cubemap_volumes)
    {
        // The rows were resolved from the samples the build was given; lump 0x2A must still hold that cubemap there.
        if (volume.row >= rows || row_position(samples, volume.row) != volume.cube)
            continue;
        if (best && (volume.priority < best->priority || (volume.priority == best->priority && volume.size >= best->size)))
            continue;
        if (holds(volume, point))
            best = &volume;
    }
    return best ? std::optional(best->row) : std::nullopt;
}
std::uint8_t mesh_cubemap_row(const Container &image, const float (&center)[3])
{
    if (const auto row = cubemap_volume_row(image, {center[0], center[1], center[2]}, mesh_cubemap_none))
        return std::uint8_t(*row);
    return mesh_cubemap_row(image.lumps[0x2a].bytes, center);
}

std::vector<StreamHint> collect_stream_hints(const Document &document)
{
    std::vector<StreamHint> out;
    for (const auto &entity : document.entities)
    {
        if (entity.property("classname") != stream_hint_class)
            continue;
        StreamHint hint{entity.id, entity.origin(), {}};
        for (const auto &row : entity.properties)
            if (row.first != "classname" && row.first != "origin")
                hint.keys.push_back(row);
        out.push_back(std::move(hint));
    }
    return out;
}

bool compile_only_volume(const Entity &entity)
{
    auto kind = entity.property("classname");
    std::transform(kind.begin(), kind.end(), kind.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return entity_io::partition_profile().compile_only(kind) && rb_class_is_s3("non_solid_volume", kind);
}
void bind_brush_parents(TriggerCompileInput &input, std::span<const BrushParent> parents,
                        LightingVolumeProblems &problems)
{
    for (auto &volume : input.volumes)
    {
        const auto kind = volume.properties.property("classname");
        const auto *classes = rb_triggers::trigger_profile().brush_parent_classes(kind);
        if (!classes)
            continue;
        // A row number from another build names another model here.
        std::erase_if(volume.properties.properties, [](const auto &row) { return row.first == "parentBrushModel"; });
        const auto name = volume.properties.property("parentname");
        const auto parent = std::find_if(parents.begin(), parents.end(), [&](const BrushParent &p) {
            return !name.empty() && p.name == name && std::find(classes->begin(), classes->end(), p.classname) != classes->end();
        });
        if (parent != parents.end())
        {
            volume.properties.set_property("parentBrushModel", "*" + std::to_string(parent->row));
            continue;
        }
        std::string wanted;
        for (const auto choice : *classes)
            wanted += (wanted.empty() ? "" : " or ") + std::string(choice);
        problems.emplace_back(volume.entity, "This " + kind + " does nothing in the game: " +
                                                 (name.empty() ? "it has no parentname" : "no " + wanted + " with a shape is named " + name) +
                                                 ". Fix: set parentname to the name of a " + wanted + ".");
    }
}
bool check_probe_parents(const Container &image, std::string &error)
{
    error.clear();
    const auto &parents = image.lumps[0x04].bytes;
    if (parents.empty())
        return true;
    const auto fail = [&](const std::string &why) {
        error = "Light probe parent rows: " + why;
        return false;
    };
    const auto word = [&](std::size_t at) {
        std::uint32_t v;
        std::memcpy(&v, parents.data() + at, sizeof v);
        return v;
    };
    const auto rows = parents.size() / parent_row_bytes, models = image.lumps[0x0e].bytes.size() / 64;
    if (parents.size() % parent_row_bytes || rows > models)
        return fail(std::to_string(parents.size()) + " bytes for " + std::to_string(models) + " brush models");
    const auto refs = image.lumps[0x68].bytes.size() / 20, nodes = image.lumps[0x67].bytes.size() / 8;
    for (std::size_t row = 0; row < rows; ++row)
    {
        const auto at = row * parent_row_bytes;
        const auto model = word(at);
        const bool unused = row && model == ~0u &&
                            std::all_of(parents.begin() + std::ptrdiff_t(at + 4),
                                        parents.begin() + std::ptrdiff_t(at + parent_row_bytes),
                                        [](auto byte) { return byte == 0; });
        if (!unused && (model != row || word(at + 16) != refs || word(at + 20) != 0 || word(at + 24) != nodes))
            return fail("row " + std::to_string(row) + " names model " + std::to_string(std::int32_t(model)) + ", " +
                        std::to_string(word(at + 16)) + " of " + std::to_string(refs) + " references and " +
                        std::to_string(word(at + 24)) + " of " + std::to_string(nodes) + " tree nodes");
    }
    return true;
}
void keep_probe_parents(Container &image, std::size_t models)
{
    auto &parents = image.lumps[0x04].bytes;
    parents.resize(std::min(parents.size(), models * parent_row_bytes));
}
bool append_probe_parents(std::span<const TriggerVolume> volumes, Container &image, std::string &error)
{
    error.clear();
    try
    {
        auto parents = image.lumps[0x04].bytes;
        if (parents.empty())
            return true;
        const auto word = [&](std::size_t at) {
            std::uint32_t v;
            std::memcpy(&v, parents.data() + at, sizeof v);
            return v;
        };
        need(parents.size() % parent_row_bytes == 0 && word(0) == 0, "The light probe parent rows do not start with the world");
        const auto models = image.lumps[0x0e].bytes.size() / 64;
        const std::vector<std::uint8_t> world(parents.begin(), parents.begin() + parent_row_bytes);
        for (const auto &volume : volumes)
        {
            const auto &entity = volume.properties;
            const auto parent = entity.property("parentBrushModel");
            if (entity.property("classname") != probe_volume_class || parent.size() < 2 || parent[0] != '*')
                continue;
            std::uint32_t model{};
            const auto *end = parent.data() + parent.size();
            const auto read = std::from_chars(parent.data() + 1, end, model);
            need(read.ec == std::errc{} && read.ptr == end && model < models,
                 "light_probe_volume " + std::to_string(volume.entity) + " names brush model " + parent +
                     ", which the map does not have");
            // Rows are indexed by brush model. A model without probes of its own has -1 and zeros, as in stock maps.
            while (parents.size() / parent_row_bytes <= model)
            {
                parents.insert(parents.end(), 4, 0xff);
                parents.insert(parents.end(), parent_row_bytes - 4, 0);
            }
            const auto at = parents.begin() + std::ptrdiff_t(model * parent_row_bytes);
            std::copy(world.begin(), world.end(), at);
            std::memcpy(&*at, &model, sizeof model);
        }
        image.lumps[0x04].bytes = std::move(parents);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
