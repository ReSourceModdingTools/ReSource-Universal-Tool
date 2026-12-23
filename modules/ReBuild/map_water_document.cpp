#include "foundation/core.hpp"
#include "foundation/map_material_binding.hpp"
#include "modules/ReBuild/map_water_document.hpp"
#include "modules/ReBuild/map_water_compile.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
namespace rsr::map
{
namespace
{
void require(bool v, const char *why)
{
    if (!v)
        throw std::runtime_error(why);
}
std::array<double, 3> xyz(Vec3 p)
{
    return {p.x, p.y, p.z};
}
bool clean_material(std::string_view s)
{
    if (s.empty() || s.size() > 1023 || s.front() == '/' || s.back() == '/')
        return false;
    std::size_t begin = 0;
    for (std::size_t i = 0; i <= s.size(); ++i)
    {
        if (i == s.size() || s[i] == '/')
        {
            auto part = s.substr(begin, i - begin);
            if (part.empty() || part == "." || part == "..")
                return false;
            begin = i + 1;
        }
        else
        {
            auto c = static_cast<unsigned char>(s[i]);
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
                  c == '.'))
                return false;
        }
    }
    return true;
}
// Water bounds are stored natively as float32 and as a convex collision box whose corners lie on a 16-bit grid
// around a float32 origin. Authored coordinates (picked surfaces, gizmo moves, typed values) are doubles, so
// every entry point resolves them to the box the format actually stores instead of rejecting them. Collision,
// render, partition, leaf-water records and the candidate validator all consume this one box.
CompileBounds native_bounds(CompileBounds b)
{
    auto f = [](double v) { return double(float(v)); };
    b = {{f(b.minimum.x), f(b.minimum.y), f(b.minimum.z)}, {f(b.maximum.x), f(b.maximum.y), f(b.maximum.z)}};
    WaterCollisionLeaf stored;
    std::string why;
    if (!compile_water_collision_box(b, 0, stored, why))
        throw std::runtime_error(why);
    return stored.bounds;
}
void bounds_valid(CompileBounds b)
{
    auto lo = xyz(b.minimum), hi = xyz(b.maximum);
    for (unsigned a = 0; a < 3; ++a)
        // The stored field is float32: finite exact float32 is the format bound (no extra coordinate cap).
        require(std::isfinite(lo[a]) && std::isfinite(hi[a]) && lo[a] < hi[a] && std::isfinite(float(lo[a])) &&
                    std::isfinite(float(hi[a])) && double(float(lo[a])) == lo[a] && double(float(hi[a])) == hi[a],
                "Water volume requires positive finite exact float32 box bounds");
}
CompileBounds box_bounds(const Brush &brush)
{
    require(brush.faces.size() == 6, "Water entity requires exactly six box planes");
    std::array<bool, 6> seen{};
    std::array<double, 3> lo{}, hi{};
    for (const auto &face : brush.faces)
        if (face.gameplay_contents != GameplayContents::None)
            throw std::runtime_error(
                "Water brush " + std::to_string(brush.id) +
                ": water collision cannot retain authored gameplay contents; clear no-grapple/no-climb restrictions or "
                "apply them to an ordinary SOLID surface");
    for (auto &face : brush.faces)
    {
        auto normal = cross(face.points[2] - face.points[0], face.points[1] - face.points[0]);
        auto n = xyz(normal);
        unsigned nonzero = 0, axis = 0;
        for (unsigned a = 0; a < 3; ++a)
        {
            require(std::isfinite(n[a]), "Nonfinite water face plane");
            if (n[a] != 0)
            {
                ++nonzero;
                axis = a;
            }
        }
        require(nonzero == 1,
                "Water brush must contain only axis-aligned box planes; rotated/sloped geometry is unsupported");
        auto side = axis * 2 + (n[axis] > 0 ? 1u : 0u);
        require(!seen[side], "Repeated or missing water box side");
        seen[side] = true;
        double coordinate = xyz(face.points[0])[axis];
        for (auto p : face.points)
            require(xyz(p)[axis] == coordinate, "Water box points do not share their axis plane");
        if (n[axis] > 0)
            hi[axis] = coordinate;
        else
            lo[axis] = coordinate;
        require(!face.has_flags || (face.flags == std::array<int, 3>{}),
                "Water authoring box cannot discard nonzero legacy surface flags");
    }
    require(std::all_of(seen.begin(), seen.end(), [](bool b) { return b; }), "Incomplete water box planes");
    const CompileBounds bounds = native_bounds({{lo[0], lo[1], lo[2]}, {hi[0], hi[1], hi[2]}});
    bounds_valid(bounds);
    std::vector<FacePolygon> faces;
    std::string error;
    require(polygons(brush, faces, error) && faces.size() == 6, "Water brush is not a closed six-sided box");
    for (auto &face : faces)
        require(face.vertices.size() == 4, "Water box face is not a quadrilateral");
    return bounds;
}
bool overlaps(CompileBounds a, CompileBounds b)
{
    return std::max(a.minimum.x, b.minimum.x) < std::min(a.maximum.x, b.maximum.x) &&
           std::max(a.minimum.y, b.minimum.y) < std::min(a.maximum.y, b.maximum.y) &&
           std::max(a.minimum.z, b.minimum.z) < std::min(a.maximum.z, b.maximum.z);
}
// The parts of `box` that no `taken` box covers, as disjoint boxes, largest first.
std::vector<CompileBounds> uncovered(CompileBounds box, const std::vector<WaterVolumeInput> &taken)
{
    std::vector<CompileBounds> pieces{box};
    for (const auto &volume : taken)
    {
        const auto &cut = volume.bounds;
        std::vector<CompileBounds> next;
        for (auto piece : pieces)
        {
            if (!overlaps(piece, cut))
            {
                next.push_back(piece);
                continue;
            }
            for (auto axis : {&Vec3::x, &Vec3::y, &Vec3::z})
            {
                if (piece.minimum.*axis < cut.minimum.*axis)
                {
                    auto below = piece;
                    below.maximum.*axis = cut.minimum.*axis;
                    next.push_back(below);
                    piece.minimum.*axis = cut.minimum.*axis;
                }
                if (piece.maximum.*axis > cut.maximum.*axis)
                {
                    auto above = piece;
                    above.minimum.*axis = cut.maximum.*axis;
                    next.push_back(above);
                    piece.maximum.*axis = cut.maximum.*axis;
                }
            }
        }
        pieces = std::move(next);
    }
    auto volume = [](const CompileBounds &b) {
        return (b.maximum.x - b.minimum.x) * (b.maximum.y - b.minimum.y) * (b.maximum.z - b.minimum.z);
    };
    std::stable_sort(pieces.begin(), pieces.end(),
                     [&](const CompileBounds &a, const CompileBounds &b) { return volume(a) > volume(b); });
    return pieces;
}
// Conservative source/staging estimate before any whole-document copy. This
// limits admitted document size and convex-plane validation work; it is not a
// process-RSS promise (collector/Editor validation also owns temporary copies).
void edit_budget(const Document &d)
{
    const std::size_t limit = std::size_t(rsr::available_physical_memory());
    std::size_t used = sizeof(Document);
    auto add = [&](std::size_t n) {
        require(n <= limit - used, "Water edit staging exceeds free memory");
        used += n;
    };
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
            const auto n = b.faces.size();
            require(n >= 4, "Water edit brush needs at least 4 faces");
            add(n * sizeof(Face));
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
    add(16384);
}
unsigned side_of(const Face &f)
{
    const auto n = xyz(cross(f.points[2] - f.points[0], f.points[1] - f.points[0]));
    for (unsigned axis = 0; axis < 3; ++axis)
        if (n[axis] != 0)
            return axis * 2 + (n[axis] > 0 ? 1u : 0u);
    throw std::runtime_error("Water face has no plane normal");
}
bool same_bounds(CompileBounds a, CompileBounds b)
{
    return xyz(a.minimum) == xyz(b.minimum) && xyz(a.maximum) == xyz(b.maximum);
}
// The axis-aligned bounding box of any closed brush, at stored float32 precision.
CompileBounds hull_bounds(const Brush &brush)
{
    std::vector<FacePolygon> faces;
    std::string why;
    if (!polygons(brush, faces, why))
        throw std::runtime_error("Water brush " + std::to_string(brush.id) + " is not closed: " + why);
    CompileBounds b{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
    for (const auto &face : faces)
        for (auto p : face.vertices)
        {
            b.minimum = {std::min(b.minimum.x, p.x), std::min(b.minimum.y, p.y), std::min(b.minimum.z, p.z)};
            b.maximum = {std::max(b.maximum.x, p.x), std::max(b.maximum.y, p.y), std::max(b.maximum.z, p.z)};
        }
    b = native_bounds(b);
    bounds_valid(b);
    return b;
}
}
std::unordered_set<ObjectId> water_volume_objects(const Document &document)
{
    std::unordered_set<ObjectId> out;
    for (const auto &entity : document.entities)
        if (entity.property("classname") == "resource_water_volume")
        {
            out.insert(entity.id);
            for (const auto &brush : entity.brushes)
                out.insert(brush.id);
        }
    return out;
}
bool collect_water_volumes(const Document &source, WaterDocumentInput &output, std::string &error,
                           std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    error.clear();
    try
    {
        // Reuse the complete native-document validation, including terrain, property
        // grammar, closed brushes and ID uniqueness. The source is never mutated.
        Editor validator;
        if (!validator.load_document(source, error))
            return false;
        WaterDocumentInput staged;
        staged.solid_document = source;
        staged.solid_document.entities.clear();
        staged.solid_document.entities.reserve(source.entities.size());
        for (auto &entity : source.entities)
        {
            if (entity.property("classname") != "resource_water_volume")
            {
                staged.solid_document.entities.push_back(entity);
                continue;
            }
            if (!warnings)
            {
                require(entity.brushes.size() == 1, "Water entity requires exactly one closed box brush");
                auto material = world_material_name(entity.property("water_material"));
                require(clean_material(material),
                        "Water entity requires an explicit clean relative water_material surface path");
                auto bounds = box_bounds(entity.brushes.front());
                for (auto &prior : staged.volumes)
                    require(!overlaps(prior.bounds, bounds),
                            "Water volumes overlap with positive volume; split or merge their authoring boxes");
                staged.volumes.push_back({entity.id, bounds, std::move(material)});
                continue;
            }
            // Build path: apply the source-derived consequence of each finding and report it.
            const auto prefix = "water entity " + std::to_string(entity.id) + ": ";
            const auto warn = [&](const std::string &message) { warnings->emplace_back(entity.id, prefix + message); };
            try
            {
                require(!entity.brushes.empty(), "Water entity has no brush");
                if (entity.brushes.size() != 1)
                    warn("Water entity has " + std::to_string(entity.brushes.size()) +
                         " brushes; each brush becomes its own water box");
                auto material = world_material_name(entity.property("water_material"));
                if (!clean_material(material))
                {
                    std::string surface;
                    for (const auto &brush : entity.brushes)
                        for (const auto &face : brush.faces)
                            if (surface.empty() && clean_material(world_material_name(face.material)))
                                surface = world_material_name(face.material);
                    if (surface.empty())
                        throw std::runtime_error("water_material \"" + entity.property("water_material") +
                                                 "\" is not a clean relative surface path and no brush face names one");
                    warn("water_material \"" + entity.property("water_material") +
                         "\" is not a clean relative surface path; uses the brush surface material " + surface);
                    material = std::move(surface);
                }
                for (const auto &brush : entity.brushes)
                {
                    CompileBounds bounds;
                    try
                    {
                        bounds = box_bounds(brush);
                    }
                    catch (const std::exception &why)
                    {
                        bounds = hull_bounds(brush);
                        warn(std::string(why.what()) + "; brush " + std::to_string(brush.id) +
                             " compiles as its axis-aligned bounding box");
                    }
                    if (std::none_of(staged.volumes.begin(), staged.volumes.end(),
                                     [&](const auto &prior) { return overlaps(prior.bounds, bounds); }))
                    {
                        staged.volumes.push_back({entity.id, bounds, material});
                        continue;
                    }
                    // The space already holding water stays with the earlier volume; only the dry rest is added.
                    const auto pieces = uncovered(bounds, staged.volumes);
                    warn("brush " + std::to_string(brush.id) + " overlaps earlier water; " +
                         (pieces.empty() ? std::string("it is already fully water and adds nothing")
                                         : "only its " + std::to_string(pieces.size()) +
                                               " dry part(s) are compiled"));
                    for (const auto &piece : pieces)
                        try
                        {
                            staged.volumes.push_back({entity.id, native_bounds(piece), material});
                        }
                        catch (const std::exception &why)
                        {
                            warn("brush " + std::to_string(brush.id) + " dry part is left out: " + why.what());
                        }
                }
            }
            catch (const std::exception &e)
            {
                warn(std::string(e.what()) + "; this water volume is not emitted");
            }
        }
        output = std::move(staged);
        return true;
    }
    catch (const std::exception &e)
    {
        if (error.empty())
            error = e.what();
        return false;
    }
}
bool make_water_volume(Document &document, CompileBounds bounds, std::string material, ObjectId &created,
                       std::string &error)
{
    error.clear();
    try
    {
        bounds = native_bounds(bounds);
        bounds_valid(bounds);
        material = world_material_name(material);
        require(clean_material(material), "Water requires an explicit clean relative material surface path");
        // Existing water: every well-formed water box. A malformed one elsewhere in the map does not block new water;
        // the build reports it with its fix. The editor validates the whole result when it applies the document.
        std::vector<WaterVolumeInput> existing;
        for (const auto &entity : document.entities)
            if (entity.property("classname") == "resource_water_volume" && entity.brushes.size() == 1)
                try
                {
                    existing.push_back({entity.id, box_bounds(entity.brushes.front()), {}});
                }
                catch (const std::exception &)
                {
                }
        // Placing over existing water fills only the space that is still dry.
        const auto pieces = uncovered(bounds, existing);
        require(!pieces.empty(), "That space is already water");
        Document staged = document;
        ObjectId id{};
        for (const auto &piece : pieces)
        {
            require(staged.next_id && staged.next_id <= max_object_id - 1,
                    "Not enough object IDs remain for water entity and brush");
            Entity water;
            water.id = staged.next_id++;
            water.set_property("classname", "resource_water_volume");
            water.set_property("water_material", material);
            water.brushes.push_back(make_box(staged.next_id++, piece.minimum, piece.maximum, material));
            box_bounds(water.brushes.front());
            if (!id)
                id = water.id;
            staged.entities.push_back(std::move(water));
        }
        document = std::move(staged);
        created = id;
        return true;
    }
    catch (const std::exception &e)
    {
        if (error.empty())
            error = e.what();
        return false;
    }
}
bool inspect_water_volume(const Document &document, ObjectId id, WaterVolumeInspection &output, std::string &error)
{
    try
    {
        error.clear();
        require(id > 0 && id <= max_object_id, "Select an existing water entity or its brush");
        edit_budget(document);
        WaterDocumentInput water;
        if (!collect_water_volumes(document, water, error))
            return false;
        const Entity *found = nullptr;
        for (const auto &e : document.entities)
            if (e.id == id ||
                std::any_of(e.brushes.begin(), e.brushes.end(), [&](const auto &b) { return b.id == id; }))
            {
                require(!found, "Ambiguous water object identity");
                found = &e;
            }
        require(found && found->property("classname") == "resource_water_volume",
                "Selected object is not a water volume");
        const auto v = std::find_if(water.volumes.begin(), water.volumes.end(),
                                    [&](const auto &x) { return x.object == found->id; });
        require(v != water.volumes.end() && found->brushes.size() == 1, "Selected water volume has no admitted box");
        WaterVolumeInspection next;
        next.entity = found->id;
        next.brush = found->brushes.front().id;
        next.bounds = v->bounds;
        next.material = v->material;
        output = std::move(next);
        return true;
    }
    catch (const std::exception &e)
    {
        if (error.empty())
            error = e.what();
        return false;
    }
}
bool edit_water_volume(Editor &editor, ObjectId id, CompileBounds bounds, std::string material, std::uint64_t revision,
                       std::string &error)
{
    try
    {
        error.clear();
        require(revision == editor.revision(), "Water edit is stale; load the selected volume again");
        bounds = native_bounds(bounds);
        bounds_valid(bounds);
        material = world_material_name(material);
        require(clean_material(material), "Water requires an explicit clean relative material surface path");
        WaterVolumeInspection inspected;
        if (!inspect_water_volume(editor.document(), id, inspected, error))
            return false;
        if (same_bounds(bounds, inspected.bounds) && material == inspected.material)
            return false;
        Document next = editor.document();
        auto found = std::find_if(next.entities.begin(), next.entities.end(),
                                  [&](const auto &e) { return e.id == inspected.entity; });
        require(found != next.entities.end() && found->brushes.size() == 1, "Inspected water entity disappeared");
        auto &original = found->brushes.front();
        const auto box = make_box(original.id, bounds.minimum, bounds.maximum, material);
        const bool changed_material = material != inspected.material;
        for (auto &face : original.faces)
        {
            const auto side = side_of(face);
            const auto replacement =
                std::find_if(box.faces.begin(), box.faces.end(), [&](const auto &f) { return side_of(f) == side; });
            require(replacement != box.faces.end(), "Cannot match authored water face plane");
            face.points = replacement->points;
            if (changed_material)
                face.material = material;
        }
        found->set_property("water_material", std::move(material));
        {
            WaterDocumentInput checked;
            if (!collect_water_volumes(next, checked, error))
                return false;
        }
        return editor.apply_document(std::move(next), error);
    }
    catch (const std::exception &e)
    {
        if (error.empty())
            error = e.what();
        return false;
    }
}
}
