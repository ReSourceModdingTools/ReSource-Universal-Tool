// Original authoring actions. Every successful document action is one undo.
#include "formats/map_authoring_tools.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace rsr
{
namespace
{
MapAuthoringCatalog assets;
bool clean_name(std::string_view text)
{
    if (text.empty() || text.size() > 1023)
        return false;
    for (unsigned char c : text)
        if (c < 32 || c == 127 || c == '"')
            return false;
    return true;
}
}
const MapAuthoringCatalog &map_authoring_catalog()
{
    return assets;
}
void set_map_authoring_assets(std::vector<std::string> models, std::vector<std::string> effects)
{
    MapAuthoringCatalog staged;
    // Every clean name is kept; only names that cannot be written to map/entity text are omitted.
    auto collect = [&](std::vector<std::string> &input, std::vector<std::string> &output) {
        output.reserve(input.size());
        for (auto &name : input)
        {
            if (!clean_name(name))
            {
                ++staged.omitted;
                continue;
            }
            output.push_back(std::move(name));
        }
        std::sort(output.begin(), output.end());
        output.erase(std::unique(output.begin(), output.end()), output.end());
    };
    collect(models, staged.model_paths);
    collect(effects, staged.effect_names);
    if (staged.model_paths == assets.model_paths && staged.effect_names == assets.effect_names &&
        staged.omitted == assets.omitted)
        return;
    staged.revision = assets.revision + 1;
    assets = std::move(staged);
}
}
namespace rsr::map
{
namespace
{
bool finite(Vec3 p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
           std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}) <= 1e7;
}
std::string number(double value)
{
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << value;
    return out.str();
}
std::string point(Vec3 value)
{
    return number(value.x) + " " + number(value.y) + " " + number(value.z);
}
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
ObjectId allocate(Document &document)
{
    need(document.next_id && document.next_id <= max_object_id, "Authoring object ID range exhausted");
    return document.next_id++;
}
// No authoring cap: the document grows with RAM; only container size overflow is refused.
void entity_capacity(const Document &document, std::size_t additional)
{
    need(additional <= document.entities.max_size() - document.entities.size(),
         "Entity count exceeds addressable memory");
}
void deduplicate(std::vector<std::string> &names)
{
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
}
}
std::vector<std::string> authoring_effect_names(const Document &document)
{
    auto names = map_authoring_catalog().effect_names;
    for (const auto &entity : document.entities)
    {
        auto name = entity.property("effect_name");
        if (clean_name(name))
            names.push_back(std::move(name));
    }
    deduplicate(names);
    return names;
}
std::vector<std::string> authoring_model_names(const Document &document)
{
    auto names = map_authoring_catalog().model_paths;
    for (const auto &entity : document.entities)
    {
        auto name = entity.property("model");
        if (clean_name(name))
            names.push_back(std::move(name));
    }
    deduplicate(names);
    return names;
}
bool commit_terrain_paint(Editor &editor, std::span<const TerrainPoint> stroke, const TerrainPaintOptions &input,
                          ObjectId merge_layer, ObjectId &result_layer, TerrainPaintStats &stats, std::string &error,
                          const TerrainMaterialPaintOptions *surface_brush, std::string *notice)
{
    error.clear();
    try
    {
        need(!input.material.empty(), "Choose a material to paint terrain with");
        auto options = input;
        const TerrainMesh *base = nullptr;
        if (merge_layer)
        {
            for (const auto &layer : editor.document().terrains)
                if (layer.id == merge_layer)
                    base = &layer;
            need(base && base->kind == TerrainMeshKind::Surface,
                 "Terrain paint layer is no longer available. Start a new layer.");
        }
        // Every other surface is occupied: the stroke never stacks a second coplanar layer on it.
        options.occupied.clear();
        for (const auto &layer : editor.document().terrains)
            if (layer.kind == TerrainMeshKind::Surface && &layer != base)
                options.occupied.push_back(&layer);
        std::vector<ObjectId> reached;
        // Prefilter on the footprint's bounding sphere; the blend brush applies the exact shape.
        const double reach = options.radius * terrain_brush_bound(options.shape);
        for (const auto *layer : options.occupied)
            if (terrain_paint_reaches(*layer, stroke, reach))
                reached.push_back(layer->id);
        TerrainMesh mesh;
        TerrainPaintStats staged_stats;
        if (!generate_terrain_paint(stroke, options, mesh, error, base, &staged_stats))
        {
            // The layer can no longer be extended (sculpted, other material or spacing):
            // it becomes an occupied surface and the stroke starts a new layer.
            if (!base)
                return false;
            options.occupied.push_back(base);
            if (terrain_paint_reaches(*base, stroke, reach))
                reached.push_back(base->id);
            base = nullptr;
            mesh = {};
            staged_stats = {};
            if (!generate_terrain_paint(stroke, options, mesh, error, nullptr, &staged_stats))
                return false;
        }
        options.occupied.clear(); // document pointers end here; the edits below may reallocate.
        ObjectId id = base ? base->id : ObjectId{};
        bool edited = false;
        if (!mesh.triangles.empty() && (!base || staged_stats.added_cells))
        {
            if (base)
            {
                mesh.id = id;
                if (!editor.replace_terrain(std::move(mesh), error))
                    return false;
            }
            else
            {
                id = editor.add_terrain(std::move(mesh), error);
                if (!id)
                    return false;
            }
            edited = true;
        }
        // Existing surfaces under the brush receive the material as a blend layer.
        TerrainMaterialPaintOptions brush = surface_brush ? *surface_brush : TerrainMaterialPaintOptions{};
        brush.mode = TerrainMaterialPaintMode::Paint;
        brush.projected_plane = false; // 3D footprint around each stroke point (on the surface under the cursor)
        brush.radius = options.radius;
        brush.shape = options.shape;
        const double step = std::min(options.radius * .5, options.cell_size * .5);
        // A continuing live stroke already blended its first point; repeated points (cursor held still)
        // each add one dab, so coverage builds over time like the other terrain brushes.
        std::vector<TerrainPoint> dabs;
        if (!options.continues_stroke)
            dabs.push_back(stroke.front());
        for (std::size_t i = 1; i < stroke.size(); ++i)
        {
            const auto a = stroke[i - 1], b = stroke[i];
            const double distance = std::hypot(b.x - a.x, b.y - a.y, b.z - a.z);
            const auto count = std::max<std::size_t>(1, std::size_t(std::ceil(distance / step)));
            need(count <= options.max_stamps - std::min(options.max_stamps, dabs.size()),
                 "Terrain paint stroke exceeds its resampling budget");
            for (std::size_t j = 1; j <= count; ++j)
            {
                const double t = double(j) / double(count);
                dabs.push_back({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t});
            }
        }
        std::string refused;
        auto refuse = [&](ObjectId target, const std::string &why) {
            refused += (refused.empty() ? "" : "; ") + std::string("terrain ") + std::to_string(target) + ": " + why;
        };
        for (auto target : reached)
        {
            const TerrainMesh *surface = nullptr;
            for (const auto &layer : editor.document().terrains)
                if (layer.id == target)
                    surface = &layer;
            if (!surface)
                continue;
            auto layers = surface->material_layers;
            if (layers.empty())
            {
                if (surface->materials.size() != 1)
                {
                    refuse(target, "uses " + std::to_string(surface->materials.size()) +
                                       " per-triangle materials, so it has no blend layers to paint");
                    continue;
                }
                if (surface->materials.front() == options.material)
                    continue;
                layers.push_back(surface->materials.front());
            }
            auto found = std::find(layers.begin(), layers.end(), options.material);
            if (found == layers.end())
            {
                if (layers.size() >= std::tuple_size_v<decltype(TerrainVertex::material_weights)>)
                {
                    refuse(target, "already blends " + std::to_string(layers.size()) +
                                       " materials, the most a terrain vertex stores");
                    continue;
                }
                layers.push_back(options.material);
                found = layers.end() - 1;
            }
            brush.layer = unsigned(found - layers.begin());
            if (layers != surface->material_layers)
            {
                std::string why;
                if (!editor.set_terrain_material_layers(target, layers, why) && !why.empty())
                {
                    refuse(target, why);
                    continue;
                }
                edited = true;
            }
            bool changed = false;
            for (const auto &centre : dabs)
            {
                brush.center = centre;
                std::string why;
                if (editor.terrain_material_brush(target, brush, why))
                    changed = true;
                else if (!why.empty())
                {
                    refuse(target, why);
                    break;
                }
            }
            if (changed)
                edited = true;
        }
        if (notice)
            *notice = refused;
        if (id && edited)
            editor.select(id);
        result_layer = id;
        stats = staged_stats;
        if (!edited && !refused.empty())
            error = "Terrain paint left existing surfaces unchanged: " + refused;
        return edited;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
bool commit_decal(Editor &editor, Vec3 hit, Vec3 normal, const DecalOptions &options, ObjectId &result_id,
                  std::string &error, const DecalQuery &query)
{
    error.clear();
    try
    {
        // Standalone callers have no viewport index. Visit the document only on commit.
        DecalQuery document_query = [&](Vec3, Vec3, const DecalEmit &emit) {
            for (const auto &mesh : editor.document().terrains)
                if (mesh.receives_decals && mesh.kind == TerrainMeshKind::Surface)
                    for (const auto &t : mesh.triangles)
                        emit({mesh.vertices.at(t.indices[0]), mesh.vertices.at(t.indices[1]),
                              mesh.vertices.at(t.indices[2])});
        };
        TerrainMesh decal;
        if (!project_decal(hit, normal, options, query ? query : document_query, decal, error))
            return false;
        const auto id = editor.add_terrain(std::move(decal), error);
        if (!id)
            return false;
        result_id = id;
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
bool commit_vegetation(Editor &editor, std::span<const ScatterSurfaceTriangle> surfaces,
                       const VegetationScatterOptions &options, VegetationScatterResult &result, std::string &error)
{
    std::array<Vec3, 1> center = {options.center};
    return commit_vegetation_stroke(editor, surfaces, center, options, result, error);
}
bool commit_vegetation_stroke(Editor &editor, std::span<const ScatterSurfaceTriangle> surfaces,
                              std::span<const Vec3> centers, const VegetationScatterOptions &options,
                              VegetationScatterResult &result, std::string &error)
{
    error.clear();
    try
    {
        need(!centers.empty() && options.count, "Vegetation needs a brush sample and at least one instance");
        for (auto center : centers)
            need(finite(center), "Vegetation stroke has an invalid surface point");
        std::vector<Vec3> existing;
        for (const auto &entity : editor.document().entities)
            if (!entity.property("model").empty())
                existing.push_back(entity.origin());
        VegetationScatterResult staged;
        staged.requested = options.count;
        auto samples = std::min<std::size_t>(centers.size(), options.count);
        for (std::size_t sample = 0; sample < samples; ++sample)
        {
            auto local = options;
            local.center = centers[samples == 1 ? centers.size() - 1 : sample * (centers.size() - 1) / (samples - 1)];
            local.count =
                options.count / static_cast<std::uint32_t>(samples) + (sample < options.count % samples ? 1u : 0u);
            local.seed += 0x9e3779b97f4a7c15ull * sample;
            // Attempts per sample: caller value, else generate_vegetation_scatter derives them from the sample count.
            VegetationScatterResult part;
            if (!generate_vegetation_scatter(surfaces, local, existing, part, error))
                return false;
            staged.attempts += part.attempts;
            staged.eligible_triangles += part.eligible_triangles;
            staged.proximity_checks += part.proximity_checks;
            staged.uneven_rejected += part.uneven_rejected;
            staged.warnings.insert(staged.warnings.end(), part.warnings.begin(), part.warnings.end());
            for (auto &placement : part.placements)
            {
                existing.push_back(placement.position);
                staged.placements.push_back(std::move(placement));
            }
        }
        need(!staged.placements.empty(), "No vegetation placement fits this surface brush");
        auto next = editor.document();
        entity_capacity(next, staged.placements.size());
        need(staged.placements.size() <= max_next_id - next.next_id, "Vegetation object ID range exhausted");
        // Static props compile into the map's prop lump: no entity slot, no networking. Season 3 has no detail prop
        // lump (prop_detail), so a static prop without collision is the cheapest ground cover it can draw.
        const std::string static_class{rb_class_of_kind_s3("static_prop")};
        need(!static_class.empty(), "The class profile names no static prop class");
        const auto group = "scatter_" + std::to_string(next.next_id);
        ObjectId last_selected{};
        for (const auto &placement : staged.placements)
        {
            Entity entity;
            entity.id = allocate(next);
            last_selected = entity.id;
            entity.set_property("classname", static_class);
            entity.set_property("model", placement.model);
            entity.set_property("origin", point(placement.position));
            entity.set_property("angles", point(placement.angles));
            entity.set_property("modelscale", number(placement.uniform_scale));
            entity.set_property("solid", "0");
            entity.set_property("_editor_scatter_group", group);
            next.entities.push_back(std::move(entity));
        }
        if (!editor.apply_document(std::move(next), error))
            return false;
        editor.clear_selection();
        if (last_selected)
            editor.select(last_selected);
        result = std::move(staged);
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
bool place_particle(Editor &editor, Vec3 position, const ParticlePlacementOptions &options, ObjectId &result_id,
                    std::string &error)
{
    error.clear();
    try
    {
        need(finite(position) && clean_name(options.effect_name) && std::isfinite(options.scale) && options.scale > 0,
             "Choose an exact particle effect name, finite position and scale above 0");
        auto next = editor.document();
        entity_capacity(next, 1);
        Entity entity;
        entity.id = allocate(next);
        auto id = entity.id;
        entity.set_property("classname", "info_particle_system");
        entity.set_property("effect_name", options.effect_name);
        entity.set_property("start_active", options.start_active ? "1" : "0");
        entity.set_property("scale", number(options.scale));
        entity.set_property("origin", point(position));
        next.entities.push_back(std::move(entity));
        if (!editor.apply_document(std::move(next), error))
            return false;
        editor.select(id);
        result_id = id;
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
void test_map_authoring_tools()
{
    Editor editor;
    std::string error;
    auto initial = editor.document().entities.size();
    ParticlePlacementOptions particle;
    particle.effect_name = "authored/test_effect";
    ObjectId id{};
    need(place_particle(editor, {1, 2, 3}, particle, id, error), "Particle authoring failed");
    need(editor.document().entities.back().property("classname") == "info_particle_system" &&
             editor.document().entities.back().property("effect_name") == particle.effect_name,
         "Particle authored wrong entity fields");
    need(editor.undo() && editor.document().entities.size() == initial, "Particle authoring was not one undo");
    TerrainPaintOptions paint;
    paint.radius = 16;
    paint.cell_size = 16;
    paint.material = "authored/terrain";
    ObjectId layer{};
    TerrainPaintStats stats;
    std::array<TerrainPoint, 1> stroke = {TerrainPoint{0, 0, 0}};
    need(commit_terrain_paint(editor, stroke, paint, 0, layer, stats, error), "Terrain paint authoring failed");
    auto terrain_count = editor.document().terrains.size();
    stroke[0].x = 64;
    need(commit_terrain_paint(editor, stroke, paint, layer, layer, stats, error) &&
             editor.document().terrains.size() == terrain_count,
         "Terrain paint failed to merge its canonical layer");
    need(editor.undo() && editor.document().terrains.size() == terrain_count, "Merged terrain paint lost single undo");
    DecalOptions decal;
    decal.material = "authored/decal";
    need(commit_decal(editor, {0, 0, 1}, {0, 0, 1}, decal, id, error) &&
             editor.document().terrains.back().kind == TerrainMeshKind::Decal,
         "Decal authoring lost noncollision classification");
    for (const auto &v : editor.document().terrains.back().vertices)
        need(std::abs(v.position.z - decal.surface_offset) < 1e-8, "Decal did not project onto the painted surface");
    need(editor.undo() && editor.document().terrains.size() == terrain_count, "Decal authoring was not one undo");
    std::array<ScatterSurfaceTriangle, 2> surfaces = {ScatterSurfaceTriangle{{-64, -64, 0}, {64, -64, 0}, {64, 64, 0}},
                                                      ScatterSurfaceTriangle{{-64, -64, 0}, {64, 64, 0}, {-64, 64, 0}}};
    VegetationScatterOptions scatter;
    scatter.count = 4;
    scatter.radius = 32;
    scatter.min_spacing = 4;
    scatter.model_paths = {"mdl/authored/test_tree.rmdl"};
    VegetationScatterResult scattered;
    need(commit_vegetation(editor, surfaces, scatter, scattered, error) && scattered.placements.size() == 4,
         "Vegetation entity authoring failed");
    need(editor.document().entities.back().property("solid") == "0" &&
             editor.document().entities.back().property("classname") == rb_class_of_kind_s3("static_prop") &&
             editor.document().entities.back().property("model") == scatter.model_paths[0],
         "Vegetation model/solid fields are wrong");
    need(editor.undo() && editor.document().entities.size() == initial, "Vegetation batch was not one undo");
    std::array<Vec3, 2> centers = {Vec3{-16, 0, 0}, Vec3{16, 0, 0}};
    scatter.radius = 12;
    need(commit_vegetation_stroke(editor, surfaces, centers, scatter, scattered, error) &&
             scattered.placements.size() == 4,
         "Vegetation multi-sample stroke failed");
    for (std::size_t a = 0; a < scattered.placements.size(); ++a)
        for (std::size_t b = a + 1; b < scattered.placements.size(); ++b)
            need(length(scattered.placements[a].position - scattered.placements[b].position) >= scatter.min_spacing,
                 "Vegetation stroke ignored spacing between samples");
    need(editor.undo() && editor.document().entities.size() == initial,
         "Vegetation multi-sample stroke was not one undo");
    auto revision = editor.revision();
    particle.effect_name.clear();
    need(!place_particle(editor, {0, 0, 0}, particle, id, error) && editor.revision() == revision,
         "Invalid particle authoring was not atomic");
}
}
