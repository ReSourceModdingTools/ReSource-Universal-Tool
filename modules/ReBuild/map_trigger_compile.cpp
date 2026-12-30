#include "formats/rb_triggers_io.hpp"
#include "formats/map_entity_output.hpp"
#include "foundation/core.hpp"
#include "modules/ReBuild/map_entity_io_partition.hpp"
#include "formats/rb_triggers_io.hpp"
// Original collision-only trigger context writer; no inherited compiler code.
#include "formats/map_trigger_compile.hpp"
#include "formats/map_trigger_designer.hpp"
#include "modules/ReBuild/map_brush_collision.hpp"
#include "modules/ReBuild/map_water_compile.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include "foundation/rb_profile.hpp"
#include <string_view>
#include <algorithm>
#include <bit>
#include <map>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <locale>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
namespace rsr::map::bsp
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool pass, const char *message)
{
    if (!pass)
        throw std::runtime_error(std::string(message));
}
void need(bool pass, const std::string &message)
{
    if (!pass)
        throw std::runtime_error(std::string(message));
}
std::string lower(std::string s)
{
    for (auto &c : s)
        if (c >= 'A' && c <= 'Z')
            c = char(c + 32);
    return s;
}
void word(Bytes &b, std::uint32_t n)
{
    for (unsigned i = 0; i < 4; ++i)
        b.push_back(std::uint8_t(n >> (i * 8)));
}
void put(Bytes &b, std::size_t p, std::uint32_t n)
{
    for (unsigned i = 0; i < 4; ++i)
        b.at(p + i) = std::uint8_t(n >> (i * 8));
}
void real(Bytes &b, double v)
{
    word(b, std::bit_cast<std::uint32_t>(float(v)));
}
void point(Bytes &b, Vec3 v)
{
    real(b, v.x);
    real(b, v.y);
    real(b, v.z);
}
std::string vector_text(Vec3 v)
{
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(17) << v.x << ' ' << v.y << ' ' << v.z;
    return s.str();
}
void admit_document(const Document &source)
{
    // Staging estimate bounded by the RAM currently available, not by fixed counts.
    const auto available = rsr::available_physical_memory();
    const std::size_t maximum =
        available ? std::size_t(std::min<std::uint64_t>(available, (std::numeric_limits<std::size_t>::max)()))
                  : (std::numeric_limits<std::size_t>::max)();
    std::size_t bytes = sizeof(Document);
    auto add = [&](std::size_t count, std::size_t width) {
        need(width && bytes <= maximum && count <= (maximum - bytes) / width,
             "Trigger staging needs more memory than is available; split the document before compiling");
        bytes += count * width;
    };
    add(source.entities.size(), sizeof(Entity));
    add(source.terrains.size(), sizeof(TerrainMesh));
    for (const auto &entity : source.entities)
    {
        add(entity.properties.size(), sizeof(std::pair<std::string, std::string>));
        add(entity.brushes.size(), sizeof(Brush));
        for (const auto &[key, value] : entity.properties)
            add(key.size() + value.size(), 1);
        for (const auto &brush : entity.brushes)
        {
            add(brush.faces.size(), sizeof(Face));
            for (const auto &face : brush.faces)
                add(face.material.size(), 1);
        }
    }
    for (const auto &terrain : source.terrains)
    {
        add(terrain.vertices.size(), sizeof(TerrainVertex));
        add(terrain.triangles.size(), sizeof(TerrainTriangle));
        add(terrain.materials.size(), sizeof(std::string));
        for (const auto &name : terrain.materials)
            add(name.size(), 1);
    }
}
std::string base64(std::span<const std::uint8_t> bytes)
{
    constexpr char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3)
    {
        auto n = std::uint32_t(bytes[i]) << 16;
        if (i + 1 < bytes.size())
            n |= std::uint32_t(bytes[i + 1]) << 8;
        if (i + 2 < bytes.size())
            n |= bytes[i + 2];
        out += digits[n >> 18];
        out += digits[(n >> 12) & 63];
        out += i + 1 < bytes.size() ? digits[(n >> 6) & 63] : '=';
        out += i + 2 < bytes.size() ? digits[n & 63] : '=';
    }
    return out;
}
}
bool validate_trigger_staging(const Document &source, std::string &error)
{
    try
    {
        admit_document(source);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
static void wrap_trigger_leaf(CompileBounds local, std::string_view classname, const Bytes &leaf, Bytes &output)
{
    const std::string surface(rb_triggers::trigger_profile().tool_material(classname));
    need(!surface.empty(), "Trigger tool material is missing from the trigger profile");
    Bytes next(48);
    put(next, 0, 56);
    put(next, 4, 48);
    put(next, 8, 60);
    put(next, 12, 1);
    put(next, 16, 0);
    word(next, 0x400);
    word(next, 0);
    word(next, 0x00eb1280);
    next.insert(next.end(), surface.begin(), surface.end());
    next.push_back(0);
    while (next.size() % 4)
        next.push_back(0);
    const auto leaf_at = next.size();
    next.insert(next.end(), leaf.begin(), leaf.end());
    while (next.size() % 64)
        next.push_back(0);
    const auto node_at = next.size();
    next.resize(node_at + 64);
    double radius = 1;
    for (auto v :
         {local.minimum.x, local.minimum.y, local.minimum.z, local.maximum.x, local.maximum.y, local.maximum.z})
        radius = std::max(radius, std::abs(v));
    float quantum = 1;
    while (double(quantum) * 32000 < radius)
        quantum *= 2;
    const double lo[] = {local.minimum.x, local.minimum.y, local.minimum.z},
                 hi[] = {local.maximum.x, local.maximum.y, local.maximum.z};
    for (unsigned axis = 0; axis < 3; ++axis)
    {
        const auto low = static_cast<int>(std::floor(lo[axis] / quantum)),
                   high = static_cast<int>(std::ceil(hi[axis] / quantum));
        need(low >= -32768 && high <= 32767, "Trigger node quantization exceeds signed16");
        const auto p = node_at + axis * 16;
        const auto a = std::uint16_t(low), b = std::uint16_t(high);
        next[p] = std::uint8_t(a);
        next[p + 1] = std::uint8_t(a >> 8);
        next[p + 8] = std::uint8_t(b);
        next[p + 9] = std::uint8_t(b >> 8);
    }
    put(next, node_at + 56, 0x18);
    put(next, node_at + 60, 0x11);
    put(next, 20, std::uint32_t(node_at));
    put(next, 24, std::uint32_t(leaf_at));
    put(next, 28, std::uint32_t(leaf_at));
    put(next, 44, std::bit_cast<std::uint32_t>(quantum / 65536));
    output = std::move(next);
}
#include "map_trigger_convex.inl"
bool encode_trigger_collision_box(CompileBounds local, std::string_view classname, Bytes &output, std::string &error)
{
    try
    {
        need(find_trigger_class(classname) != nullptr && !rb_triggers::draft_only(classname),
             "Unsupported native trigger class");
        WaterCollisionLeaf leaf;
        need(compile_water_collision_box(local, 0, leaf, error), error);
        wrap_trigger_leaf(local, classname, leaf.bytes, output);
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
// The exact axis-aligned single box the native box encoder takes. why names the first mismatch.
bool exact_box(const Entity &entity, CompileBounds &bounds, std::string &why)
{
    if (entity.brushes.size() != 1)
    {
        why = "Native trigger profile requires exactly one axis-aligned box brush";
        return false;
    }
    if (entity.brushes[0].faces.size() != 6)
    {
        why = "Trigger brush must have six planes before polygon construction";
        return false;
    }
    std::vector<FacePolygon> faces;
    if (!polygons(entity.brushes[0], faces, why))
        return false;
    if (faces.size() != 6)
    {
        why = "Trigger brush must have six axis-aligned box faces";
        return false;
    }
    double inf = std::numeric_limits<double>::infinity();
    bounds = {{inf, inf, inf}, {-inf, -inf, -inf}};
    for (const auto &face : faces)
    {
        if (face.vertices.size() != 4)
        {
            why = "Trigger brush must have four corners on each of six faces";
            return false;
        }
        for (auto p : face.vertices)
        {
            bounds.minimum = {std::min(bounds.minimum.x, p.x), std::min(bounds.minimum.y, p.y),
                              std::min(bounds.minimum.z, p.z)};
            bounds.maximum = {std::max(bounds.maximum.x, p.x), std::max(bounds.maximum.y, p.y),
                              std::max(bounds.maximum.z, p.z)};
        }
    }
    std::set<unsigned> sides;
    for (const auto &face : faces)
    {
        unsigned axes = 0, side = 0;
        for (unsigned a = 0; a < 3; ++a)
        {
            bool all_low = true, all_high = true;
            const auto low = a == 0 ? bounds.minimum.x : a == 1 ? bounds.minimum.y : bounds.minimum.z,
                       high = a == 0 ? bounds.maximum.x : a == 1 ? bounds.maximum.y : bounds.maximum.z;
            for (auto p : face.vertices)
            {
                auto x = a == 0 ? p.x : a == 1 ? p.y : p.z;
                if (x != low && x != high)
                {
                    why = "Rotated/irregular trigger brush is not an exact axis-aligned box";
                    return false;
                }
                all_low &= x == low;
                all_high &= x == high;
            }
            if (all_low || all_high)
            {
                ++axes;
                side = a * 2 + unsigned(all_high);
            }
        }
        if (axes != 1 || !sides.insert(side).second)
        {
            why = "Trigger has duplicate or malformed box faces";
            return false;
        }
    }
    return true;
}
// World-space bounds of every brush polygon.
CompileBounds brush_bounds(const std::vector<Brush> &brushes)
{
    double inf = std::numeric_limits<double>::infinity();
    CompileBounds bounds{{inf, inf, inf}, {-inf, -inf, -inf}};
    for (const auto &brush : brushes)
    {
        std::vector<FacePolygon> faces;
        std::string why;
        need(polygons(brush, faces, why), "brush " + std::to_string(brush.id) + ": " + why);
        for (const auto &face : faces)
            for (auto p : face.vertices)
            {
                bounds.minimum = {std::min(bounds.minimum.x, p.x), std::min(bounds.minimum.y, p.y),
                                  std::min(bounds.minimum.z, p.z)};
                bounds.maximum = {std::max(bounds.maximum.x, p.x), std::max(bounds.maximum.y, p.y),
                                  std::max(bounds.maximum.z, p.z)};
            }
    }
    need(bounds.minimum.x < bounds.maximum.x && bounds.minimum.y < bounds.maximum.y &&
             bounds.minimum.z < bounds.maximum.z,
         "Trigger brushes enclose no volume");
    return bounds;
}
// Classic brush faces are world space. Write them as local outward halfspaces (the recovered KV trigger form) so
// any convex brush set compiles through encode_trigger_halfspaces.
void brush_planes(const std::vector<Brush> &brushes, Vec3 origin, Entity &output)
{
    std::erase_if(output.properties, [](const auto &row) { return row.first.starts_with("*trigger_brush_"); });
    output.brushes.clear();
    for (std::size_t b = 0; b < brushes.size(); ++b)
        for (std::size_t i = 0; i < brushes[b].faces.size(); ++i)
        {
            auto [a, p, q] = brushes[b].faces[i].points;
            auto n = normalized(cross(q - a, p - a));
            std::ostringstream value;
            value.imbue(std::locale::classic());
            value << vector_text(n) << ' ' << std::setprecision(17) << dot(n, a - origin);
            output.set_property("*trigger_brush_" + std::to_string(b) + "_plane_" + std::to_string(i), value.str());
        }
}
bool rotated_angles(const std::string &value)
{
    // Zero rotation in any spelling ("0 0 0", "0.0 0 0", empty) is the identity.
    std::istringstream input(value);
    input.imbue(std::locale::classic());
    double angle = 0;
    bool rotated = false;
    while (input >> angle)
        rotated |= angle != 0;
    return rotated || !(input.eof() || value.empty());
}
long whole_number(const std::string &text)
{
    return std::strtol(text.c_str(), nullptr, 10);
}
// The filter keys a trigger lacks when neither filter of the engine lets anything into it.
std::map<std::string, std::string> missing_filter(std::string_view kind, const std::map<std::string, std::string> &keys,
                                                  bool &closed)
{
    const auto &profile = rb_triggers::trigger_profile();
    closed = false;
    auto defaults = profile.defaults(kind);
    const auto value = [&](std::string_view key) {
        const auto found = keys.find(std::string(key));
        return found == keys.end() ? std::string() : found->second;
    };
    if (!defaults.contains(std::string(profile.filter_use_new)) || whole_number(value(profile.filter_use_new)) ||
        (unsigned(whole_number(value(profile.filter_legacy))) & profile.filter_legacy_mask))
        return {};
    closed = true;
    if (keys.contains(std::string(profile.filter_use_new))) // the author chose the old filter and left it empty
        return {};
    std::erase_if(defaults, [&](const auto &row) {
        return !row.first.starts_with(profile.filter_prefix) || keys.contains(row.first);
    });
    return defaults;
}
}
bool carries_brush_collision(const Entity &entity)
{
    if (!entity.brushes.empty() || has_trigger_planes(entity) || entity.property("*coll0").empty())
        return false;
    const auto kind = lower(entity.property("classname"));
    return !kind.empty() && kind != "worldspawn" && !kind.starts_with("trigger_") && !find_trigger_class(kind) &&
           !rb_triggers::draft_only(kind) && !rb_triggers::trigger_profile().client_volume(kind);
}
bool collect_trigger_volumes(const Document &source, TriggerCompileInput &output, std::string &error,
                             std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    try
    {
        // Memory admission stays fatal: it guards the staging copies below.
        admit_document(source);
        TriggerCompileInput next;
        next.world_document.next_id = source.next_id;
        next.world_document.terrains = source.terrains;
        next.world_document.entities.reserve(source.entities.size());
        std::set<ObjectId> identities;
        for (const auto &entity : source.entities)
        {
            const auto kind = lower(entity.property("classname"));
            const auto &profile = rb_triggers::trigger_profile();
            if (carries_brush_collision(entity))
            {
                TriggerVolume volume;
                volume.entity = entity.id;
                volume.properties = entity;
                volume.brush_collision = true;
                volume.model = std::uint32_t(next.volumes.size() + 1);
                volume.origin = entity.origin();
                volume.origin = {double(float(volume.origin.x)), double(float(volume.origin.y)),
                                 double(float(volume.origin.z))};
                collision::Surface surface;
                std::string why;
                if (!entity.id || !identities.insert(entity.id).second)
                    why = "Invalid or duplicate identity";
                else if (collision::entity_block(entity.properties, volume.collision, why) &&
                         collision::check_block(volume.collision, surface, why))
                {
                    volume.bounds = {{surface.mins[0], surface.mins[1], surface.mins[2]},
                                     {surface.maxs[0], surface.maxs[1], surface.maxs[2]}};
                    std::erase_if(volume.properties.properties, [](const auto &row) {
                        return row.first == "model" || row.first.starts_with("*coll");
                    });
                    next.volumes.push_back(std::move(volume));
                    continue;
                }
                why = "brush entity " + std::to_string(entity.id) + ": " + why;
                if (!warnings)
                    throw std::runtime_error(why);
                warnings->emplace_back(entity.id, why + "; this entity is not emitted");
                continue;
            }
            if (!find_trigger_class(kind) && !has_trigger_planes(entity) &&
                !(profile.client_volume(kind) && !entity.brushes.empty()))
            {
                next.world_document.entities.push_back(entity);
                continue;
            }
            const auto prefix = "trigger entity " + std::to_string(entity.id) + ": ";
            // Strict callers (placement and editor proofs, no sink) fail on the first finding. The build path
            // applies the source-derived consequence, reports it, and keeps compiling.
            const auto issue = [&](const std::string &finding, const std::string &consequence) {
                if (!warnings)
                    throw std::runtime_error(finding);
                warnings->emplace_back(entity.id, prefix + finding + "; " + consequence);
            };
            try
            {
                const bool planes = has_trigger_planes(entity);
                const bool plane_brush = profile.plane_set_class(kind) && !entity.brushes.empty();
                if (planes || plane_brush)
                {
                    if (!entity.id || !identities.insert(entity.id).second)
                        issue("Invalid or duplicate trigger identity", "compiled with the shared identity");
                    if (planes && !entity.brushes.empty())
                        issue("Ambiguous recovered trigger geometry",
                              "the recovered planes are compiled and the brushes are ignored");
                    if (!entity.property("model").empty())
                        issue("Ambiguous recovered trigger geometry", "the model key is replaced by the compiled model");
                    TriggerVolume volume;
                    volume.entity = entity.id;
                    volume.properties = entity;
                    // The game stores an entity origin as float32, so the volume is built around that stored point.
                    volume.origin = entity.origin();
                    volume.origin = {double(float(volume.origin.x)), double(float(volume.origin.y)),
                                     double(float(volume.origin.z))};
                    volume.model = std::uint32_t(next.volumes.size() + 1);
                    for (const auto &[key, value] : entity.properties)
                        if (key.starts_with("*coll"))
                        {
                            issue("Unexpected source collision", "stale collision keys are regenerated");
                            break;
                        }
                    std::erase_if(volume.properties.properties,
                                  [](const auto &row) { return row.first.starts_with("*coll"); });
                    if (!planes)
                    {
                        if (rotated_angles(entity.property("angles")))
                        {
                            issue("World-space volume brush has additional entity rotation",
                                  "angles are ignored because the brush is already world space");
                            std::erase_if(volume.properties.properties,
                                          [](const auto &row) { return row.first == "angles"; });
                        }
                        std::vector<Brush> usable;
                        bool contents = false;
                        for (const auto &brush : entity.brushes)
                        {
                            if (brush.faces.size() < 4)
                            {
                                issue("Empty volume brush",
                                      "brush " + std::to_string(brush.id) + " has no volume and is skipped");
                                continue;
                            }
                            for (const auto &face : brush.faces)
                                contents |= face.gameplay_contents != GameplayContents::None;
                            usable.push_back(brush);
                        }
                        if (contents)
                            issue("Unexpected volume gameplay contents",
                                  "trigger collision cannot carry gameplay contents, so they are ignored");
                        need(!usable.empty(), "Volume has no usable brush");
                        brush_planes(usable, volume.origin, volume.properties);
                    }
                    need(encode_trigger_halfspaces(volume.properties, volume.collision, volume.bounds, error), error);
                    if (auto unverified = trigger_halfspace_unverified(volume.properties); warnings && !unverified.empty())
                        warnings->emplace_back(entity.id, prefix + unverified + "; compiled, check the trigger in game");
                    next.volumes.push_back(std::move(volume));
                    continue;
                }
                const bool scripted = rb_triggers::draft_only(kind);
                need(find_trigger_class(kind) != nullptr, "Trigger class is outside the curated S3 volume profile");
                if (!entity.id || !identities.insert(entity.id).second)
                    issue("Invalid or duplicate trigger identity", "compiled with the shared identity");
                if (!entity.property("model").empty())
                    issue("Generated model/*coll data cannot be supplied by authoring input",
                          "the model key is replaced by the compiled model");
                need(!entity.brushes.empty(), "A trigger needs at least 1 brush");
                for (const auto &brush : entity.brushes)
                    if (std::any_of(brush.faces.begin(), brush.faces.end(), [](const Face &face) {
                            return face.gameplay_contents != GameplayContents::None;
                        }))
                    {
                        issue("brush " + std::to_string(brush.id) +
                                  ": trigger collision cannot retain authored gameplay contents; clear "
                                  "no-grapple/no-climb restrictions or apply them to an ordinary SOLID surface",
                              "the gameplay contents are ignored");
                        break;
                    }
                CompileBounds bounds;
                std::string why;
                const bool box = exact_box(entity, bounds, why);
                // Any convex brush set compiles exactly from its planes.
                need(box || !scripted, "A " + kind + " takes its size from exactly 1 box brush that is not rotated");
                if (!box)
                    bounds = brush_bounds(entity.brushes);
                TriggerDraft draft;
                draft.classname = kind;
                draft.minimum = bounds.minimum;
                draft.maximum = bounds.maximum;
                Entity properties;
                properties.id = entity.id;
                properties.set_property("classname", kind);
                std::set<std::string> keys;
                for (const auto &[key, value] : entity.properties)
                {
                    const bool routed = entity_output::event_key(key, kind) || rb_triggers::output(kind, key);
                    if (!keys.insert(key).second && !routed)
                    {
                        issue("Duplicate authored trigger key", "the first value of " + key + " is kept");
                        continue;
                    }
                    if (key == "classname")
                        continue;
                    // The box brush is world space and the compiler writes the model origin itself, so an authored
                    // origin is only a hint and never blocks the build.
                    if (key == "origin")
                        continue;
                    if (key == "angles")
                    {
                        if (rotated_angles(value))
                            issue("Trigger entity has rotation angles; the trigger box is world space, so set angles "
                                  "to 0 0 0 and resize the box instead",
                                  "angles are ignored because the brush is already world space");
                        continue;
                    }
                    if (key == "model")
                        continue;
                    // The editor's own keys say how RUT treats the entity; they are not settings of the trigger.
                    if (key.starts_with("_resource_"))
                    {
                        properties.set_property(key, value);
                        continue;
                    }
                    if (key.starts_with('*'))
                    {
                        issue("Generated collision keys cannot be authored", "stale key " + key + " is regenerated");
                        continue;
                    }
                    if (routed)
                    {
                        if (rb_triggers::output(kind, key))
                            draft.outputs.emplace_back(key, value);
                        properties.properties.emplace_back(key, value);
                        continue;
                    }
                    if (!draft.properties.emplace(key, value).second)
                    {
                        issue("Duplicate trigger property", "the first value of " + key + " is kept");
                        continue;
                    }
                    properties.set_property(key, value);
                }
                if (!validate_trigger_draft(draft, error))
                    issue(error, "the authored keys are passed through unchanged");
                if (warnings)
                {
                    bool closed = false;
                    const auto filter = missing_filter(kind, draft.properties, closed);
                    if (closed)
                        issue("Nothing passes the filter of this " + kind,
                              filter.empty() ? "it does nothing in game until its filter lets something in"
                                             : "the default filter of the class is used");
                    for (const auto &[key, value] : filter)
                    {
                        draft.properties.emplace(key, value);
                        properties.set_property(key, value);
                    }
                    for (const auto &needed : profile.needed_keys)
                        if (profile.match(needed.when, kind) && needed.missing(draft.properties))
                            issue("This " +
                                      (needed.editorclass.empty() ? kind : draft.properties.at("editorclass")) +
                                      " has no " + std::string(needed.key),
                                  "it does nothing in game until that key names an entity");
                }
                // The model origin is stored as float32: use the nearest float32 point to the box center (any
                // authored or picked box compiles; the local box below is measured from this stored origin).
                auto center = (bounds.minimum + bounds.maximum) * .5;
                center = {double(float(center.x)), double(float(center.y)), double(float(center.z))};
                TriggerVolume volume;
                volume.entity = entity.id;
                volume.properties = std::move(properties);
                volume.bounds = bounds;
                volume.origin = center;
                if (scripted)
                {
                    need(rb_triggers::server_script(draft, volume.script), volume.script);
                    next.script_volumes.push_back(std::move(volume));
                    continue;
                }
                volume.model = std::uint32_t(next.volumes.size() + 1);
                if (box)
                {
                    auto stored = [](Vec3 v) {
                        return Vec3{double(float(v.x)), double(float(v.y)), double(float(v.z))};
                    };
                    need(encode_trigger_collision_box({stored(bounds.minimum - center), stored(bounds.maximum - center)},
                                                      kind, volume.collision, error),
                         error);
                }
                else
                {
                    brush_planes(entity.brushes, center, volume.properties);
                    need(encode_trigger_halfspaces(volume.properties, volume.collision, volume.bounds, error), error);
                    if (auto unverified = trigger_halfspace_unverified(volume.properties); warnings && !unverified.empty())
                        warnings->emplace_back(entity.id, prefix + unverified + "; compiled, check the trigger in game");
                }
                next.volumes.push_back(std::move(volume));
            }
            catch (const std::exception &e)
            {
                if (!warnings)
                    throw std::runtime_error(prefix + e.what());
                // Collision that cannot be encoded would publish a broken model, so this one volume is left out
                // and reported; the rest of the map still builds.
                warnings->emplace_back(entity.id, prefix + e.what() + "; this trigger is not emitted");
            }
        }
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
bool append_trigger_models(const TriggerCompileInput &input, Container &image, std::string &error)
{
    try
    {
        auto models = image.lumps[0x0e].bytes;
        need(!models.empty() && models.size() % 64 == 0, "Trigger models need the world model row of the map");
        auto index = std::uint32_t(models.size() / 64);
        for (const auto &volume : input.volumes)
        {
            need(volume.model == index++, "Nonsequential trigger model allocation");
            CompileBounds bounds;
            if (volume.brush_collision || has_trigger_planes(volume.properties))
                bounds = volume.bounds;
            else
                need(validate_trigger_collision_box(volume.collision, volume.properties.property("classname"), bounds,
                                                    error),
                     error);
            point(models, bounds.minimum);
            point(models, bounds.maximum);
            for (unsigned n = 0; n < 10; ++n)
                word(models, 0);
        }
        image.lumps[0x0e].bytes = std::move(models);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool append_trigger_entities(const TriggerCompileInput &input, const Document &world, Document &output,
                             std::string &error)
{
    try
    {
        Document next = world;
        for (const auto &volume : input.volumes)
        {
            auto entity = volume.properties;
            const auto &profile = rb_triggers::trigger_profile();
            if (const auto as = profile.compile_as.find(entity.property("classname")); as != profile.compile_as.end())
            {
                const auto flags = unsigned(whole_number(entity.property(profile.filter_legacy))) | as->second.spawnflags;
                entity.set_property("classname", std::string(as->second.classname));
                entity.set_property(std::string(profile.filter_legacy), std::to_string(flags));
            }
            if (has_trigger_planes(entity) && (entity_output::declared_partition(entity).empty() ||
                                               entity_output::declared_partition(entity) == "entities"))
                entity.set_property(
                    entity_output::override_key,
                    std::string(entity_output::names[std::size_t(entity_io::partition(entity.property("classname")))]));
            // The sidecar proof pairs every collision-only model with an entity file, so an entity whose class goes to
            // the main lump is written to the partition of the script entities, where stock brush entities are.
            if (const auto declared = entity_output::declared_partition(entity);
                volume.brush_collision && (declared.empty() || declared == "entities"))
            {
                auto part = entity_output::names[std::size_t(entity_io::partition(entity.property("classname")))];
                if (part == "entities")
                    for (const auto &rule : entity_io::partition_profile().rules)
                        if (rule.script)
                            part = entity_output::names[rule.partition];
                entity.set_property(entity_output::override_key, std::string(part));
            }
            entity.set_property("origin", vector_text(volume.origin));
            entity.set_property("model", "*" + std::to_string(volume.model));
            const auto encoded = base64(volume.collision);
            for (std::size_t offset = 0, chunk = 0; offset < encoded.size(); offset += 160, ++chunk)
                entity.set_property("*coll" + std::to_string(chunk), encoded.substr(offset, 160));
            next.entities.push_back(std::move(entity));
        }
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
bool bind_trigger_volumes(TriggerCompileInput &input, const Document &world, Container &image,
                          std::vector<EntitySidecar> &sidecars, bool allow_ai_graph_nodes, std::string &error,
                          std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    const auto base = image.lumps[0x0e].bytes;
    // Trigger rows follow the models with data: the world and the brush entities.
    const auto number = [&] {
        auto model = std::uint32_t(base.size() / 64);
        for (auto &volume : input.volumes)
            volume.model = model++;
    };
    number();
    const auto emit = [&](std::vector<std::pair<ObjectId, std::string>> *sink) {
        image.lumps[0x0e].bytes = base;
        Document entities;
        return append_trigger_models(input, image, error) && append_trigger_entities(input, world, entities, error) &&
               emit_entities(entities, image, sidecars, error,
                             std::uint32_t(leading_model_rows(image.lumps[0x0e].bytes)), allow_ai_graph_nodes, false,
                             sink);
    };
    if (!emit(warnings))
        return false;
    // Entity values hold no quotes, so this text is exactly a written model key.
    const auto written = [&](const TriggerVolume &volume) {
        const std::string key = "\"model\" \"*" + std::to_string(volume.model) + "\"";
        const auto holds = [&](const std::vector<std::uint8_t> &text) {
            return std::search(text.begin(), text.end(), key.begin(), key.end()) != text.end();
        };
        return holds(image.lumps[0].bytes) ||
               std::any_of(sidecars.begin(), sidecars.end(), [&](const auto &sidecar) { return holds(sidecar.bytes); });
    };
    if (!std::erase_if(input.volumes, [&](const TriggerVolume &volume) { return !written(volume); }))
        return true;
    number();
    // The first pass already reported every finding.
    std::vector<std::pair<ObjectId, std::string>> reported;
    return emit(warnings ? &reported : nullptr);
}
}
