// Original typed S3 sky-camera authoring.
#include "modules/ReBuild/map_skybox.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include "foundation/rb_entity_schema_s3.hpp"

namespace rsr::map
{
namespace
{
void require(bool ok, const char *why)
{
    if (!ok)
        throw std::runtime_error(why);
}
void bounded(double n, double lo, double hi)
{
    require(std::isfinite(n) && n >= lo && n <= hi, "Sky-camera number outside the admitted finite range");
}
void point(Vec3 p, double lo, double hi)
{
    for (double n : {p.x, p.y, p.z})
        bounded(n, lo, hi);
}
std::string number(double n)
{
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(17) << n;
    return s.str();
}
std::string vector_text(Vec3 p)
{
    return number(p.x) + " " + number(p.y) + " " + number(p.z);
}
double real(std::string_view s)
{
    require(!s.empty() && s.size() <= 128, "Invalid sky-camera numeric width");
    double n{};
    const auto r = std::from_chars(s.data(), s.data() + s.size(), n);
    require(r.ec == std::errc{} && r.ptr == s.data() + s.size() && std::isfinite(n),
            "Invalid finite sky-camera number");
    return n;
}
Vec3 vector_value(const std::string &s)
{
    require(s.size() <= 384, "Excessive sky-camera vector width");
    std::istringstream in(s);
    in.imbue(std::locale::classic());
    Vec3 p;
    std::string tail;
    require(bool(in >> p.x >> p.y >> p.z) && !(in >> tail), "Sky-camera vector needs exactly three components");
    point(p, -1000000000, 1000000000);
    return p;
}
bool flag(const std::string &s)
{
    require(s == "0" || s == "1", "Sky-camera boolean must be 0 or 1");
    return s == "1";
}
std::uint32_t scale(const std::string &s)
{
    require(!s.empty() && s.size() <= 7, "Sky-camera skyscale must be a plain bounded integer");
    std::uint32_t n{};
    const auto r = std::from_chars(s.data(), s.data() + s.size(), n);
    require(r.ec == std::errc{} && r.ptr == s.data() + s.size(), "Sky-camera skyscale must be a plain integer");
    bounded(n, 1, 1000000);
    return n;
}
// Lenient build-path parsing. The engine reads entity keyvalues with atof/atoi/sscanf
// semantics (leading numeric prefix, missing vector components stay zero), so the
// build path derives the same values and reports every deviation instead of refusing.
using Warnings = std::vector<std::pair<ObjectId, std::string>>;
struct Lenient
{
    Warnings *warnings{};
    ObjectId id{};
    void warn(std::string message) const
    {
        warnings->emplace_back(id, std::move(message));
    }
};
// Parses the longest numeric prefix after leading whitespace (atof semantics).
std::size_t number_prefix(std::string_view s, std::size_t at, double &n)
{
    while (at < s.size() && (s[at] == ' ' || s[at] == '\t' || s[at] == '\r' || s[at] == '\n'))
        ++at;
    auto begin = s.data() + at;
    if (at < s.size() && s[at] == '+')
        ++begin;
    const auto r = std::from_chars(begin, s.data() + s.size(), n);
    if (r.ec != std::errc{})
        return std::string::npos;
    return std::size_t(r.ptr - s.data());
}
std::string quoted(std::string_view key, std::string_view value)
{
    return "Sky-camera key '" + std::string(key) + "' value '" + std::string(value) + "'";
}
double lenient_real(const Lenient &l, std::string_view key, std::string_view s)
{
    double n{};
    const auto end = number_prefix(s, 0, n);
    if (end == std::string::npos)
    {
        l.warn(quoted(key, s) + " is not a number; the engine reads it as 0");
        return 0;
    }
    if (s.find_first_not_of(" \t\r\n", end) != std::string_view::npos)
        l.warn(quoted(key, s) + " has trailing text; the leading number " + number(n) + " is used");
    return n;
}
Vec3 lenient_vector(const Lenient &l, std::string_view key, std::string_view s)
{
    double v[3]{};
    std::size_t at = 0, parsed = 0;
    for (; parsed < 3; ++parsed)
    {
        const auto end = number_prefix(s, at, v[parsed]);
        if (end == std::string::npos)
            break;
        at = end;
    }
    if (parsed < 3)
        l.warn(quoted(key, s) + " has " + std::to_string(parsed) +
               " of 3 numeric components; the missing components are 0");
    else if (s.find_first_not_of(" \t\r\n", at) != std::string_view::npos)
        l.warn(quoted(key, s) + " has text after 3 components; it is ignored");
    return {v[0], v[1], v[2]};
}
bool lenient_flag(const Lenient &l, std::string_view key, std::string_view s)
{
    if (s == "0" || s == "1")
        return s == "1";
    const bool on = lenient_real(l, key, s) != 0;
    l.warn(quoted(key, s) + " is not 0 or 1; it reads as " + (on ? "1" : "0"));
    return on;
}
std::uint32_t lenient_scale(const Lenient &l, std::string_view key, std::string_view s)
{
    const double n = lenient_real(l, key, s);
    // Native sky3d scale is an int keyvalue: a projection divisor of at least 1.
    require(std::isfinite(n) && n >= 1 && n <= double(std::numeric_limits<std::int32_t>::max()),
            "Sky-camera scale must be a positive integer within the native int field");
    const auto t = std::uint32_t(n);
    if (double(t) != n)
        l.warn(quoted(key, s) + " is fractional; the engine reads the integer " + std::to_string(t));
    return t;
}
// Entity lumps store keyvalues as double-quoted text lines.
bool entity_text(const std::string &s)
{
    for (unsigned char c : s)
        if (c == '"' || c < 0x20)
            return false;
    return true;
}
bool identifier(const std::string &s)
{
    if (s.empty() || s.size() > 128)
        return false;
    for (unsigned char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return false;
    return true;
}
bool camera_class(const std::string &s)
{
    return rb_class_is_s3("sky_camera", s);
}
// Trigger and fluid volumes: brush containers without solid render geometry (entity schema class kinds).
bool non_solid_volume(const std::string &s)
{
    return rb_class_is_s3("non_solid_volume", s);
}
void stage_budget(const Document &d)
{
    const std::size_t limit = Editor::history_budget;
    std::size_t used = sizeof(Document);
    auto add = [&](std::size_t n) {
        require(n <= limit - used, "Sky-camera edit exceeds the editor history budget");
        used += n;
    };
    add(d.projected_sky.objects.size() * sizeof(ObjectId));
    add(d.entities.size() * sizeof(Entity));
    add(d.terrains.size() * sizeof(TerrainMesh));
    for (const auto &e : d.entities)
    {
        add(e.properties.size() * sizeof(std::pair<std::string, std::string>));
        add(e.brushes.size() * sizeof(Brush));
        for (const auto &[key, value] : e.properties)
        {
            add(key.size());
            add(value.size());
            add(64);
        }
        for (const auto &b : e.brushes)
        {
            add(b.faces.size() * sizeof(Face));
            for (const auto &f : b.faces)
            {
                add(f.material.size());
                add(32);
            }
        }
    }
    for (const auto &t : d.terrains)
    {
        add(t.vertices.size() * sizeof(TerrainVertex));
        add(t.triangles.size() * sizeof(TerrainTriangle));
        add(t.materials.size() * sizeof(std::string));
        for (const auto &m : t.materials)
        {
            add(m.size());
            add(32);
        }
    }
    // Reserve the new point entity, all typed fields and allocator overhead before
    // constructing a copy; material/game assets are never loaded by camera edits.
    add(16384);
}
}
bool validate_sky_camera_draft(const SkyCameraDraft &d, std::string &error,
                               std::vector<std::pair<ObjectId, std::string>> *warnings, ObjectId id)
{
    try
    {
        error.clear();
        if (warnings)
        {
            // Build path: only what the emitted output structurally needs is fatal.
            // The origin is written as float32 sky-cell bounds; scale divides positions.
            for (double n : {d.origin.x, d.origin.y, d.origin.z})
                require(std::isfinite(n) && std::abs(n) <= double(std::numeric_limits<float>::max()),
                        "Sky-camera origin is not a finite float32 position");
            require(d.sky_scale >= 1, "Sky-camera scale must be at least 1");
            for (const auto *text : {&d.targetname, &d.spawnclass, &d.script_name})
                require(entity_text(*text), "Sky-camera text contains a quote or control character");
            Lenient l{warnings, id};
            if (!d.spawnclass.empty() && d.spawnclass != "reFog")
                l.warn("Sky-camera spawnclass '" + d.spawnclass +
                       "' is not the typed reFog class; it is emitted unchanged");
            for (double n : {d.fog_color.x, d.fog_color.y, d.fog_color.z, d.fog_direction_color.x,
                             d.fog_direction_color.y, d.fog_direction_color.z})
                if (!(n >= 0 && n <= 255 && std::floor(n) == n))
                {
                    l.warn("Sky-camera fog color channel " + number(n) +
                           " is not an integer 0..255; the engine reads color channels as bytes");
                    break;
                }
            if (d.fog_bottom > d.fog_top)
                l.warn("Sky-camera fog altitude range is inverted (fogzbottom " + number(d.fog_bottom) +
                       " > fogztop " + number(d.fog_top) + ")");
            if (!(d.fog_half_distance_bottom > 0) || !(d.fog_half_distance_top > 0))
                l.warn("Sky-camera fog half distance is not positive; fog falloff is undefined");
            if (!(d.fog_half_angle >= 0 && d.fog_half_angle <= 180))
                l.warn("Sky-camera fog direction half angle " + number(d.fog_half_angle) + " is outside 0..180");
            for (double n : {d.angles.x, d.angles.y, d.angles.z, d.fog_angles.x, d.fog_angles.y, d.fog_angles.z,
                             d.fog_bottom, d.fog_top, d.fog_half_distance_bottom, d.fog_half_distance_top,
                             d.fog_distance_offset, d.fog_density, d.fog_half_angle, d.fog_color_strength,
                             d.fog_direction_strength, d.fog_hdr_scale})
                if (!std::isfinite(n))
                {
                    l.warn("Sky-camera angle or fog value is not finite; it is emitted unchanged");
                    break;
                }
            return true;
        }
        point(d.origin, -1000000, 1000000);
        point(d.angles, -360, 360);
        point(d.fog_angles, -360, 360);
        bounded(d.sky_scale, 1, 1000000);
        require(identifier(d.targetname), "Sky-camera targetname must be a bounded identifier");
        require(d.spawnclass.empty() || d.spawnclass == "reFog", "Unsupported sky-camera spawnclass");
        require(d.script_name.empty() || identifier(d.script_name), "Invalid sky-camera script name");
        point(d.fog_color, 0, 255);
        point(d.fog_direction_color, 0, 255);
        for (double n : {d.fog_color.x, d.fog_color.y, d.fog_color.z, d.fog_direction_color.x, d.fog_direction_color.y,
                         d.fog_direction_color.z})
            require(std::floor(n) == n, "Sky-camera color channels must be integers");
        bounded(d.fog_bottom, -1000000000, 1000000000);
        bounded(d.fog_top, -1000000000, 1000000000);
        require(d.fog_bottom <= d.fog_top, "Sky-camera fog altitude range is inverted");
        bounded(d.fog_half_distance_bottom, .001, 1000000000);
        bounded(d.fog_half_distance_top, .001, 1000000000);
        bounded(d.fog_distance_offset, -1000000000, 1000000000);
        bounded(d.fog_density, 0, 1000);
        bounded(d.fog_half_angle, 0, 180);
        for (double n : {d.fog_color_strength, d.fog_direction_strength, d.fog_hdr_scale})
            bounded(n, 0, 1000);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool encode_sky_camera_entity(const SkyCameraDraft &d, ObjectId id, Entity &output, std::string &error)
{
    try
    {
        if (!validate_sky_camera_draft(d, error))
            return false;
        require(id > 0 && id <= max_object_id, "Invalid sky-camera object identity");
        Entity e;
        e.id = id;
        e.properties = {{"classname", std::string(rb_class_of_kind_s3("sky_camera"))},
                        {"origin", vector_text(d.origin)},
                        {"angles", vector_text(d.angles)},
                        {"targetname", d.targetname},
                        {"skyscale", std::to_string(d.sky_scale)},
                        {"use_angles", d.use_angles ? "1" : "0"},
                        {"useworldfog", d.use_world_fog ? "1" : "0"},
                        {"fogangles", vector_text(d.fog_angles)},
                        {"fogenable", d.fog_enabled ? "1" : "0"},
                        {"fogcolor", vector_text(d.fog_color)},
                        {"fogdircolor", vector_text(d.fog_direction_color)},
                        {"fogzbottom", number(d.fog_bottom)},
                        {"fogztop", number(d.fog_top)},
                        {"foghalfdistbottom", number(d.fog_half_distance_bottom)},
                        {"foghalfdisttop", number(d.fog_half_distance_top)},
                        {"fogdistoffset", number(d.fog_distance_offset)},
                        {"fogdensity", number(d.fog_density)},
                        {"fogdirhalfangle", number(d.fog_half_angle)},
                        {"fogcolorstrength", number(d.fog_color_strength)},
                        {"fogdircolorstrength", number(d.fog_direction_strength)},
                        {"HDRColorScale", number(d.fog_hdr_scale)}};
        if (!d.spawnclass.empty())
            e.properties.emplace_back("spawnclass", d.spawnclass);
        if (!d.script_name.empty())
            e.properties.emplace_back("script_name", d.script_name);
        output = std::move(e);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool inspect_sky_camera(const Document &document, SkyCameraInspection &output, std::string &error,
                        std::vector<std::pair<ObjectId, std::string>> *warnings, ObjectId camera_id)
{
    try
    {
        error.clear();
        const bool lenient = warnings != nullptr;
        const Entity *camera = nullptr;
        for (const auto &e : document.entities)
        {
            if (camera_class(e.property("classname")))
            {
                if (camera_id)
                {
                    if (e.id == camera_id)
                        camera = &e;
                    continue;
                }
                require(
                    !camera,
                    "Multiple sky cameras need explicit native activation selection; this authoring slice admits one");
                camera = &e;
            }
        }
        require(camera, camera_id ? "The selected sky-camera identity is not a sky_camera entity"
                                  : "Document has no sky_camera; a placed vista model is not a projected skybox");
        require(camera->id > 0 && camera->id <= max_object_id, "Invalid sky-camera object identity");
        Warnings staged;
        const Lenient l{&staged, camera->id};
        if (!camera->brushes.empty())
        {
            require(lenient, "Sky camera must be a point entity");
            l.warn("Sky camera has brush geometry; only its origin keyvalue places the sky camera");
        }
        SkyCameraInspection next;
        next.entity_id = camera->id;
        auto &d = next.draft;
        std::set<std::string> seen;
        bool have_scale = false;
        std::uint32_t prior_scale{};
        auto vec = [&](const std::string &key, const std::string &value) {
            return lenient ? lenient_vector(l, key, value) : vector_value(value);
        };
        auto num = [&](const std::string &key, const std::string &value) {
            return lenient ? lenient_real(l, key, value) : real(value);
        };
        auto on = [&](const std::string &key, const std::string &value) {
            return lenient ? lenient_flag(l, key, value) : flag(value);
        };
        for (const auto &[key, value] : camera->properties)
        {
            if (!seen.insert(key).second)
            {
                require(lenient, "Duplicate sky-camera field");
                l.warn("Sky-camera key '" + key + "' occurs more than once; the last value is used");
            }
            // RUT bookkeeping keys ("_resource_*", e.g. sky-pick ownership) are editor metadata, never camera
            // fields; edit_sky_camera carries them over, so skipping them here loses nothing.
            if (key.starts_with("_resource_"))
                continue;
            if (key == "classname")
                require(camera_class(value), "Unexpected camera class");
            else if (key == "origin")
                d.origin = vec(key, value);
            else if (key == "angles")
                d.angles = vec(key, value);
            else if (key == "fogangles")
                d.fog_angles = vec(key, value);
            else if (key == "targetname")
                d.targetname = value;
            else if (key == "scale" || key == "skyscale")
            {
                d.sky_scale = lenient ? lenient_scale(l, key, value) : scale(value);
                next.conflicting_scale_aliases |= have_scale && prior_scale != d.sky_scale;
                have_scale = true;
                prior_scale = d.sky_scale;
            }
            else if (key == "use_angles")
                d.use_angles = on(key, value);
            else if (key == "useworldfog")
                d.use_world_fog = on(key, value);
            else if (key == "fogenable")
                d.fog_enabled = on(key, value);
            else if (key == "fogcolor")
                d.fog_color = vec(key, value);
            else if (key == "fogdircolor")
                d.fog_direction_color = vec(key, value);
            else if (key == "fogzbottom")
                d.fog_bottom = num(key, value);
            else if (key == "fogztop")
                d.fog_top = num(key, value);
            else if (key == "foghalfdistbottom")
                d.fog_half_distance_bottom = num(key, value);
            else if (key == "foghalfdisttop")
                d.fog_half_distance_top = num(key, value);
            else if (key == "fogdistoffset")
                d.fog_distance_offset = num(key, value);
            else if (key == "fogdensity")
                d.fog_density = num(key, value);
            else if (key == "fogdirhalfangle")
                d.fog_half_angle = num(key, value);
            else if (key == "fogcolorstrength")
                d.fog_color_strength = num(key, value);
            else if (key == "fogdircolorstrength")
                d.fog_direction_strength = num(key, value);
            else if (key == "HDRColorScale")
                d.fog_hdr_scale = num(key, value);
            else if (key == "spawnclass")
                d.spawnclass = value;
            else if (key == "script_name")
                d.script_name = value;
            else if (lenient)
                l.warn("Sky-camera key '" + key + "' has no typed field; it is emitted unchanged as an entity keyvalue");
            else
                require(false, "Unsupported sky-camera property; refusing lossy typed import");
        }
        if (lenient)
        {
            if (!seen.contains("origin"))
                l.warn("Sky camera has no origin keyvalue; the engine default 0 0 0 is used");
            if (!have_scale)
                l.warn("Sky camera has no scale/skyscale keyvalue; the default scale " + std::to_string(d.sky_scale) +
                       " places the sky cell");
        }
        else
            require(have_scale && seen.contains("origin"), "Sky camera requires explicit origin and scale");
        if (!validate_sky_camera_draft(d, error, lenient ? &staged : nullptr, camera->id))
            return false;
        output = std::move(next);
        if (lenient)
            warnings->insert(warnings->end(), staged.begin(), staged.end());
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool sky_camera_view_origin(const SkyCameraDraft &d, Vec3 world_view, Vec3 &output, std::string &error)
{
    try
    {
        if (!validate_sky_camera_draft(d, error))
            return false;
        point(world_view, -1000000, 1000000);
        const auto result = d.origin + world_view * (1.0 / d.sky_scale);
        point(result, -2000000, 2000000);
        output = result;
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool projected_skybox_compile_readiness(const SkyCameraDraft &d, std::string &error)
{
    if (!validate_sky_camera_draft(d, error))
        return false;
    error =
        "Projected skybox compilation is incomplete: separate sky visibility/cell and render-pass contracts are not "
        "admitted. Camera data or a placed vista alone does not provide a projected skybox.";
    return false;
}
bool capture_sky_preview_selection(const Editor &editor, std::span<const ObjectId> selected,
                                   SkyPreviewSelection &output, std::string &error)
{
    try
    {
        error.clear();
        require(!selected.empty(), "Select sky brushes, surface meshes or model entities");
        SkyCameraInspection inspected;
        if (!inspect_sky_camera(editor.document(), inspected, error))
            return false;
        std::set<ObjectId> requested(selected.begin(), selected.end()), admitted, found;
        const auto &d = editor.document();
        for (const auto &e : d.entities)
        {
            const auto classname = e.property("classname");
            const bool entity_selected = requested.contains(e.id);
            if (entity_selected)
                found.insert(e.id);
            const bool special =
                non_solid_volume(classname) || rb_is_world_class_s3(classname) || camera_class(classname);
            if (entity_selected)
            {
                require(
                    !special,
                    "Select individual sky brushes, surface meshes or model entities, not world, camera, trigger or "
                    "fluid containers");
                if (e.brushes.empty())
                {
                    require(!e.property("model").empty(),
                            "Selected point entity has no model geometry for projected sky preview");
                    admitted.insert(e.id);
                }
            }
            for (const auto &b : e.brushes)
                if (requested.contains(b.id) || (entity_selected && !special))
                {
                    if (requested.contains(b.id))
                        found.insert(b.id);
                    require(!non_solid_volume(classname),
                            "Trigger and fluid volumes cannot become projected sky geometry");
                    admitted.insert(b.id);
                    require(admitted.size() <= 4096, "Expanded sky object set exceeds 4096 objects");
                }
        }
        for (const auto &t : d.terrains)
            if (requested.contains(t.id))
            {
                found.insert(t.id);
                require(t.kind == TerrainMeshKind::Surface,
                        "Only surface meshes are admitted as projected sky geometry");
                admitted.insert(t.id);
            }
        require(found == requested && !admitted.empty(),
                "Sky preview selection contains missing or unsupported objects");
        SkyPreviewSelection next;
        next.revision = editor.revision();
        next.camera = std::move(inspected.draft);
        next.objects.assign(admitted.begin(), admitted.end());
        output = std::move(next);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_projected_sky_region(const Document &d, std::string &error)
{
    try
    {
        error.clear();
        const auto &region = d.projected_sky;
        if (!region.camera && region.objects.empty())
            return true;
        require(region.camera && !region.objects.empty(),
                "Projected sky region requires one camera and object identities");
        require(std::is_sorted(region.objects.begin(), region.objects.end()) &&
                    std::adjacent_find(region.objects.begin(), region.objects.end()) == region.objects.end(),
                "Projected sky identities must be sorted and unique");
        SkyCameraInspection camera;
        if (!inspect_sky_camera(d, camera, error))
            return false;
        require(camera.entity_id == region.camera, "Projected sky camera identity no longer matches the map camera");
        std::set<ObjectId> wanted(region.objects.begin(), region.objects.end()), found;
        for (const auto &e : d.entities)
        {
            const auto cls = e.property("classname");
            const bool special = non_solid_volume(cls) || rb_is_world_class_s3(cls) || camera_class(cls);
            if (wanted.contains(e.id))
            {
                require(!special && e.brushes.empty() && !e.property("model").empty(),
                        "Projected sky object must be an individual brush, surface mesh or model entity");
                found.insert(e.id);
            }
            for (const auto &b : e.brushes)
                if (wanted.contains(b.id))
                {
                    require(!non_solid_volume(cls) && !camera_class(cls),
                            "Trigger, fluid and camera brushes cannot become projected sky geometry");
                    require(found.insert(b.id).second, "Projected sky object identity is ambiguous");
                }
        }
        for (const auto &t : d.terrains)
            if (wanted.contains(t.id))
            {
                require(t.kind == TerrainMeshKind::Surface, "Projected sky region cannot contain decal meshes");
                require(found.insert(t.id).second, "Projected sky object identity is ambiguous");
            }
        require(found == wanted, "Projected sky region contains a missing geometry identity");
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool assign_projected_sky_selection(Editor &editor, std::span<const ObjectId> selected, std::uint64_t revision,
                                    std::string &error)
{
    try
    {
        error.clear();
        require(editor.revision() == revision, "Sky-region assignment is stale; select the current objects again");
        SkyPreviewSelection chosen;
        if (!capture_sky_preview_selection(editor, selected, chosen, error))
            return false;
        SkyCameraInspection camera;
        if (!inspect_sky_camera(editor.document(), camera, error))
            return false;
        const auto &old = editor.document().projected_sky;
        if (old.camera == camera.entity_id && old.objects == chosen.objects)
            return false;
        stage_budget(editor.document());
        Document next = editor.document();
        next.projected_sky = {camera.entity_id, std::move(chosen.objects)};
        if (!validate_projected_sky_region(next, error))
            return false;
        return editor.apply_document(std::move(next), error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool clear_projected_sky_selection(Editor &editor, std::uint64_t revision, std::string &error)
{
    try
    {
        error.clear();
        require(editor.revision() == revision, "Sky-region clearing is stale; inspect the current map again");
        const auto &old = editor.document().projected_sky;
        if (!old.camera && old.objects.empty())
            return false;
        stage_budget(editor.document());
        Document next = editor.document();
        next.projected_sky = {};
        return editor.apply_document(std::move(next), error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool load_projected_sky_preview(const Editor &editor, SkyPreviewSelection &output, std::string &error)
{
    if (!validate_projected_sky_region(editor.document(), error))
        return false;
    const auto &region = editor.document().projected_sky;
    if (region.objects.empty())
    {
        error = "This map has no saved projected sky region; assign selected sky objects first";
        return false;
    }
    return capture_sky_preview_selection(editor, region.objects, output, error);
}
bool projected_sky_region_compile_readiness(const Document &document, std::string &error)
{
    if (!validate_projected_sky_region(document, error))
        return false;
    if (document.projected_sky.objects.empty())
        return true;
    error =
        "Projected sky region has " + std::to_string(document.projected_sky.objects.size()) +
        " saved objects, and requires the map-build native static-prop sky route. Raw geometry compilation is stopped "
        "to avoid emitting miniature sky geometry as ordinary SOLID. Keep the .rmap project, or explicitly clear its "
        "sky-region assignment to compile ordinary geometry.";
    return false;
}
bool place_sky_camera(Editor &editor, const SkyCameraDraft &draft, std::uint64_t revision, ObjectId &created,
                      std::string &error)
{
    try
    {
        error.clear();
        require(editor.revision() == revision, "Sky-camera placement is stale; inspect the current document again");
        if (!validate_sky_camera_draft(draft, error))
            return false;
        const auto &source = editor.document();
        stage_budget(source);
        for (const auto &e : source.entities)
            require(!camera_class(e.property("classname")),
                    "Map already contains a sky camera; inspect and update it instead");
        const auto id = source.next_id;
        require(id > 0 && id <= max_object_id, "Sky-camera object identities are exhausted");
        Entity camera;
        if (!encode_sky_camera_entity(draft, id, camera, error))
            return false;
        Document next = source;
        next.entities.push_back(std::move(camera));
        next.next_id = id + 1;
        if (!editor.apply_document(std::move(next), error))
            return false;
        created = id;
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool edit_sky_camera(Editor &editor, ObjectId id, const SkyCameraDraft &draft, std::uint64_t revision,
                     std::string &error)
{
    try
    {
        error.clear();
        require(editor.revision() == revision, "Sky-camera edit is stale; inspect the current document again");
        if (!validate_sky_camera_draft(draft, error))
            return false;
        const auto &source = editor.document();
        stage_budget(source);
        SkyCameraInspection inspected;
        if (!inspect_sky_camera(source, inspected, error))
            return false;
        require(inspected.entity_id == id, "Sky-camera edit does not match the inspected sole camera");
        Entity camera;
        if (!encode_sky_camera_entity(draft, id, camera, error))
            return false;
        const auto found =
            std::find_if(source.entities.begin(), source.entities.end(), [&](const auto &e) { return e.id == id; });
        require(found != source.entities.end(), "Sky-camera edit target is missing");
        for (const auto &kv : found->properties)
            if (kv.first.starts_with("_resource_"))
                camera.properties.push_back(kv);
        if (found->properties == camera.properties && found->brushes.empty())
            return false;
        Document next = source;
        next.entities[std::size_t(found - source.entities.begin())] = std::move(camera);
        return editor.apply_document(std::move(next), error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
