#include "map_editor_internal.hpp"
#include "foundation/dialogs.hpp"
#include "foundation/job_log.hpp"
#include <set>
#include <tuple>
#include "formats/map_compile.hpp"
#include "modules/ReBuild/map_face_smoothing.hpp"
#include "modules/ReBuild/map_stair_ramp.hpp"
#include "formats/map_scripts.hpp"
#include "formats/map_trigger_compile.hpp"
#include "modules/ReBuild/map_entity_previews.hpp"

namespace rsr
{

namespace map_editor_detail
{

#include "map_editor_presets.inl"

#include "map_editor_presets_tests.inl"

struct ViewFloatPreference
{
    const char *name;
    float ViewEffects::*member;
    float minimum, maximum;
};
constexpr ViewFloatPreference view_float_preferences[] = {
    {"fly_boost", &ViewEffects::fly_boost, 1, 16},
    {"rotate_snap_degrees", &ViewEffects::rotate_snap_degrees, 0, 360},
    {"render_distance", &ViewEffects::render_distance, 1, std::numeric_limits<float>::max()},
    {"prop_min_pixels", &ViewEffects::prop_min_pixels, 0, 64},
    {"prop_distance", &ViewEffects::prop_distance, 0, std::numeric_limits<float>::max()},
    {"prop_budget", &ViewEffects::prop_budget, 0, std::numeric_limits<float>::max()},
    {"lod_pixels", &ViewEffects::lod_pixels, 64, 1024},
    {"lod_bias", &ViewEffects::lod_bias, -2, 3},
    {"mip_bias", &ViewEffects::mip_bias, -1, 4},
    {"taa_sharpness", &ViewEffects::taa_sharpness, 0, 1},
    {"render_scale", &ViewEffects::render_scale, .5f, 1},
    {"shadow_update_hz", &ViewEffects::shadow_update_hz, 1, 120},
    {"shadow_extent", &ViewEffects::shadow_extent, 128, 8192},
    {"live_reflection_hz", &ViewEffects::live_reflection_hz, .1f, 5},
    {"reflection_strength", &ViewEffects::reflection_strength, 0, 1},
    {"roughness", &ViewEffects::roughness, 0, 1},
    {"bloom_strength", &ViewEffects::bloom_strength, 0, 1},
    {"bloom_threshold", &ViewEffects::bloom_threshold, .1f, 8}};
struct ViewBoolPreference
{
    const char *name;
    bool ViewEffects::*member;
};
constexpr ViewBoolPreference view_bool_preferences[] = {{"culling", &ViewEffects::culling},
                                                        {"model_lod", &ViewEffects::model_lod},
                                                        {"occlusion", &ViewEffects::occlusion},
                                                        {"prop_fade", &ViewEffects::prop_fade},
                                                        {"live_reflections", &ViewEffects::live_reflections},
                                                        {"studio_shadows", &ViewEffects::studio_shadows},
                                                        {"map_lighting", &ViewEffects::map_lighting},
                                                        {"map_sun_shadows", &ViewEffects::map_sun_shadows},
                                                        {"vertex_tint", &ViewEffects::vertex_tint},
                                                        {"reflections", &ViewEffects::reflections},
                                                        {"antialias", &ViewEffects::antialias},
                                                        {"bloom", &ViewEffects::bloom},
                                                        {"surface_grid", &ViewEffects::surface_grid},
                                                        {"temporal_aa", &ViewEffects::temporal_aa}};
void initialize_viewport_preferences()
{
    if (!ImGui::GetCurrentContext() || ImGui::FindSettingsHandler("ReSourceMapViewport"))
        return;
    ImGuiSettingsHandler handler;
    handler.TypeName = "ReSourceMapViewport";
    handler.TypeHash = ImHashStr(handler.TypeName);
    handler.ReadOpenFn = [](ImGuiContext *, ImGuiSettingsHandler *, const char *) -> void * {
        return &remembered_view_effects;
    };
    handler.ReadLineFn = [](ImGuiContext *, ImGuiSettingsHandler *, void *, const char *line) {
        char key[64];
        float value;
        if (std::sscanf(line, "%63[^=]=%f", key, &value) != 2 || !std::isfinite(value))
            return;
        for (const auto &item : view_float_preferences)
            if (std::string_view(key) == item.name)
                remembered_view_effects.*item.member = std::clamp(value, item.minimum, item.maximum);
        for (const auto &item : view_bool_preferences)
            if (std::string_view(key) == item.name)
                remembered_view_effects.*item.member = value != 0;
        if (std::string_view(key) == "model_triangle_budget")
            remembered_view_effects.model_triangle_budget =
                unsigned(std::clamp(double(value), 0., double((std::numeric_limits<unsigned>::max)())));
        if (std::string_view(key) == "anisotropy")
            remembered_view_effects.anisotropy = unsigned(std::clamp(value, 1.f, 16.f));
        if (std::string_view(key) == "shadow_resolution")
            remembered_view_effects.shadow_resolution =
                1u << unsigned(std::clamp(int(std::round(std::log2(std::max(value, 1.f)))), 8, 12));
        if (std::string_view(key) == "live_reflection_resolution")
            remembered_view_effects.live_reflection_resolution =
                1u << unsigned(std::clamp(int(std::round(std::log2(std::max(value, 1.f)))), 6, 9));
        if (state)
            state->effects = remembered_view_effects;
    };
    handler.WriteAllFn = [](ImGuiContext *, ImGuiSettingsHandler *, ImGuiTextBuffer *output) {
        const auto &settings = state ? state->effects : remembered_view_effects;
        output->append("[ReSourceMapViewport][Preferences]\n");
        for (const auto &item : view_float_preferences)
            output->appendf("%s=%.9g\n", item.name, double(settings.*item.member));
        for (const auto &item : view_bool_preferences)
            output->appendf("%s=%d\n", item.name, int(settings.*item.member));
        output->appendf(
            "anisotropy=%u\nshadow_resolution=%u\nlive_reflection_resolution=%u\nmodel_triangle_budget=%u\n\n",
            settings.anisotropy, settings.shadow_resolution, settings.live_reflection_resolution,
            settings.model_triangle_budget);
    };
    ImGui::AddSettingsHandler(&handler);
}
EditorTextPreferences &text_preferences()
{
    auto *context = ImGui::GetCurrentContext();
    auto &preferences = editor_text_preferences[context];
    if (!ImGui::FindSettingsHandler("ReSourceMapEditor"))
    {
        preferences = {};
        ImGuiSettingsHandler h;
        h.TypeName = "ReSourceMapEditor";
        h.TypeHash = ImHashStr(h.TypeName);
        h.UserData = &preferences;
        h.ClearAllFn = [](ImGuiContext *, ImGuiSettingsHandler *handler) {
            *static_cast<EditorTextPreferences *>(handler->UserData) = {};
        };
        h.ReadOpenFn = [](ImGuiContext *, ImGuiSettingsHandler *handler, const char *name) -> void * {
            return std::string_view(name) == "Appearance" ? handler->UserData : nullptr;
        };
        h.ReadLineFn = [](ImGuiContext *, ImGuiSettingsHandler *, void *entry, const char *line) {
            auto &settings = *static_cast<EditorTextPreferences *>(entry);
            std::string_view value(line);
            auto read = [&](std::string_view prefix, int minimum, int maximum, int &target) {
                if (!value.starts_with(prefix))
                    return false;
                auto text = value.substr(prefix.size());
                int number{};
                auto parsed = std::from_chars(text.data(), text.data() + text.size(), number);
                if (parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() && number >= minimum &&
                    number <= maximum)
                    target = number;
                return true;
            };
            if (read("TextScalePercent=", 75, 175, settings.percent) ||
                read("RecoveryIntervalSeconds=", 30, 900, settings.recovery_seconds))
                return;
            int enabled = settings.recovery_enabled ? 1 : 0;
            if (read("AutoRecoveryEnabled=", 0, 1, enabled))
                settings.recovery_enabled = enabled != 0;
        };
        h.WriteAllFn = [](ImGuiContext *, ImGuiSettingsHandler *handler, ImGuiTextBuffer *output) {
            const auto &settings = *static_cast<EditorTextPreferences *>(handler->UserData);
            output->appendf(
                "[ReSourceMapEditor][Appearance]\nTextScalePercent=%d\nAutoRecoveryEnabled=%d\nRecoveryIntervalSeconds=%d\n\n",
                settings.percent, settings.recovery_enabled ? 1 : 0, settings.recovery_seconds);
        };
        ImGui::AddSettingsHandler(&h);
    }
    return preferences;
}
void text_settings()
{
    auto &preferences = text_preferences();
    ImGui::SeparatorText("Interface");
    ImGui::TextUnformatted("Text scale");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderInt("##editor-text-scale", &preferences.percent, 75, 175, "%d%%", ImGuiSliderFlags_AlwaysClamp))
        ImGui::MarkIniSettingsDirty();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Editor text only. 100%% uses a 20-pixel font. Saved with your layout; applies next frame.");
    if (ImGui::Button("Reset text size"))
    {
        preferences.percent = 100;
        ImGui::MarkIniSettingsDirty();
    }
}
// Capabilities the importer declares on worldspawn (not inferred from profile names): the scene is recovered compiled
// render geometry (sky planes, saved camera), and its world vertices carry a baked colour tint in TerrainVertex::color.
bool import_declares(const Document &d, std::string_view key)
{
    if (d.entities.empty())
        return false;
    const auto value = d.entities.front().property(std::string(key));
    return !value.empty() && value != "0";
}
// Maps saved before an importer declared a capability lack its key: derive it from the map's own content then
// (an importer provenance block on worldspawn; any world vertex colour that differs from the default vertex).
bool import_declared(const Document &d, std::string_view key)
{
    if (d.entities.empty())
        return false;
    const auto &p = d.entities.front().properties;
    return std::any_of(p.begin(), p.end(), [&](const auto &kv) { return kv.first == key; });
}
bool is_recovered_import(const Document &d)
{
    if (import_declared(d, "_resource_import_recovered_render"))
        return import_declares(d, "_resource_import_recovered_render");
    return !d.terrains.empty() && import_declares(d, "_resource_import_profile");
}
bool import_vertex_tint(const Document &d)
{
    if (import_declared(d, "_resource_import_vertex_tint"))
        return import_declares(d, "_resource_import_vertex_tint");
    if (!is_recovered_import(d))
        return false;
    for (const auto &mesh : d.terrains)
        for (const auto &v : mesh.vertices)
            if (v.color != TerrainVertex{}.color)
                return true;
    return false;
}
std::vector<std::string> hidden_prefix_list(const std::string &text)
{
    std::vector<std::string> out;
    std::size_t at = 0;
    while (at <= text.size())
    {
        auto end = text.find(',', at);
        if (end == std::string::npos)
            end = text.size();
        auto item = text.substr(at, end - at);
        while (!item.empty() && std::isspace((unsigned char)item.front()))
            item.erase(item.begin());
        while (!item.empty() && std::isspace((unsigned char)item.back()))
            item.pop_back();
        if (!item.empty())
            out.push_back(std::move(item));
        at = end + 1;
    }
    return out;
}
const Entity *find_entity(State &s, ObjectId id)
{
    // Editor::entity_holding: remembered positions kept current by every step, so no edit rebuilds a whole-map index.
    return s.editor.find_entity(id);
}
bool selected(const State &s, ObjectId id)
{
    if (s.selection_cache_revision != s.editor.selection_revision())
    {
        s.selection_cache = {s.editor.selection().begin(), s.editor.selection().end()};
        s.selection_cache_revision = s.editor.selection_revision();
    }
    return s.selection_cache.contains(id);
}
Vertex vertex(Vec3 p, Vec3 color, float selected /* = 0 */, Vec3 normal /* = {} */, std::array<double, 2> uv /* = {} */)
{
    return {float(p.x), float(p.y),      float(p.z),      float(color.x),  float(color.y), float(color.z),
            selected,   float(normal.x), float(normal.y), float(normal.z), float(uv[0]),   float(uv[1])};
}
void line(Geometry &g, Vec3 a, Vec3 b, Vec3 c, float selected /* = 0 */)
{
    if (selected)
        c = {.16, .22, .28};
    g.lines.push_back(vertex(a, c, selected));
    g.lines.push_back(vertex(b, c, selected));
}
void pick_index_checkpoint(); // build_checkpoint(): an asynchronous viewport build may be cancelled mid-index
// Per-object bounds of the pick triangles (object_bounds is rewritten).
void triangle_object_bounds(Geometry &geometry)
{
    geometry.object_bounds.clear();
    std::unordered_map<ObjectId, std::size_t> object_indices;
    std::size_t current = SIZE_MAX;
    ObjectId current_id{};
    // Triangles of one object are emitted contiguously: one hash lookup per run instead of per triangle.
    for (const auto &triangle : geometry.triangles)
    {
        if (current == SIZE_MAX || triangle.id != current_id)
        {
            auto [found, added] = object_indices.try_emplace(triangle.id, geometry.object_bounds.size());
            if (added)
                geometry.object_bounds.push_back({triangle.id, triangle.a, triangle.a});
            current = found->second;
            current_id = triangle.id;
        }
        auto &bounds = geometry.object_bounds[current];
        for (auto point : {triangle.a, triangle.b, triangle.c})
        {
            bounds.minimum = {std::min(bounds.minimum.x, point.x), std::min(bounds.minimum.y, point.y),
                              std::min(bounds.minimum.z, point.z)};
            bounds.maximum = {std::max(bounds.maximum.x, point.x), std::max(bounds.maximum.y, point.y),
                              std::max(bounds.maximum.z, point.z)};
        }
    }
}
void build_pick_index(Geometry &geometry)
{
    triangle_object_bounds(geometry);
    geometry.pick_nodes.clear();
    geometry.pick_indices.resize(geometry.triangles.size());
    if (geometry.triangles.size() > std::numeric_limits<std::uint32_t>::max())
        throw std::runtime_error("Map pick triangle budget exceeded");
    std::iota(geometry.pick_indices.begin(), geometry.pick_indices.end(), 0u);
    if (geometry.triangles.empty())
        return;
    // Median split on triangle centroids (compact array: cache friendly); the split axis is the longest axis of the
    // range's centroid bounds and node bounds are merged bottom-up from the children. Picking stays exact.
    // Node layout is preorder and depends only on range sizes, so subtrees are built in parallel into a preallocated
    // array.
    pick_index_checkpoint();
    std::vector<std::array<float, 3>> centroids(geometry.triangles.size());
    parallel_ranges(centroids.size(), 65536, [&](std::size_t b, std::size_t e) {
        for (std::size_t i = b; i < e; ++i)
        {
            const auto &t = geometry.triangles[i];
            centroids[i] = {float(t.a.x + t.b.x + t.c.x), float(t.a.y + t.b.y + t.c.y), float(t.a.z + t.b.z + t.c.z)};
        }
    });
    std::unordered_map<std::uint32_t, std::uint32_t> subtree_nodes;
    auto count_nodes = [&](auto &&self, std::uint32_t n) -> std::uint32_t {
        if (n <= 8)
            return 1;
        if (auto it = subtree_nodes.find(n); it != subtree_nodes.end())
            return it->second;
        const auto total = 1 + self(self, n / 2) + self(self, n - n / 2);
        subtree_nodes.emplace(n, total);
        return total;
    };
    geometry.pick_nodes.resize(count_nodes(count_nodes, std::uint32_t(geometry.triangles.size())));
    auto nodes_for = [&](std::uint32_t n) -> std::uint32_t {
        return n <= 8 ? 1 : subtree_nodes.at(n);
    };
    const unsigned parallel_depth = [] {
        unsigned d = 0;
        for (unsigned hw = std::max(1u, std::thread::hardware_concurrency()); (1u << d) < hw * 2 && d < 8; ++d)
        {
        }
        return d;
    }();
    auto build_node = [&](auto &&self, std::uint32_t begin, std::uint32_t end, std::uint32_t index,
                          unsigned depth) -> void {
        if (end - begin <= 8)
        {
            PickNode node;
            node.low = {1e300, 1e300, 1e300};
            node.high = {-1e300, -1e300, -1e300};
            for (auto i = begin; i < end; ++i)
            {
                const auto &t = geometry.triangles[geometry.pick_indices[i]];
                for (auto p : {t.a, t.b, t.c})
                {
                    node.low = {std::min(node.low.x, p.x), std::min(node.low.y, p.y), std::min(node.low.z, p.z)};
                    node.high = {std::max(node.high.x, p.x), std::max(node.high.y, p.y), std::max(node.high.z, p.z)};
                }
            }
            node.begin = begin;
            node.count = end - begin;
            geometry.pick_nodes[index] = node;
            return;
        }
        float low[3] = {FLT_MAX, FLT_MAX, FLT_MAX}, high[3] = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
        for (auto i = begin; i < end; ++i)
        {
            const auto &c = centroids[geometry.pick_indices[i]];
            for (int k = 0; k < 3; ++k)
            {
                low[k] = std::min(low[k], c[k]);
                high[k] = std::max(high[k], c[k]);
            }
        }
        const float ex = high[0] - low[0], ey = high[1] - low[1], ez = high[2] - low[2];
        const int axis = ex >= ey && ex >= ez ? 0 : ey >= ez ? 1 : 2;
        auto middle = begin + (end - begin) / 2;
        std::nth_element(geometry.pick_indices.begin() + begin, geometry.pick_indices.begin() + middle,
                         geometry.pick_indices.begin() + end,
                         [&](auto x, auto y) { return centroids[x][axis] < centroids[y][axis]; });
        const std::uint32_t left = index + 1, right = index + 1 + nodes_for(middle - begin);
        if (end - begin >= 65536)
            pick_index_checkpoint();
        if (depth < parallel_depth && end - begin >= 32768)
        {
            auto job = std::async(std::launch::async,
                                  [&, begin, middle, left, depth] { self(self, begin, middle, left, depth + 1); });
            self(self, middle, end, right, depth + 1);
            job.get();
        }
        else
        {
            self(self, begin, middle, left, depth + 1);
            self(self, middle, end, right, depth + 1);
        }
        auto &node = geometry.pick_nodes[index];
        const auto &l = geometry.pick_nodes[left];
        const auto &r = geometry.pick_nodes[right];
        node.low = {std::min(l.low.x, r.low.x), std::min(l.low.y, r.low.y), std::min(l.low.z, r.low.z)};
        node.high = {std::max(l.high.x, r.high.x), std::max(l.high.y, r.high.y), std::max(l.high.z, r.high.z)};
        node.left = left;
        node.right = right;
    };
    build_node(build_node, 0, std::uint32_t(geometry.triangles.size()), 0, 0);
}
void material_range_count(Geometry &g, std::size_t first, std::size_t count, MaterialKey key,
                          std::uint32_t lod_code = UINT_MAX)
{
    if (!count)
        return;
    if (!key.guid && !key.name.empty())
    {
        auto [found, inserted] = g.material_guids.try_emplace(key.name, 0);
        if (inserted)
        {
            std::lock_guard asset_lock(map_assets_mutex());
            if (const auto *binding = map_assets_get_material(key.name); binding && *binding)
                found->second = binding->guid;
        }
        key.guid = found->second;
    }
    if (!g.material_ranges.empty() && g.material_ranges.back().first + g.material_ranges.back().count == first &&
        g.material_ranges.back().material == key && g.material_ranges.back().lod_code == lod_code)
    {
        g.material_ranges.back().count += count;
        return;
    }
    g.material_ranges.push_back({first, count, std::move(key), lod_code});
}
void material_range(Geometry &g, std::size_t first, MaterialKey key, std::uint32_t lod_code /* = UINT_MAX */)
{
    material_range_count(g, first, g.solid.size() - first, std::move(key), lod_code);
}
std::array<double, 2> material_dimensions(std::string_view name)
{
    std::lock_guard asset_lock(map_assets_mutex());
    auto *binding = map_assets_get_material(name);
    if (binding && *binding && binding->texture_view())
    {
        const auto d = binding->texture_dimensions();
        if (d[0] && d[1])
            return {double(d[0]), double(d[1])};
    }
    return {256, 256}; // logical full-res dims: never the streamed resident resource
}
std::array<double, 2> brush_uv(Vec3 p, Vec3 normal, const Face &face, std::array<double, 2> dimensions)
{
    Vec3 u, v;
    double x = std::abs(normal.x), y = std::abs(normal.y), z = std::abs(normal.z);
    if (z >= x && z >= y)
    {
        u = {1, 0, 0};
        v = {0, -1, 0};
    }
    else if (x >= y)
    {
        u = {0, 1, 0};
        v = {0, 0, -1};
    }
    else
    {
        u = {1, 0, 0};
        v = {0, 0, -1};
    }
    double angle = face.uv.rotation * .017453292519943295, c = std::cos(angle), sn = std::sin(angle);
    auto ru = u * c - v * sn, rv = u * sn + v * c;
    return {(dot(p, ru) / face.uv.scale_u + face.uv.shift_u) / dimensions[0],
            (dot(p, rv) / face.uv.scale_v + face.uv.shift_v) / dimensions[1]};
}
// Texture size of each material slot a projected terrain draws with, plus one for triangles without a material.
// Empty for terrain that keeps its own UVs. A layered terrain draws with one slot, its first layer.
std::vector<std::array<double, 2>> terrain_projection_sizes(const TerrainMesh &terrain)
{
    std::vector<std::array<double, 2>> sizes;
    if (terrain.uv_projection)
        for (std::size_t i = 0; i < (terrain.material_layers.empty() ? terrain.materials.size() + 1 : 1); ++i)
            sizes.push_back(material_dimensions(terrain_draw_material(terrain, i)));
    return sizes;
}
std::array<std::array<double, 2>, 3> terrain_triangle_uvs(const TerrainMesh &terrain, const TerrainTriangle &triangle,
                                                          const std::vector<std::array<double, 2>> &sizes,
                                                          std::size_t slot)
{
    std::array<std::array<double, 2>, 3> uvs;
    std::array<Vec3, 3> p;
    for (std::size_t i = 0; i < 3; ++i)
    {
        const auto &v = terrain.vertices[triangle.indices[i]];
        uvs[i] = v.uv;
        p[i] = {v.position.x, v.position.y, v.position.z};
    }
    if (!terrain.uv_projection)
        return uvs;
    const auto normal = cross(p[1] - p[0], p[2] - p[0]);
    for (std::size_t i = 0; i < 3; ++i)
    {
        const auto texel = brush_texel_uv(p[i], normal, *terrain.uv_projection);
        uvs[i] = {texel[0] / sizes[slot][0], texel[1] / sizes[slot][1]};
    }
    return uvs;
}
// Layered terrain draws one run per layer pair (terrain_triangle_layers), as the map build does: the run key is
// first layer in draw order * layers + second one, both the same for a triangle with one layer.
std::size_t terrain_run_key(const TerrainTriangleLayers &pair, std::size_t layers)
{
    return pair.top == kNoTerrainLayer ? pair.strongest * (layers + 1) : pair.top * layers + pair.base;
}
std::size_t terrain_run_keys(const TerrainMesh &terrain)
{
    const auto layers = terrain.material_layers.size();
    return layers ? layers * layers : terrain.materials.size() + 1;
}
TerrainTriangleLayers terrain_draw_layers(const TerrainMesh &terrain, const std::array<TerrainLayerWeights, 3> &corners)
{
    auto layers = terrain_triangle_layers(corners, terrain.material_layers.size());
    if (terrain.kind != TerrainMeshKind::Surface) // only surfaces compile to a blend; the others keep one layer
    {
        layers = {};
        layers.strongest = layers.base = terrain_triangle_layers(corners, terrain.material_layers.size()).strongest;
    }
    return layers;
}
struct TerrainDrawTriangle
{
    const TerrainTriangle *triangle{};
    std::size_t key{};
    TerrainTriangleLayers layers;
};
// Triangles of painted terrain in draw order: grouped by run key, in mesh order inside a run, so paint does not split
// the terrain into a draw per patch.
std::vector<TerrainDrawTriangle> terrain_draw_order(const TerrainMesh &terrain, std::span<const TerrainTriangle> triangles)
{
    std::vector<TerrainDrawTriangle> out;
    if (terrain.material_layers.empty())
        return out;
    out.reserve(triangles.size());
    for (const auto &triangle : triangles)
    {
        std::array<TerrainLayerWeights, 3> corners;
        for (std::size_t c = 0; c < corners.size(); ++c)
            corners[c] = terrain.vertices[triangle.indices[c]].material_weights;
        const auto layers = terrain_draw_layers(terrain, corners);
        out.push_back({&triangle, terrain_run_key(layers, terrain.material_layers.size()), layers});
    }
    std::stable_sort(out.begin(), out.end(), [](const auto &a, const auto &b) { return a.key < b.key; });
    return out;
}
// The material of a run: one layer, or the pair with the layers outside it (shown until the game blend is ready).
MaterialKey terrain_run_material(const TerrainMesh &terrain, std::size_t run)
{
    MaterialKey key;
    key.decal = terrain.kind == TerrainMeshKind::Decal;
    if (terrain.material_layers.empty())
    {
        key.name = terrain_draw_material(terrain, run);
        return key;
    }
    const auto top = run / terrain.material_layers.size(), base = run % terrain.material_layers.size();
    key.name = terrain.material_layers.at(top);
    if (top == base)
        return key;
    TerrainTriangleLayers pair;
    pair.base = base;
    pair.top = top;
    const auto order = terrain_layer_order(pair, terrain.material_layers.size());
    for (std::size_t i = 1; i < order.size(); ++i)
        if (order[i] != kNoTerrainLayer)
            key.layers[i - 1] = terrain.material_layers[order[i]];
    key.blend = true;
    return key;
}
// Vertex weights of a corner of painted terrain; lightmap and water positions keep their places.
void set_terrain_weights(Vertex &out, const TerrainMesh &terrain, const TerrainTriangleLayers &layers,
                         std::uint32_t vertex, std::size_t corner)
{
    const auto &v = terrain.vertices[vertex];
    out.weights = terrain_layer_vertex_weights(layers, v.material_weights, corner, terrain.material_layers.size());
    if (layers.top == kNoTerrainLayer)
        out.weights[0] = v.color[3] / 255.f; // as compiled (compile_vertex_alpha)
    if (v.lightmap_uv[0] >= 0)
    {
        out.weights[2] = -1 - v.lightmap_uv[0];
        out.weights[3] = -1 - v.lightmap_uv[1];
    }
    if (v.water_depth >= 0)
        out.weights[1] = -1 - v.water_depth / 1024.f;
}
void request_surface(Geometry &g, std::string_view name)
{
    if (name.empty() || !g.requested_materials.emplace(name).second)
        return;
    // Editor roles (default face material, embedded tool surfaces) have no game package provider.
    if (world_material_editor_only(name))
        return;
    map_assets_request_material(name);
    if (!map_assets_get_material(name) && g.asset_warnings.size() < 16)
    {
        auto status = map_assets_status(name, MapAssetKind::Material);
        g.asset_warnings.push_back(std::string(name) + ": " +
                                   (status.pending           ? "loading"
                                    : status.blocker.empty() ? "no loaded package has this material"
                                                             : status.blocker));
    }
}
std::size_t retained_geometry_bytes(const Geometry &g)
{
    std::size_t bytes = sizeof(g) + g.solid.capacity() * sizeof(Vertex) + g.lines.capacity() * sizeof(Vertex) +
                        g.triangles.capacity() * sizeof(Triangle) + g.pick_nodes.capacity() * sizeof(PickNode) +
                        g.pick_indices.capacity() * sizeof(std::uint32_t) +
                        g.material_ranges.capacity() * sizeof(MaterialRange) +
                        g.faces.capacity() * sizeof(FaceOutline) + g.object_bounds.capacity() * sizeof(MoveSnapBounds) +
                        g.terrain_ranges.capacity() * sizeof(TerrainRange) +
                        g.model_lods.capacity() * sizeof(ModelLodGroup) + g.lights.capacity() * sizeof(ViewportLight) +
                        (g.solid_objects.capacity() + g.line_objects.capacity() + g.hidden_solid.capacity()) *
                            sizeof(SolidObjectRange) +
                        g.id_index.capacity() * sizeof(Geometry::IdSlot) +
                        g.selection_applied.capacity() * sizeof(ObjectId) + g.surface_ids.bucket_count() * sizeof(void *) + g.surface_ids.size() * 32 +
                        g.face_first.bucket_count() * sizeof(void *) + g.face_first.size() * 32;
    for (const auto &range : g.terrain_ranges)
        bytes += range.source_vertices.capacity() * sizeof(std::uint32_t);
    for (const auto &face : g.faces)
        bytes += face.points.capacity() * sizeof(Vec3);
    for (const auto &range : g.material_ranges)
    {
        bytes += range.material.name.capacity();
        for (const auto &layer : range.material.layers)
            bytes += layer.capacity();
    }
    for (const auto &warning : g.asset_warnings)
        bytes += warning.capacity() + sizeof(std::string);
    /* prop instances, probe records, tangents, block hashes, prop grid and the per-prop/model indexes (hash nodes ~32 B
     * + payload) */
    bytes +=
        g.props.capacity() * sizeof(PropInstance) + g.prop_lighting.capacity() * sizeof(map::ModelInstanceGpu) +
        g.solid_tangents.capacity() * sizeof(map::NativeTangent) +
        g.vertex_block_hashes.capacity() * sizeof(std::uint64_t) +
        (g.prop_grid.items.capacity() + g.prop_grid.start.capacity() + g.prop_lighting_group.capacity() +
         g.prop_lighting_rep.capacity() + g.prop_lighting_rep_order.capacity() + g.sky_prop_indices.capacity()) *
            sizeof(std::uint32_t) +
        g.prop_grid.bounds.capacity() * sizeof(std::array<float, 6>) + g.prop_grid.selected.capacity() +
        g.prop_grid.fade.capacity() * sizeof(float) + g.prop_model_screen.capacity() +
        g.prop_models.capacity() * sizeof(std::shared_ptr<const ModelPreview>) +
        (g.prop_model_names.capacity() + g.prop_model_keys.capacity()) * sizeof(std::string) +
        (g.prop_lighting_group_index.size() + g.sky_props.size() + g.deferred_models.size() + g.filtered.size() +
         g.prop_model_index.size() + g.pending_props.size()) *
            48 +
        (g.prop_lighting_group_index.bucket_count() + g.sky_props.bucket_count() + g.deferred_models.bucket_count() +
         g.filtered.bucket_count() + g.prop_model_index.bucket_count() + g.pending_props.bucket_count()) *
            sizeof(void *);
    bytes += g.pending_order.capacity() * sizeof(Geometry::PendingModel);
    for (const auto &item : g.pending_order)
        bytes += item.name.capacity();
    for (const auto &name : g.prop_model_names)
        bytes += name.capacity();
    for (const auto &key : g.prop_model_keys)
        bytes += key.capacity();
    for (const auto &[name, list] : g.pending_props)
        bytes += name.capacity() + list.capacity() * sizeof(std::uint32_t);
    return bytes;
}
std::uint64_t visibility_key(const State &s)
{
    std::uint64_t key =
        std::hash<std::string>{}(s.hidden_prefixes) ^
        (std::uint64_t(s.hide_point_markers) | std::uint64_t(s.hide_decals) << 1 | std::uint64_t(s.hide_triggers) << 2);
    key ^= s.visibility_generation * 0x2545f4914f6cdd1dull;
    key ^= std::uint64_t(std::bit_cast<std::uint32_t>(s.effects.marker_size)) * 0x9e3779b97f4a7c15ull;
    // marker_distance is not a build input: every marker is built, the distance is applied per frame.
    return key;
}
// Hot-path property access without the copy Entity::property makes.
const std::string &entity_value(const Entity &e, std::string_view key)
{
    static const std::string none;
    for (const auto &p : e.properties)
        if (p.first == key)
            return p.second;
    return none;
}
// Locale-free parse of `count` whitespace-separated numbers; the whole text must be consumed unless `prefix`.
bool parse_numbers(std::string_view text, double *out, unsigned count, bool prefix = false)
{
    const char *at = text.data();
    const char *end = at + text.size();
    auto space = [](char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    };
    for (unsigned i = 0; i < count; ++i)
    {
        while (at < end && space(*at))
            ++at;
        if (at < end && *at == '+')
            ++at;
        if (at == end)
            return false;
        const auto r = std::from_chars(at, end, out[i]);
        if (r.ec != std::errc{} || (r.ptr < end && !space(*r.ptr)))
            return false;
        at = r.ptr;
    }
    if (prefix)
        return true;
    while (at < end && space(*at))
        ++at;
    return at == end;
}
void asset_warn(Geometry &g, const std::string &name, std::string why)
{
    if (g.asset_warnings.size() < 16)
        g.asset_warnings.push_back(name + ": " + std::move(why));
}
// One request/get/status per distinct model name and build (not per entity).
struct ModelLookup
{
    std::shared_ptr<const ModelPreview> model;
    bool pending{}, valid{true};
    std::string blocker;
    map::animated::Motion motion{}; // what the model can play (map_animated_props.hpp)
};
// One locked snapshot (recursive mutex, same as map_assets_poll): the model cannot complete between the get and status
// queries.
#include "map_editor_prop_body.inl"

ModelLookup lookup_model(const std::string &name, bool sky = false)
{
    ModelLookup out;
    std::lock_guard asset_lock(map_assets_mutex());
    if (sky)
        map_assets_request_sky_model(name);
    else
        map_assets_request_model(name);
    out.model = map_assets_get_model(name);
    if (!out.model)
    {
        auto status = map_assets_status(name, MapAssetKind::Model);
        out.pending = status.pending;
        out.blocker = std::move(status.blocker);
        // "*N" names are inline BSP model references, never package assets: not worth waiting for the catalog.
        if (name.starts_with('*') && out.pending)
        {
            out.pending = false;
            out.blocker = "No loaded package has this asset";
        }
        return out;
    }
    out.motion = map::animated::motion_of(out.model->source_guid);
    for (const auto &mesh : out.model->submeshes)
        if (mesh.bodymodel == 0 && mesh.lod <= 7 &&
            (mesh.index_count % 3 || mesh.first_index > out.model->indices.size() ||
             mesh.index_count > out.model->indices.size() - mesh.first_index))
            out.valid = false;
    return out;
}
// Model entity origin/angles/modelscale; returns null or the reason the entity falls back to a marker.
const char *parse_prop_transform(const Entity &entity, PropTransform &t)
{
    double v[3];
    if (const auto &o = entity_value(entity, "origin"); !o.empty())
    {
        if (!parse_numbers(o, v, 3))
        {
            std::istringstream input(o);
            input.imbue(std::locale::classic());
            std::string extra;
            if (!(input >> t.origin.x >> t.origin.y >> t.origin.z) || (input >> extra))
                return "its origin or angles are not numbers, so only a marker is shown";
        }
        else
            t.origin = {v[0], v[1], v[2]};
    }
    if (const auto &a = entity_value(entity, "angles"); !a.empty())
    {
        if (!parse_numbers(a, v, 3))
            return "its origin or angles are not numbers, so only a marker is shown";
        t.angles = {v[0], v[1], v[2]};
    }
    if (const auto &m = entity_value(entity, "modelscale"); !m.empty())
    {
        if (!parse_numbers(m, v, 1))
            return "its modelscale is not a number, so only a marker is shown";
        t.scale = v[0];
    }
    // A stored distance above 0 is used as it is, an infinite one (it ships) never fades; anything else is automatic.
    if (const auto &f = entity_value(entity, "fademaxdist"); !f.empty() && parse_numbers(f, v, 1) && v[0] > 0)
        t.fade = v[0];
    for (double value : {t.origin.x, t.origin.y, t.origin.z, t.angles.x, t.angles.y, t.angles.z, t.scale})
        if (!std::isfinite(value))
            return "its position is not a usable number";
    if (t.scale < .001 || t.scale > 10000)
        return "its modelscale must be between 0.001 and 10000";
    return nullptr;
}
std::optional<Vec3> marker_vec3(std::string_view text)
{
    double v[3];
    if (text.empty() || !parse_numbers(text, v, 3))
        return std::nullopt;
    for (double x : v)
        if (!std::isfinite(x))
            return std::nullopt;
    return Vec3{v[0], v[1], v[2]};
}
// A colour that carries class identity: parseable and not neutral (a grey/white default says nothing about the class).
std::optional<Vec3> marker_color(std::string_view text)
{
    auto c = marker_vec3(text);
    if (!c)
        return std::nullopt;
    const double hi = std::max({c->x, c->y, c->z}), lo = std::min({c->x, c->y, c->z});
    if (hi <= lo || hi <= 0)
        return std::nullopt;
    const double scale = hi > 1 ? 1. / 255. : 1.;
    return Vec3{std::clamp(c->x * scale, 0., 1.), std::clamp(c->y * scale, 0., 1.), std::clamp(c->z * scale, 0., 1.)};
}
std::uint64_t marker_hash(std::string_view text)
{
    std::uint64_t h = 14695981039346656037ull;
    for (unsigned char c : text)
    {
        h ^= std::uint64_t(std::tolower(c));
        h *= 1099511628211ull;
    }
    return h;
}
Vec3 marker_hsv(double h, double s, double v)
{
    h = (h - std::floor(h)) * 6;
    const int i = int(h) % 6;
    const double f = h - std::floor(h), p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    switch (i)
    {
    case 0:
        return {v, t, p};
    case 1:
        return {q, v, p};
    case 2:
        return {p, v, t};
    case 3:
        return {p, q, v};
    case 4:
        return {t, p, v};
    default:
        return {v, p, q};
    }
}
// Family (text before the first '_') picks the hue; the full classname nudges hue, saturation and value so classes of
// one family stay related but distinguishable.
Vec3 marker_class_color(std::string_view cls)
{
    const auto family = cls.substr(0, cls.find('_'));
    const auto fh = marker_hash(family), ch = marker_hash(cls);
    auto unit = [](std::uint64_t x, unsigned shift) {
        return double((x >> shift) & 0xffff) / 65535.;
    };
    return marker_hsv(unit(fh, 0) + (unit(ch, 0) - .5) * .08, .5 + .4 * unit(ch, 16), .62 + .33 * unit(ch, 32));
}
std::optional<std::string_view> schema_default(const S3EntityClass *schema, std::string_view key)
{
    if (!schema)
        return std::nullopt;
    auto same = [&](std::string_view a) {
        return a.size() == key.size() && std::equal(a.begin(), a.end(), key.begin(), [](char x, char y) {
                   return std::tolower((unsigned char)x) == std::tolower((unsigned char)y);
               });
    };
    for (const auto &f : schema->fields)
        if (f.is_key() && same(f.name) && f.default_value)
            return f.default_value;
    return std::nullopt;
}
bool schema_has_key(const S3EntityClass *schema, std::string_view key)
{
    if (!schema)
        return false;
    for (const auto &f : schema->fields)
        if (f.is_key() && f.name.size() == key.size() &&
            std::equal(f.name.begin(), f.name.end(), key.begin(),
                       [](char x, char y) { return std::tolower((unsigned char)x) == std::tolower((unsigned char)y); }))
            return true;
    return false;
}
const ClassMarkerDefaults &class_marker_defaults(MarkerDefaultsCache &cache, const std::string &cls)
{
    auto [it, added] = cache.try_emplace(cls);
    if (!added)
        return it->second;
    auto &d = it->second;
    const auto *schema = rb_find_entity_s3(cls);
    if (auto v = schema_default(schema, "rendercolor"))
        d.color = marker_color(*v);
    if (auto lo = schema_default(schema, "mins"), hi = schema_default(schema, "maxs"); lo && hi)
    {
        auto a = marker_vec3(*lo), b = marker_vec3(*hi);
        if (a && b && a->x < b->x && a->y < b->y && a->z < b->z)
        {
            d.mins = a;
            d.maxs = b;
        }
    }
    if (auto v = schema_default(schema, "angles"))
        d.angles = marker_vec3(*v);
    d.oriented = schema_has_key(schema, "angles");
    d.derived_color = marker_class_color(cls);
    if (const auto *type = entity_previews::type_style(cls))
    {
        d.type_color = type->color;
        d.fill = type->fill;
    }
    return d;
}
MarkerStyle marker_style(MarkerDefaultsCache &cache, const Entity &e, const std::string &cls, double size)
{
    const auto &d = class_marker_defaults(cache, cls);
    MarkerStyle m;
    m.typed = d.type_color.has_value();
    m.color = m.typed ? *d.type_color
                      : marker_color(entity_value(e, "rendercolor")).value_or(d.color.value_or(d.derived_color));
    m.fill = d.fill;
    auto lo = marker_vec3(entity_value(e, "mins")), hi = marker_vec3(entity_value(e, "maxs"));
    if (lo && hi && lo->x < hi->x && lo->y < hi->y && lo->z < hi->z)
    {
        m.mins = *lo;
        m.maxs = *hi;
        m.region = true;
    }
    else if (d.mins)
    {
        m.mins = *d.mins;
        m.maxs = *d.maxs;
    }
    else
    {
        const double h = std::max(size, 1.) * .5;
        m.mins = {-h, -h, -h};
        m.maxs = {h, h, h};
    }
    const auto authored = marker_vec3(entity_value(e, "angles"));
    m.oriented = authored || d.oriented;
    m.angles = authored.value_or(d.angles.value_or(Vec3{}));
    // The viewport draws the effect itself, so its marker is an outline that does not cover it.
    m.region = m.region || placed_effect_class(cls);
    return m;
}
std::string marker_label_text(const Entity &e, const std::string &cls)
{
    // The entity's own name; a world RUI panel without one is named by the first text it displays.
    if (const auto &name = entity_value(e, "targetname"); !name.empty())
        return name;
    if (!e.property(map_scripts::world_rui_key).empty())
        for (const auto &[key, value] : e.properties)
            if (key.starts_with(map_scripts::world_rui_arg_prefix) && value.starts_with("string:"))
                if (const auto text = value.substr(7, value.find('\n') == std::string::npos ? std::string::npos
                                                                                          : value.find('\n') - 7);
                    !text.empty())
                    return text;
    // A live camera goes by the name its screens use, a VGUI screen by its layout.
    for (const auto key : {map_scripts::camera_key, map_scripts::vgui_key})
        if (const auto value = e.property(key); !value.empty())
            return std::string(value);
    return cls;
}
// Point-marker outline: this shade of the marker colour (build_scene; entity_marker_outline for other modules).
constexpr double marker_outline_shade = .6;
// Forward (+X after Source pitch/yaw) and an arrowhead, sized from the marker extent.
// The arrow's segments (shaft, then 4 head strokes); shared with entity_marker (rsr/map_entity_marker.hpp).
std::array<std::array<Vec3, 2>, 5> marker_arrow_segments(Vec3 center, const MarkerStyle &m)
{
    const double pitch = m.angles.x * .017453292519943295, yaw = m.angles.y * .017453292519943295;
    const Vec3 forward{cos(pitch) * cos(yaw), cos(pitch) * sin(yaw), -sin(pitch)}, side{-sin(yaw), cos(yaw), 0},
        up = cross(forward, side);
    const double reach = std::max({m.maxs.x - m.mins.x, m.maxs.y - m.mins.y, m.maxs.z - m.mins.z}), head = reach * .3;
    const Vec3 tip = center + forward * reach * 1.25, back = tip - forward * head;
    std::array<std::array<Vec3, 2>, 5> out{};
    out[0] = {center, tip};
    int k = 1;
    for (const auto &offset : {side, side * -1., up, up * -1.})
        out[k++] = {tip, back + offset * head * .5};
    return out;
}
void marker_arrow(Geometry &g, Vec3 center, const MarkerStyle &m, Vec3 color, float selected)
{
    for (const auto &s : marker_arrow_segments(center, m))
        line(g, s[0], s[1], color, selected);
}
// Adds one instanced prop (rows, bounds, probe record) for a loaded model; used by build() and append_arrived_props().
// Instance transform rows, bounding sphere and local bounds of one prop (pure: safe on worker threads).
void prop_instance_geometry(const ModelPreview &model_ref, const PropTransform &t, PropInstance &prop)
{
    const auto *model = &model_ref;
    const double pitch = t.angles.x * .017453292519943295, yaw = t.angles.y * .017453292519943295,
                 roll = t.angles.z * .017453292519943295, cp = cos(pitch), sp = sin(pitch), cy = cos(yaw),
                 sy = sin(yaw), cr = cos(roll), sr = sin(roll);
    const double scale = t.scale;
    const Vec3 origin = t.origin;
    auto rotate = [&](Vec3 p) {
        double y = cr * p.y - sr * p.z, z = sr * p.y + cr * p.z, x = cp * p.x + sp * z;
        z = -sp * p.x + cp * z;
        return Vec3{cy * x - sy * y, sy * x + cy * y, z};
    };
    const Vec3 local_center{(model->bounds_min[0] + model->bounds_max[0]) * .5,
                            (model->bounds_min[1] + model->bounds_max[1]) * .5,
                            (model->bounds_min[2] + model->bounds_max[2]) * .5},
        local_extent{(model->bounds_max[0] - model->bounds_min[0]) * .5,
                     (model->bounds_max[1] - model->bounds_min[1]) * .5,
                     (model->bounds_max[2] - model->bounds_min[2]) * .5};
    const Vec3 axes[3] = {rotate({1, 0, 0}) * scale, rotate({0, 1, 0}) * scale, rotate({0, 0, 1}) * scale};
    const double origin_values[3] = {origin.x, origin.y, origin.z};
    for (unsigned row = 0; row < 3; ++row)
    {
        const double values[3] = {row == 0   ? axes[0].x
                                  : row == 1 ? axes[0].y
                                             : axes[0].z,
                                  row == 0   ? axes[1].x
                                  : row == 1 ? axes[1].y
                                             : axes[1].z,
                                  row == 0   ? axes[2].x
                                  : row == 1 ? axes[2].y
                                             : axes[2].z};
        for (unsigned column = 0; column < 3; ++column)
            prop.rows[row * 4 + column] = float(values[column]);
        prop.rows[row * 4 + 3] = float(origin_values[row]);
    }
    const auto center = origin + rotate(local_center) * scale;
    prop.sphere = {float(center.x), float(center.y), float(center.z),
                   float(std::max(.01, length(local_extent) * scale))};
    for (unsigned axis = 0; axis < 3; ++axis)
    {
        prop.local_low[axis] = model->bounds_min[axis];
        prop.local_high[axis] = model->bounds_max[axis];
    }
    prop.scale_squared = float(scale * scale);
    /* Retail static-prop fade distance: authored sprp fade, else model flag 0x800 (no forced
    fade) -> 227023.36, else studiohdr fadeDistance * scale, else max(model_defaultFadeDistMin 400, half diagonal of the
    model bounds * scale
    * model_defaultFadeDistScale 40); never below 100. cull_props rejects beyond it. */
    /* Constants from formats/profiles/formats/rbsp47.json "static_prop_fade"; without that profile props never fade. */
    const auto &fade_profile = static_prop_fade_profile();
    double fade = t.fade;
    if (!fade_profile.present)
        fade = std::numeric_limits<double>::infinity();
    else if (fade <= 0)
    {
        if (model->studio_flags & fade_profile.no_forced_fade_flag)
            fade = fade_profile.no_fade_distance;
        else if (model->fade_distance > 0)
            fade = double(model->fade_distance) * scale;
        else
            fade = std::max(fade_profile.default_min, length(local_extent) * scale * fade_profile.default_scale);
    }
    fade = std::max(fade, fade_profile.floor);
    prop.fade_squared = float(fade * fade);
    /* Gather weight: staticProp_no_fade_scalar 0.7 for no-fade props, else 1, over the squared diagonal
    of the rotated (unscaled) bounds box; scaled-up props use the scaled box so they are never rejected earlier than
    their size warrants. */
    {
        const Vec3 r0 = rotate({1, 0, 0}), r1 = rotate({0, 1, 0}), r2 = rotate({0, 0, 1});
        const Vec3 half{
            std::abs(r0.x) * local_extent.x + std::abs(r1.x) * local_extent.y + std::abs(r2.x) * local_extent.z,
            std::abs(r0.y) * local_extent.x + std::abs(r1.y) * local_extent.y + std::abs(r2.y) * local_extent.z,
            std::abs(r0.z) * local_extent.x + std::abs(r1.z) * local_extent.y + std::abs(r2.z) * local_extent.z};
        const double diagonal = std::max(1., 2 * length(half) * std::max(1., scale));
        prop.gather_inv = float((fade >= fade_profile.no_fade_distance ? fade_profile.no_fade_gather_scalar : 1.) /
                                (diagonal * diagonal));
    }
}
// Model slot of a prop model; the first use requests its materials.
std::uint32_t prop_model_slot(Geometry &g, const Entity &entity, const std::string &name,
                              const std::shared_ptr<const ModelPreview> &model)
{
    auto key = prop_slot_key(entity, name, *model);
    auto [found, added] = g.prop_model_index.try_emplace(key, std::uint32_t(g.prop_models.size()));
    if (added)
    {
        g.prop_models.push_back(model);
        g.prop_model_names.push_back(name);
        g.prop_model_keys.push_back(std::move(key));
        for (const auto &mesh : model->submeshes)
        {
            if (mesh.bodymodel)
                continue;
            std::uint32_t slot = mesh.material_slot;
            if (!model->skin_families.empty() && slot < model->skin_families[0].size())
                slot = model->skin_families[0][slot];
            if (slot >= model->materials.size())
                continue;
            const auto &material = model->materials[slot];
            if (material.guid)
                map_assets_request_material_guid(material.guid);
            else
                request_surface(g, material.name);
        }
    }
    return found->second;
}
// Source identity alone is insufficient if the model asset differs.
void map_portal_prop(const Geometry &g, PropInstance &prop)
{
    if (!g.portal_data || prop.screen)
        return;
    auto id = g.portal_data->lookup(prop.id);
    if (id == map::portal::none || id < g.portal_data->meshEnd)
        return;
    for (auto p : prop_corners(prop))
        if (!g.portal_data->bounds[id].contains(p, 1))
            return;
    prop.portal_id = id;
}
// Appends a finished instance (model, id, selected, lighting set) and its statistics.
void commit_prop(Geometry &g, const PropInstance &prop, const ModelPreview &model, unsigned lod,
                 std::size_t &model_triangles)
{
    if (prop.screen)
    {
        if (g.prop_model_screen.size() <= prop.model)
            g.prop_model_screen.resize(prop.model + 1, 0);
        g.prop_model_screen[prop.model] = 1;
    }
    if (prop.selected)
        for (auto p : prop_corners(prop))
        {
            if (!g.selected)
            {
                g.low = g.high = p;
                g.selected = true;
            }
            else
            {
                g.low = {std::min(g.low.x, p.x), std::min(g.low.y, p.y), std::min(g.low.z, p.z)};
                g.high = {std::max(g.high.x, p.x), std::max(g.high.y, p.y), std::max(g.high.z, p.z)};
            }
        }
    g.props.push_back(prop);
    ++g.model_instances;
    for (const auto &mesh : model.submeshes)
        if (!mesh.bodymodel && mesh.lod == lod)
            model_triangles += mesh.index_count / 3;
    g.model_triangles = model_triangles;
}
// Adds one instanced prop (rows, bounds, probe record) for a loaded model; used by append_arrived_props() (build()
// batches the same steps).
bool append_prop_instance(const State &s, Geometry &g, const Entity &entity, const std::string &name,
                          const std::shared_ptr<const ModelPreview> &model, const PropTransform &t,
                          std::size_t &model_triangles)
{
    const unsigned lod = prop_preview_lod(*model);
    if (lod == UINT_MAX)
    {
        asset_warn(g, name, "the model has no shape to draw, so only a marker is shown");
        return false;
    }
    PropInstance prop;
    prop_instance_geometry(*model, t, prop);
    prop.model = prop_model_slot(g, entity, name, model);
    prop.id = entity.id;
    prop.selected = selected(s, entity.id);
    prop.lighting =
        prop_probe_record(g, entity, t.origin, prop, std::uint32_t(&entity - s.editor.document().entities.data()));
    map_portal_prop(g, prop);
    commit_prop(g, prop, *model, lod, model_triangles);
    return true;
}
// Large trivially-copyable arrays a GeometryDelta holds as changed blocks (all other members stay in
// GeometryDelta::small). Not solid_tangents (the canvas moves it out on upload) nor vertex_block_hashes (rebuilt
// exactly by apply_geometry_delta).
template <class A, class B, class F> void geometry_delta_arrays(A &a, B &b, F &&f)
{
    f(a.solid, b.solid);
    f(a.lines, b.lines);
    f(a.triangles, b.triangles);
    f(a.pick_nodes, b.pick_nodes);
    f(a.pick_indices, b.pick_indices);
    f(a.props, b.props);
    f(a.prop_lighting, b.prop_lighting);
    f(a.object_bounds, b.object_bounds);
}
template <class V, class T = typename V::value_type>
std::vector<std::byte> geometry_delta_copy(const V &v, std::size_t b)
{
    const auto first = b * geometry_delta_block<T>, end = std::min(v.size(), first + geometry_delta_block<T>);
    std::vector<std::byte> out((end - first) * sizeof(T));
    std::memcpy(out.data(), v.data() + first, out.size());
    return out;
}
std::size_t geometry_delta_size(const GeometryDelta &d)
{
    std::size_t bytes =
        sizeof d + (d.kept ? retained_geometry_bytes(*d.kept) : 0) + d.arrays.capacity() * sizeof(GeometryDelta::Array);
    for (const auto &a : d.arrays)
    {
        bytes += a.blocks.capacity() * sizeof(a.blocks[0]);
        for (const auto &block : a.blocks)
            bytes += block.second.capacity();
    }
    return bytes;
}
std::size_t geometry_history_max()
{
    static const std::size_t max = [] {
        const char *v = rsr::env_setting("RSR_GEOMETRY_HISTORY_MAX_MB");
        return v ? std::size_t(std::atoll(v)) << 20 : editor_cache_budget();
    }();
    return max;
}
// Turns the retired `old` into a delta against `next`, the build replacing it (parallel block compare). Returns a
// delta without `small` (not kept) when the changed blocks alone exceed the history budget.
GeometryDelta make_geometry_delta(std::unique_ptr<Geometry> old, const Geometry &next, const GeometryKey &key,
                                  const GeometryKey &base)
{
    GeometryDelta d;
    d.key = key;
    d.base = base;
    d.base_vertex_serial = next.vertex_serial;
    d.base_prop_serial = next.prop_serial;
    std::size_t copied = 0;
    bool over = false;
    geometry_delta_arrays(*old, next, [&](auto &o, const auto &n) {
        using T = typename std::decay_t<decltype(o)>::value_type;
        static_assert(std::is_trivially_copyable_v<T>);
        constexpr auto B = geometry_delta_block<T>;
        auto &a = d.arrays.emplace_back();
        a.size = o.size();
        const std::size_t blocks = over ? 0 : (o.size() + B - 1) / B;
        std::vector<char> differs(blocks);
        parallel_ranges(blocks, 256, [&](std::size_t b0, std::size_t b1) {
            for (auto b = b0; b < b1; ++b)
            {
                const auto first = b * B, end = std::min(o.size(), first + B);
                differs[b] = std::min(n.size(), first + B) != end ||
                             std::memcmp(o.data() + first, n.data() + first, (end - first) * sizeof(T)) != 0;
            }
        });
        for (std::size_t b = 0; b < blocks && !over; ++b)
            if (differs[b])
            {
                a.blocks.emplace_back(b, geometry_delta_copy(o, b));
                copied += a.blocks.back().second.size();
                over = copied > geometry_history_max();
            }
        std::decay_t<decltype(o)>().swap(o);
    });
    if (over)
        d.arrays.clear();
    else
    {
        d.kept = std::move(old);
        d.bytes = geometry_delta_size(d);
    }
    return d;
}
// Restores `d` over the displayed geometry `cur` (its exact base) in place; `d` becomes the reverse delta.
void apply_geometry_delta(std::unique_ptr<Geometry> &cur, GeometryDelta &d)
{
    cur->prop_hash.valid = false; /* arrays rewritten in place: install hashes no longer describe them */
    const std::size_t old_solid = cur->solid.size(), old_count = old_solid + cur->lines.size();
    std::vector<std::size_t> touched[2]; // solid / lines blocks rewritten
    std::size_t index = 0;
    geometry_delta_arrays(*cur, *cur, [&](auto &c, const auto &) {
        using T = typename std::decay_t<decltype(c)>::value_type;
        constexpr auto B = geometry_delta_block<T>;
        const auto which = index++;
        auto &a = d.arrays[which];
        // Reverse blocks: every block the delta writes plus every current block the restored size truncates.
        std::vector<std::size_t> save;
        for (const auto &block : a.blocks)
            save.push_back(block.first);
        for (std::size_t b = a.size / B; b * B < c.size(); ++b)
            save.push_back(b);
        std::sort(save.begin(), save.end());
        save.erase(std::unique(save.begin(), save.end()), save.end());
        GeometryDelta::Array reverse;
        reverse.size = c.size();
        for (auto b : save)
            if (b * B < c.size())
                reverse.blocks.emplace_back(b, geometry_delta_copy(c, b));
        if constexpr (std::is_same_v<T, Vertex>)
            if (which < 2)
                touched[which] = save;
        c.resize(a.size);
        for (const auto &[b, bytes] : a.blocks)
            std::memcpy(c.data() + b * B, bytes.data(), bytes.size());
        a = std::move(reverse);
    });
    geometry_delta_arrays(*cur, *d.kept, [](auto &c, auto &other) { c.swap(other); });
    std::swap(cur, d.kept); // cur: restored small members + patched arrays
    std::swap(d.key, d.base);
    d.base_vertex_serial = cur->vertex_serial;
    d.base_prop_serial = cur->prop_serial;
    // Upload block hashes: the replaced table is exact for untouched blocks (same bytes); rehash the rest.
    auto &g = *cur;
    const auto &prev = *d.kept;
    constexpr auto U = geometry_upload_block;
    const std::size_t count = g.solid.size() + g.lines.size(), blocks = (count + U - 1) / U;
    if (g.vertex_serial && prev.vertex_serial && prev.vertex_block_hashes_serial == prev.vertex_serial &&
        prev.vertex_block_hashes.size() == (old_count + U - 1) / U)
    {
        std::vector<char> dirty(blocks, 0);
        auto mark = [&](std::size_t first, std::size_t n) {
            if (!n || first >= count)
                return;
            n = std::min(n, count - first);
            for (auto b = first / U; b <= (first + n - 1) / U; ++b)
                dirty[b] = 1;
        };
        constexpr auto VB = geometry_delta_block<Vertex>;
        for (auto b : touched[0])
            mark(b * VB, VB);
        for (auto b : touched[1])
            mark(g.solid.size() + b * VB, VB);
        if (g.solid.size() != old_solid)
        {
            const auto from = std::min(g.solid.size(), old_solid);
            mark(from, count - std::min(from, count));
        }
        if (count != old_count)
        {
            const auto from = std::min(count, old_count);
            mark(from ? from - 1 : 0, count);
        }
        g.vertex_block_hashes.assign(blocks, 0);
        for (std::size_t b = 0; b < blocks; ++b)
            g.vertex_block_hashes[b] =
                dirty[b] ? geometry_block_hash(g, b * U, std::min(count, (b + 1) * U)) : prev.vertex_block_hashes[b];
        g.vertex_block_hashes_serial = g.vertex_serial;
    }
    else
        g.vertex_block_hashes_serial = 0;
    d.bytes = geometry_delta_size(d);
}
void clear_geometry_deltas(State &s)
{
    if (s.geometry_deltas.empty())
        return;
    std::thread([old = std::move(s.geometry_deltas)]() mutable { old.clear(); }).detach();
    s.geometry_deltas.clear();
    s.geometry_delta_bytes = 0;
}
void store_geometry_delta(State &s, GeometryDelta &&d)
{
    if (!d.kept || d.bytes > geometry_history_max())
        return;
    std::erase_if(s.geometry_deltas, [&](const GeometryDelta &e) {
        if (e.key != d.key)
            return false;
        s.geometry_delta_bytes -= e.bytes;
        return true;
    });
    while (!s.geometry_deltas.empty() && s.geometry_delta_bytes + d.bytes > geometry_history_max())
    {
        s.geometry_delta_bytes -= s.geometry_deltas.back().bytes;
        s.geometry_deltas.pop_back();
    }
    s.geometry_delta_bytes += d.bytes;
    rsr::load_trace("editor: geometry history delta " + std::to_string(d.bytes >> 10) + " KiB (history " +
                    std::to_string(s.geometry_delta_bytes >> 10) + " KiB, " +
                    std::to_string(s.geometry_deltas.size() + 1) + " steps)");
    s.geometry_deltas.push_front(std::move(d));
}
// Undo/redo restore: applies the delta for `wanted` whose base is the displayed build; false when there is none.
bool restore_geometry_delta(State &s, const GeometryKey &wanted)
{
    if (!s.geometry_owner || !s.geometry_key)
        return false;
    for (auto it = s.geometry_deltas.begin(); it != s.geometry_deltas.end(); ++it)
        if (it->key == wanted && it->base == *s.geometry_key &&
            it->base_vertex_serial == s.geometry_owner->vertex_serial &&
            it->base_prop_serial == s.geometry_owner->prop_serial)
        {
            const auto start = std::chrono::steady_clock::now();
            s.geometry_delta_bytes -= it->bytes;
            apply_geometry_delta(s.geometry_owner, *it);
            /* the reversed entry can be much larger than the one applied (undoing a big insertion): re-admit it through
             * the budget */
            GeometryDelta reversed = std::move(*it);
            s.geometry_deltas.erase(it);
            store_geometry_delta(s, std::move(reversed));
            rsr::load_trace(
                "editor: geometry restored from delta in " +
                std::to_string(
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count()) +
                " ms");
            return true;
        }
    return false;
}
// Retires the displayed geometry before `wanted` replaces it (kept in history when its document state differs).
// With `next` (the build replacing it) the history keeps only a delta against `next`.
void build_retire(State &s, const GeometryKey &wanted, const Geometry *next = nullptr)
{
    if (s.geometry_history_load != s.editor.load_generation())
    {
        // Another document was loaded: its undo history starts empty, so no state of the previous document (nor the
        // geometry displayed now) can be restored. Keep none of it; the previous map's geometry is released here.
        s.geometry_history_load = s.editor.load_generation();
        s.geometry_history.clear();
        clear_geometry_deltas(s);
        s.geometry_aliases.clear();
        return;
    }
    if (s.geometry_key && s.geometry_key->asset_geometry_revision != wanted.asset_geometry_revision)
    {
        s.geometry_history.clear();
        clear_geometry_deltas(s);
    }
    if (s.geometry_key && s.geometry_key->state_id != wanted.state_id && s.geometry_owner)
    {
        try
        {
            const auto bytes = retained_geometry_bytes(s.geometry());
            // Very large geometries (open-world maps, ~0.8 GB) are not kept for undo: holding one while the next build
            // and its upload are alive was the edit-time memory peak (+~0.8 GB retained, +1.7 GB peak on Kings Canyon).
            // Undo then rebuilds.
            const std::size_t history_max = geometry_history_max();
            if (next)
            {
                store_geometry_delta(s,
                                     make_geometry_delta(std::move(s.geometry_owner), *next, *s.geometry_key, wanted));
                return;
            } // structural sharing: only the changed blocks
            {
                const auto &g = s.geometry();
                auto mb = [](std::size_t b) {
                    return std::to_string(b >> 20);
                }; // U1: per-array breakdown (sizes the structural-sharing follow-up)
                rsr::load_trace("editor: retire geometry " + mb(bytes) + " MiB" +
                                (bytes > history_max ? " (not kept)" : " (history)") +
                                " solid=" + mb(g.solid.capacity() * sizeof(Vertex)) +
                                " lines=" + mb(g.lines.capacity() * sizeof(Vertex)) +
                                " tris=" + mb(g.triangles.capacity() * sizeof(Triangle)) + " pick=" +
                                mb(g.pick_nodes.capacity() * sizeof(PickNode) + g.pick_indices.capacity() * 4) +
                                " faces=" + mb(g.faces.capacity() * sizeof(FaceOutline)) +
                                " props=" + mb(g.props.capacity() * sizeof(PropInstance)) +
                                " prop_lighting=" + mb(g.prop_lighting.capacity() * sizeof(map::ModelInstanceGpu)) +
                                " tangents=" + mb(g.solid_tangents.capacity() * sizeof(map::NativeTangent)) +
                                " terrain=" + std::to_string(g.terrain_ranges.size()));
            }
            if (bytes > history_max)
                return;
            s.geometry_history.store(*s.geometry_key, std::move(s.geometry_owner), bytes);
        }
        catch (const std::bad_alloc &)
        {
            s.geometry_history.clear();
        }
    }
}
// Terrain LOD statistics of the installed geometry's live (non-tombstoned) terrain ranges, as a full build counts them.
void terrain_lod_statistics(State &s)
{
    const auto &g = s.geometry();
    s.terrain_lod_source = s.terrain_lod_rendered = s.terrain_lod_layers = 0;
    for (const auto &range : g.terrain_ranges)
        if (range.id)
        {
            s.terrain_lod_source += range.lod_source;
            s.terrain_lod_rendered += range.lod_rendered;
            s.terrain_lod_layers += g.lod_terrains.contains(range.id);
        }
}
bool build_reuse(State &s, GeometryKey &wanted)
{
    wanted = scene_history_key(s);
    if (s.geometry_key && *s.geometry_key == wanted)
    {
        s.rendered_revision = s.editor.revision();
        s.rebuild = false;
        refresh_background_grid(s, false);
        selection_changed(s);
        if (!s.rebuild)
            return true;
        wanted = scene_history_key(s);
    }
    auto restored = s.geometry_history.take(wanted);
    if (restored)
    {
        build_retire(s, wanted);
        s.geometry_owner = std::move(*restored);
    }
    else if (!restore_geometry_delta(s, wanted))
        return false;
    else
        s.geometry().selection_applied_valid = false; /* delta-applied vertices: flags re-derived in one pass */
    s.geometry_key = wanted;
    s.rendered_revision = s.editor.revision();
    s.rebuild = false;
    // New geometry from history: force a full GPU upload (never a selection-only partial over the old stream) before
    // selection_changed().
    ++s.geometry_generation;
    s.partial_generation = ~std::uint64_t{0};
    s.selection_dirty.clear();
    refresh_background_grid(s, false);
    selection_changed(s);
    s.terrain_lod_cache.clear();
    s.terrain_lod_cache_bytes = 0;
    s.terrain_lod_revision = s.editor.revision();
    terrain_lod_statistics(s);
    return true;
}
void build_lod_reset(State &s)
{
    if (s.terrain_lod_revision != s.editor.revision() || s.terrain_lod_cached_settings != s.terrain_lod_settings)
    {
        s.terrain_lod_cache.clear();
        s.terrain_lod_cache_bytes = 0;
        s.terrain_lod_revision = s.editor.revision();
        s.terrain_lod_cached_settings = s.terrain_lod_settings;
    }
    s.terrain_lod_source = s.terrain_lod_rendered = s.terrain_lod_layers = 0;
}
std::atomic<std::uint64_t> build_vertex_serials{0};
void pick_index_checkpoint()
{
    build_checkpoint();
}
// Geometry::id_index kinds (positions in the vector named).
enum GeometryIdKind : std::uint8_t
{
    IdBounds,
    IdSolid,
    IdLine,
    IdTerrain,
    IdLight,
    IdProp,
    IdTriangle // Geometry::triangle_objects
};
std::array<std::size_t, 7> geometry_id_sizes(const Geometry &g)
{
    return {g.object_bounds.size(), g.solid_objects.size(), g.line_objects.size(), g.terrain_ranges.size(),
            g.lights.size(),        g.props.size(),         g.triangle_objects.size()};
}
ObjectId geometry_id_at(const Geometry &g, const Geometry::IdSlot &e)
{
    switch (e.kind)
    {
    case IdBounds:
        return e.index < g.object_bounds.size() ? g.object_bounds[e.index].id : ObjectId{};
    case IdSolid:
        return e.index < g.solid_objects.size() ? g.solid_objects[e.index].id : ObjectId{};
    case IdLine:
        return e.index < g.line_objects.size() ? g.line_objects[e.index].id : ObjectId{};
    case IdTerrain:
        return e.index < g.terrain_ranges.size() ? g.terrain_ranges[e.index].id : ObjectId{};
    case IdLight:
        return e.index < g.lights.size() ? g.lights[e.index].id : ObjectId{};
    case IdTriangle:
        return e.index < g.triangle_objects.size() ? g.triangle_objects[e.index].id : ObjectId{};
    default:
        return e.index < g.props.size() ? g.props[e.index].id : ObjectId{};
    }
}
// The id index of g, (re)built when the per-object vectors differ from the ones it was taken from (the build worker
// prebuilds it, so the UI thread normally only reads it).
const std::vector<Geometry::IdSlot> &geometry_id_index(const Geometry &g, bool force = false)
{
    const auto sizes = geometry_id_sizes(g);
    if (!force && g.id_index_serial == g.vertex_serial && g.id_index_sizes == sizes)
        return g.id_index;
    StallTimer stall_timer{"geometry-id-index"};
    auto &v = g.id_index;
    v.clear();
    v.reserve(sizes[0] + sizes[1] + sizes[2] + sizes[3] + sizes[4] + sizes[5] + sizes[6]);
    auto add = [&](const auto &items, std::uint8_t kind) {
        for (std::size_t i = 0; i < items.size(); ++i)
            v.push_back({items[i].id, i, kind});
    };
    add(g.object_bounds, IdBounds);
    add(g.solid_objects, IdSolid);
    add(g.line_objects, IdLine);
    add(g.terrain_ranges, IdTerrain);
    add(g.lights, IdLight);
    add(g.props, IdProp);
    add(g.triangle_objects, IdTriangle);
    std::sort(v.begin(), v.end(), [](const Geometry::IdSlot &a, const Geometry::IdSlot &b) {
        return a.id != b.id ? a.id < b.id : a.kind != b.kind ? a.kind < b.kind : a.index < b.index;
    });
    g.id_index_serial = g.vertex_serial;
    g.id_index_sizes = sizes;
    return v;
}
// Calls f(slot) for every position of id in g. A position that no longer holds id (vectors rewritten in place)
// rebuilds the index once and repeats the lookup.
template <class F> void for_geometry_id(const Geometry &g, ObjectId id, F &&f)
{
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        const auto &index = geometry_id_index(g, attempt != 0);
        auto [lo, hi] = std::equal_range(index.begin(), index.end(), Geometry::IdSlot{id, 0, 0},
                                         [](const Geometry::IdSlot &a, const Geometry::IdSlot &b) { return a.id < b.id; });
        if (std::all_of(lo, hi, [&](const Geometry::IdSlot &e) { return geometry_id_at(g, e) == id; }))
        {
            for (auto it = lo; it != hi; ++it)
                f(*it);
            return;
        }
    }
}
const MoveSnapBounds *geometry_object_bounds(const Geometry &g, ObjectId id)
{
    const MoveSnapBounds *found = nullptr;
    for_geometry_id(g, id, [&](const Geometry::IdSlot &slot) {
        if (slot.kind == IdBounds && !found)
            found = &g.object_bounds[slot.index];
    });
    return found;
}
// Keeps a current id index current across an in-place splice of g: `erase` lists positions that no longer hold their
// id, `add` the new ones. An erased (id, kind) re-added at another index is rewritten in place; the rest costs one
// compaction and one merge. Call with the index current for the vectors before the splice (sizes are taken after).
void id_index_splice(const Geometry &g, std::vector<Geometry::IdSlot> erase, std::vector<Geometry::IdSlot> add)
{
    auto &v = g.id_index;
    const auto less = [](const Geometry::IdSlot &a, const Geometry::IdSlot &b) {
        return a.id != b.id ? a.id < b.id : a.kind != b.kind ? a.kind < b.kind : a.index < b.index;
    };
    const auto by_id = [](const Geometry::IdSlot &a, const Geometry::IdSlot &b) { return a.id < b.id; };
    bool dead = false;
    std::vector<ObjectId> resort;
    for (const auto &e : erase)
    {
        auto [lo, hi] = std::equal_range(v.begin(), v.end(), e, by_id);
        auto at = std::find_if(lo, hi, [&](const Geometry::IdSlot &x) { return x.kind == e.kind && x.index == e.index; });
        if (at == hi)
            continue;
        auto same = std::find_if(add.begin(), add.end(),
                                 [&](const Geometry::IdSlot &x) { return x.id == e.id && x.kind == e.kind; });
        if (same != add.end())
        {
            at->index = same->index;
            add.erase(same);
            resort.push_back(e.id);
        }
        else
        {
            at->index = SIZE_MAX;
            at->kind = 0xff;
            dead = true;
        }
    }
    for (const auto id : resort)
    {
        auto [lo, hi] = std::equal_range(v.begin(), v.end(), Geometry::IdSlot{id, 0, 0}, by_id);
        std::sort(lo, hi, less);
    }
    if (dead)
        v.erase(std::remove_if(v.begin(), v.end(), [](const Geometry::IdSlot &x) { return x.kind == 0xff; }), v.end());
    if (!add.empty())
    {
        std::sort(add.begin(), add.end(), less);
        const auto middle = v.size();
        v.insert(v.end(), add.begin(), add.end());
        std::inplace_merge(v.begin(), v.begin() + std::ptrdiff_t(middle), v.end(), less);
    }
    g.id_index_sizes = geometry_id_sizes(g);
    g.id_index_serial = g.vertex_serial;
}
// Point entities build_scene draws more for than their own prop instance or marker (overlay lines, lights, colour
// correction, the sky camera, zipline ropes and pairs, nav and AI graph links, audio emitters): the class tests of
// build_scene's document passes below. An edit of one of these cannot be spliced per object.
bool scene_overlay_entity(const Entity &e, const std::string &cls)
{
    return rb_is_world_class_s3(cls) || rb_class_is_s3("local_light", cls) || cls == "color_correction" ||
           entity_previews::light(cls) || entity_previews::wind(cls) || entity_previews::beam(cls) ||
           rb_class_is_s3("sky_camera", cls) || cls == "rb_nav_jump" || cls == "rb_nav_exclusion" ||
           cls == "rb_npc_area" ||
           rb_class_is_s3("node_link", cls) || ai_graph_point_profile(cls) || rb_class_is_s3("ai_marker", cls) ||
           find_audio_entity(cls) || zipline_pair_entity(e) || zipline_rope_entity(e);
}
// Relational overlay kinds (Geometry::relational).
enum : unsigned
{
    RelationalNodeLinks,
    RelationalAudio,
    RelationalRopes,
    RelationalPairs,
    RelationalKinds
};
std::string ascii_folded(std::string v)
{
    for (char &c : v)
        if (c >= 'A' && c <= 'Z')
            c = char(c + 32);
    return v;
}
// An entity key the native entity links read (link_guid, link_to_guid_*), in any case.
bool entity_link_key(std::string_view key)
{
    auto starts = [&](std::string_view prefix) {
        if (key.size() < prefix.size())
            return false;
        for (std::size_t i = 0; i < prefix.size(); ++i)
            if ((key[i] >= 'A' && key[i] <= 'Z' ? char(key[i] + 32) : key[i]) != prefix[i])
                return false;
        return true;
    };
    return (key.size() == 9 && starts("link_guid")) || starts("link_to_guid_");
}
// Per-object overlays (nav jump arcs and rims, nav exclusion boxes, cover hint arrows): one line object of the entity.
template <class S> void entity_overlay_lines(const S &s, Geometry &g, const Entity &e, const std::string &kind)
{
    const auto first = g.lines.size();
    if (kind == "rb_nav_jump")
    {
        NavTraversal jump;
        if (!read_nav_jump(e, jump))
            return;
        const auto delta = jump.end - jump.start;
        const float active = selected(s, e.id) ? 1.f : 0.f;
        const Vec3 tint{.96, .68, .23};
        auto arc = [&](double t) {
            return jump.start + delta * t + Vec3{0, 0, 4 * t * (1 - t) * (48 + std::abs(delta.z) * .5)};
        };
        for (int k = 0; k < 24; ++k)
            line(g, arc(k / 24.), arc((k + 1) / 24.), tint, active);
        for (int end = 0; end < 2; ++end)
        {
            auto p = end ? jump.end : jump.start;
            for (int k = 0; k < 24; ++k)
            {
                auto rim = [&](double a) {
                    return p + Vec3{std::cos(a), std::sin(a), 0} * jump.radius;
                };
                line(g, rim(k * .2617993878), rim((k + 1) * .2617993878), tint, active);
            }
            if (end || jump.bidirectional)
            {
                auto deltaBack = arc(end ? .94 : .06) - p;
                if (length(deltaBack) < 1e-6)
                    continue;
                auto back = normalized(deltaBack);
                auto side = normalized(cross(back, std::abs(back.z) > .98 ? Vec3{1, 0, 0} : Vec3{0, 0, 1}));
                for (int sign : {-1, 1})
                    line(g, p, p + back * 16 + side * (sign * 7), tint, active);
            }
        }
    }
    else if (kind == "rb_nav_exclusion" || kind == "rb_npc_area")
    {
        NavExclusion box;
        if (!read_nav_exclusion(e, box))
            return;
        auto lo = box.bounds.minimum, hi = box.bounds.maximum;
        auto corner = [&](int i) {
            return Vec3{i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z};
        };
        for (int i = 0; i < 8; i++)
            for (int bit : {1, 2, 4})
                if (!(i & bit))
                    line(g, corner(i), corner(i | bit), Vec3{1, .32, .18}, selected(s, e.id) ? 1.f : 0.f);
    }
    else if (rb_class_is_s3("ai_marker", kind))
    {
        // Native cover hints use yaw. Show direction without spawning NPC previews.
        Vec3 angles{};
        auto raw = e.property("angles");
        if (!raw.empty())
        {
            std::istringstream input(raw);
            input.imbue(std::locale::classic());
            if (!(input >> angles.x >> angles.y >> angles.z))
                return;
        }
        auto point_origin = e.origin();
        bool valid_origin = true;
        for (double v : {point_origin.x, point_origin.y, point_origin.z})
            valid_origin &= std::isfinite(v);
        if (!valid_origin || !std::isfinite(angles.y))
            return;
        double yaw = std::fmod(angles.y, 360.) * .017453292519943295;
        Vec3 direction{std::cos(yaw), std::sin(yaw), 0}, side{-direction.y, direction.x, 0};
        auto base = point_origin + Vec3{0, 0, 8}, end = base + direction * 48;
        Vec3 color = rb_class_is_s3("cover_stand", kind)    ? Vec3{.3, .9, .55}
                     : rb_class_is_s3("cover_crouch", kind) ? Vec3{1, .65, .25}
                                                            : Vec3{.3, .7, 1};
        float active = selected(s, e.id) ? 1.f : 0.f;
        line(g, base, end, color, active);
        line(g, end, end - direction * 10 + side * 5, color, active);
        line(g, end, end - direction * 10 - side * 5, color, active);
    }
    else if ((entity_previews::wind(kind) || entity_previews::beam(kind)) && !s.hidden_objects.contains(e.id))
        for (const auto &part : entity_previews::wind(kind) ? entity_previews::wind_arrows(e) : entity_previews::beam_guide(e))
            line(g, part.from, part.to, part.color, selected(s, e.id) ? 1.f : 0.f);
    if (g.lines.size() > first)
        g.line_objects.push_back({first, g.lines.size() - first, e.id});
}
// One relational overlay kind over the whole document `doc`: its lines appended to g.lines, and in r what it read
// (participants and resolved targets in ids, looked-up names in names; failed when the document is invalid for it).
template <class S>
void relational_overlay(const S &s, const Document &doc, Geometry &g, unsigned kind, Geometry::RelationalOverlay &r)
{
    r.ids.clear();
    r.names.clear();
    r.failed = r.failed_global = false;
    if (kind == RelationalNodeLinks)
    {
        // Authored links, independent of a loaded AIN.
        std::unordered_map<int, Vec3> nodes;
        std::vector<const Entity *> edges;
        auto node_id = [](const std::string &value) {
            int id = -1;
            auto end = value.data() + value.size();
            auto parsed = std::from_chars(value.data(), end, id);
            return parsed.ec == std::errc{} && parsed.ptr == end ? id : -1;
        };
        for (const auto &e : doc.entities)
        {
            const auto &cls = entity_value(e, "classname");
            if (rb_class_is_s3("node_link", cls))
            {
                edges.push_back(&e);
                r.ids.insert(e.id);
            }
            else if (auto profile = ai_graph_point_profile(cls); profile && profile->node)
            {
                r.ids.insert(e.id);
                int id = node_id(e.property("nodeid"));
                if (id >= 0)
                    nodes.emplace(id, e.origin());
            }
        }
        const auto *type = entity_previews::type_style_of("navigation");
        const Vec3 link_color = type ? type->color : Vec3{.25, .95, .85};
        for (const auto *edge : edges)
        {
            auto a = nodes.find(node_id(edge->property("startnode")));
            auto b = nodes.find(node_id(edge->property("endnode")));
            if (a != nodes.end() && b != nodes.end())
                line(g, a->second + Vec3{0, 0, 6}, b->second + Vec3{0, 0, 6}, link_color,
                     selected(s, edge->id) ? 1.f : 0.f);
        }
    }
    else if (kind == RelationalAudio)
    {
        // Audio radius guides of the selected emitters (editor-only; emitted entities retain native distances). They
        // keep the audio color while selected, so they are not taken for the selected volume or a trigger.
        const auto *type = entity_previews::type_style_of("audio");
        const Vec3 tint = type ? type->color : Vec3{.78, .61, 1};
        const auto guide = [&](Vec3 a, Vec3 b, float moves) {
            g.lines.push_back(vertex(a, tint, 1.f, {}, {1, 0}));
            g.lines.push_back(vertex(b, tint, moves, {}, {1, 0}));
        };
        for (const auto &e : doc.entities)
        {
            const auto *spec = find_audio_entity(entity_value(e, "classname"));
            if (!spec || !selected(s, e.id))
                continue;
            r.ids.insert(e.id);
            // Faces of the volume with their outward normals: what a distance is measured from.
            struct Side
            {
                std::vector<Vec3> corners;
                Vec3 out;
            };
            std::vector<std::vector<Side>> volumes;
            if (spec->volume)
            {
                for (const auto &brush : e.brushes)
                {
                    std::vector<FacePolygon> faces;
                    std::string error;
                    if (!polygons(brush, faces, error))
                        continue;
                    Vec3 middle{};
                    std::size_t corners = 0;
                    for (const auto &face : faces)
                        for (const auto &v : face.vertices)
                            middle = middle + v, ++corners;
                    if (!corners)
                        continue;
                    middle = middle * (1. / double(corners));
                    auto &sides = volumes.emplace_back();
                    for (auto &face : faces)
                    {
                        const auto &v = face.vertices;
                        Vec3 out{};
                        for (std::size_t j = 0; j < v.size(); ++j)
                        {
                            guide(v[j], v[(j + 1) % v.size()], 1.f);
                            out = out + cross(v[j], v[(j + 1) % v.size()]);
                        }
                        if (length(out) <= 0)
                            continue;
                        out = normalized(out);
                        if (dot(out, v.front() - middle) < 0)
                            out = out * -1;
                        sides.push_back({std::move(face.vertices), out});
                    }
                }
            }
            for (const auto &field : spec->fields)
            {
                bool guid = field.key == "link_to_guid_0";
                if (!guid && field.kind != AudioFieldKind::Target)
                    continue;
                const auto name = e.property(std::string(field.key));
                if (name.empty())
                    continue;
                r.names.insert(name);
                for (const auto &target : doc.entities)
                {
                    if (target.id == e.id || target.property(guid ? "link_guid" : "targetname") != name)
                        continue;
                    r.ids.insert(target.id);
                    guide(e.origin(), target.origin(), selected(s, target.id) ? 1.f : 0.f);
                    break;
                }
            }
            // Every distance key the audio profile gives these classes (audio-entities.json keys.distances).
            for (const auto key : audio_keys().distances)
            {
            const auto raw = e.property(std::string(key));
            double radius{};
            auto parsed = std::from_chars(raw.data(), raw.data() + raw.size(), radius);
            if (parsed.ec != std::errc{} || parsed.ptr != raw.data() + raw.size() || !std::isfinite(radius) ||
                radius <= 0)
                continue;
            // A volume is heard up to the distance from its faces, so its reach has the shape of the volume.
            if (!volumes.empty())
            {
                for (const auto &sides : volumes)
                    for (std::size_t i = 0; i < sides.size(); ++i)
                    {
                        const auto &v = sides[i].corners;
                        const Vec3 out = sides[i].out * radius;
                        for (std::size_t j = 0; j < v.size(); ++j)
                        {
                            guide(v[j] + out, v[(j + 1) % v.size()] + out, 1.f);
                            // Faces that meet in a corner are joined across the gap their offsets leave.
                            for (std::size_t k = i + 1; k < sides.size(); ++k)
                                for (const auto &other : sides[k].corners)
                                    if (length(other - v[j]) < .01)
                                        guide(v[j] + out, v[j] + sides[k].out * radius, 1.f);
                        }
                    }
                continue;
            }
            const auto sphere = [&](Vec3 center) {
                for (unsigned plane = 0; plane < 3; ++plane)
                    for (unsigned i = 0; i < 48; ++i)
                    {
                        const double a = 6.283185307179586 * double(i) / 48, b = 6.283185307179586 * double(i + 1) / 48;
                        auto p = [&](double angle) {
                            double x = std::cos(angle) * radius, y = std::sin(angle) * radius;
                            return center + (plane == 0 ? Vec3{x, y, 0} : plane == 1 ? Vec3{x, 0, y} : Vec3{0, x, y});
                        };
                        guide(p(a), p(b), 1.f);
                    }
            };
            // An emitter with a sound path is heard around the path, not around its origin.
            const auto path = spec->role == AudioRole::Emitter ? audio_path(e.properties) : std::vector<AudioSegment>{};
            if (path.empty())
                sphere(e.origin());
            for (const auto &segment : path)
            {
                const Vec3 from = e.origin() + segment.start, to = e.origin() + segment.end, along = to - from;
                sphere(from);
                if (&segment == &path.back())
                    sphere(to);
                if (length(along) <= 0)
                    continue;
                const Vec3 axis = normalized(along),
                           u = normalized(cross(axis, std::abs(axis.z) < .9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0})),
                           v = cross(axis, u);
                for (const Vec3 &side : {u, u * -1, v, v * -1})
                    guide(from + side * radius, to + side * radius, 1.f);
            }
            }
        }
    }
    else if (kind == RelationalRopes)
    {
        const auto ropes = zipline_rope_lines(doc);
        for (const auto &e : doc.entities)
            if (zipline_rope_entity(e))
            {
                r.ids.insert(e.id);
                if (auto next = ascii_folded(e.property("NextKey")); !next.empty())
                    r.names.insert(std::move(next));
            }
        // Every holder of a looked-up name (a duplicate one unresolves the target).
        if (!r.names.empty())
            for (const auto &e : doc.entities)
                if (const auto &name = entity_value(e, "targetname");
                    !name.empty() && r.names.contains(ascii_folded(name)))
                    r.ids.insert(e.id);
        for (const auto &rope : ropes)
        {
            // Drawn as it hangs. Like a zipline cable, the part between the ends moves when both are dragged.
            const Vec3 tint{.78, .65, .36};
            const bool a = selected(s, rope.start), b = selected(s, rope.end);
            const auto point = [&](std::size_t i) {
                const bool moves = i == 0 ? a : i + 1 == rope.path.size() ? b : a && b;
                return vertex(rope.path[i], tint, moves ? 1.f : 0.f);
            };
            for (std::size_t i = 0; i + 1 < rope.path.size(); ++i)
                g.lines.push_back(point(i)), g.lines.push_back(point(i + 1));
        }
    }
    else if (kind == RelationalPairs)
    {
        // Zipline endpoints remain individually selectable and draggable. The cable is drawn along the compiled rest
        // path. During a GPU move preview an endpoint vertex follows its own endpoint, and the cable between them moves
        // when both are dragged.
        r.link_guids.clear();
        r.link_definitions.clear();
        bool links_valid = true;
        for (const auto &e : doc.entities)
        {
            if (zipline_pair_entity(e))
                r.ids.insert(e.id);
            std::vector<std::uint64_t> defined;
            for (const auto &[key, value] : e.properties)
                if (entity_link_key(key))
                {
                    std::uint64_t n{};
                    if (!zipline_link_value(value, n))
                        links_valid = false;
                    else if (key.size() == 9)
                        defined.push_back(n);
                }
            for (const auto n : defined)
                links_valid = ++r.link_definitions[n] == 1 && links_valid;
            if (!defined.empty())
                r.link_guids.emplace(e.id, std::move(defined));
        }
        std::vector<ZiplinePair> pairs;
        std::string why;
        const auto *type = entity_previews::type_style_of("zipline");
        const Vec3 color = type ? type->color : Vec3{1, .92, .1};
        if (inspect_zipline_pairs(doc, pairs, why))
            for (const auto &pair : pairs)
            {
                bool a = selected(s, pair.start), b = selected(s, pair.end);
                const auto path = zipline_path(pair.draft);
                const auto point = [&](std::size_t i) {
                    const bool moves = i == 0 ? a : i + 1 == path.size() ? b : a && b;
                    return vertex(path[i], color, moves ? 1.f : 0.f);
                };
                for (std::size_t i = 0; i + 1 < path.size(); ++i)
                    g.lines.push_back(point(i)), g.lines.push_back(point(i + 1));
            }
        else
        {
            r.failed = true;
            std::string staging;
            r.failed_global = !links_valid || !bsp::validate_trigger_staging(doc, staging);
            if (g.asset_warnings.size() < 16)
                g.asset_warnings.push_back("Zipline: " + why);
        }
    }
}
// The previewed HDR color corrections of a document.
void collect_corrections(const Document &doc, Geometry &g)
{
    g.corrections = {};
    g.correction_ids.clear();
    for (const auto &e : doc.entities)
        if (entity_value(e, "classname") == "color_correction")
        {
            g.corrections.collect(e);
            g.correction_ids.insert(e.id);
        }
}
// Whether build_scene leaves an entity out (hidden object, hidden class prefix, hidden triggers) unless it or one of
// its brushes is selected. Shared by build_scene and the per-object splice.
template <class S>
bool entity_filtered(const S &s, const Entity &e, const std::string &cls, const std::vector<std::string> &prefixes)
{
    if (rb_is_world_class_s3(cls))
        return false;
    bool hide = s.hidden_objects.contains(e.id) || (s.hide_triggers && rb_class_is_s3("trigger_volume", cls));
    for (const auto &prefix : prefixes)
        if (!hide && cls.starts_with(prefix))
            hide = true;
    if (!hide || selected(s, e.id))
        return false;
    for (const auto &b : e.brushes)
        if (selected(s, b.id))
            return false;
    return true;
}
template <class S> void collect_effects(const S &s, Geometry &g)
{
    const auto prefixes = hidden_prefix_list(s.hidden_prefixes);
    g.placed_effects = collect_placed_effects(s.editor.document(), [&](const Entity &e) {
        return entity_filtered(s, e, entity_value(e, "classname"), prefixes);
    });
}
// Contiguous pick-triangle runs per object (Geometry::triangle_objects, id index kind IdTriangle).
void triangle_runs(Geometry &g)
{
    g.triangle_objects.clear();
    for (std::size_t i = 0, n = g.triangles.size(); i < n;)
    {
        const auto id = g.triangles[i].id;
        auto j = i + 1;
        while (j < n && g.triangles[j].id == id)
            ++j;
        if (id)
            g.triangle_objects.push_back({i, j - i, id});
        i = j;
    }
}
// Splice spare kept after a stream of `used` vertices: a fixed share of the stream, whole triangles and line pairs.
std::size_t splice_spare(std::size_t used, std::size_t needed = 0)
{
    return (std::max(needed, used / 32) + 5) / 6 * 6;
}
template <class S> void build_scene(S &s, Geometry &g, bool defer_models = false)
{
    const Geometry *splice = nullptr; // per-object splice build: only the objects of its document, no map-wide passes
    if constexpr (std::is_same_v<S, BuildJob>)
        splice = s.splice_base;
    if (s.editor.original_import() && !splice)
        g.portal_data = s.editor.document().portal_data;
    g.vertex_serial = ++build_vertex_serials;
    std::string error;
    std::vector<FacePolygon> faces;
    s.marker_eye = s.camera.eye;
    const auto hidden_prefixes = hidden_prefix_list(s.hidden_prefixes);
    auto filtered_out = [&](const Entity &e, const std::string &cls) -> bool {
        if (!entity_filtered(s, e, cls, hidden_prefixes))
            return false;
        g.filtered.insert(e.id);
        return true;
    };
    // Drawn brush faces whose corner normals are written once every brush of their entity is placed.
    struct ShadedFace
    {
        std::size_t outline, solid;
        Vec3 normal;
        std::optional<std::uint32_t> smoothing;
    };
    std::vector<ShadedFace> shaded;
    auto shade_brushes = [&] {
        std::vector<SmoothingFace> input;
        input.reserve(shaded.size());
        for (const auto &row : shaded)
            input.push_back({g.faces[row.outline].brush_id, g.faces[row.outline].points, row.normal, row.smoothing});
        const auto normals = smooth_corner_normals(input);
        for (std::size_t f = 0; f < shaded.size(); ++f)
            for (std::size_t k = 1; k + 1 < normals[f].size(); ++k)
                for (std::size_t j = 0; j < 3; ++j)
                {
                    const auto &n = normals[f][j ? k + j - 1 : 0];
                    auto &v = g.solid[shaded[f].solid + (k - 1) * 3 + j];
                    v.nx = float(n.x);
                    v.ny = float(n.y);
                    v.nz = float(n.z);
                }
        shaded.clear();
    };
    auto brush = [&](const Brush &b, ObjectId id, bool is_selected, bool point, Vec3 point_color) {
        const auto object_first = g.solid.size(), line_first = g.lines.size();
        if (!polygons(b, faces, error))
            return;
        if (!point)
            g.surface_ids.insert(id);
        for (const auto &face : faces)
        {
            if (!point)
                g.faces.push_back({id, face.face_index, face.vertices});
            auto normal = normalized(cross(face.vertices[1] - face.vertices[0], face.vertices[2] - face.vertices[0]));
            Vec3 color = point ? point_color : Vec3{.39, .49, .59};
            const auto &source_face = b.faces[face.face_index];
            auto dimensions = material_dimensions(source_face.material);
            if (!point)
                request_surface(g, source_face.material);
            auto solid_first = g.solid.size();
            if (!point && !s.wire)
                shaded.push_back({g.faces.size() - 1, solid_first, normal, source_face.smoothing});
            std::vector<Vec3> points = face.vertices;
            for (auto &p : points)
            {
                if (is_selected)
                {
                    if (!g.selected)
                    {
                        g.low = g.high = p;
                        g.selected = true;
                    }
                    else
                    {
                        g.low = {std::min(g.low.x, p.x), std::min(g.low.y, p.y), std::min(g.low.z, p.z)};
                        g.high = {std::max(g.high.x, p.x), std::max(g.high.y, p.y), std::max(g.high.z, p.z)};
                    }
                }
            }
            for (size_t i = 1; i + 1 < points.size(); ++i)
            {
                g.triangles.push_back({points[0], points[i], points[i + 1], id,
                                       point ? std::numeric_limits<std::size_t>::max() : face.face_index});
                if (!s.wire)
                {
                    g.solid.push_back(
                        vertex(points[0], color, is_selected ? 1.f : 0.f, normal,
                               point ? std::array<double, 2>{} : brush_uv(points[0], normal, source_face, dimensions)));
                    g.solid.push_back(
                        vertex(points[i], color, is_selected ? 1.f : 0.f, normal,
                               point ? std::array<double, 2>{} : brush_uv(points[i], normal, source_face, dimensions)));
                    g.solid.push_back(vertex(points[i + 1], color, is_selected ? 1.f : 0.f, normal,
                                             point ? std::array<double, 2>{}
                                                   : brush_uv(points[i + 1], normal, source_face, dimensions)));
                }
            }
            material_range(g, solid_first, {point ? std::string{} : source_face.material, 0});
            for (size_t i = 0; i < points.size(); ++i)
                line(g, points[i], points[(i + 1) % points.size()],
                     is_selected ? Vec3{1, .72, .3}
                     : point     ? color * marker_outline_shade
                                 : Vec3{.16, .22, .28},
                     is_selected
                         ? 1.f
                         : 0.f); /* point-entity markers: outline in a shade of the marker colour; the slate brush
                                    outline covered distant 16-unit markers entirely and read as black specks */
        }
        if (g.solid.size() > object_first)
            g.solid_objects.push_back({object_first, g.solid.size() - object_first, id});
        if (g.lines.size() > line_first)
            g.line_objects.push_back({line_first, g.lines.size() - line_first, id});
    };
    auto fluid = [&](const Entity &entity) {
        bool active = selected(s, entity.id);
        CompileBounds bounds{{INFINITY, INFINITY, INFINITY}, {-INFINITY, -INFINITY, -INFINITY}};
        bool valid = false;
        for (const auto &box : entity.brushes)
        {
            active |= selected(s, box.id);
            if (!polygons(box, faces, error))
                continue;
            for (const auto &face : faces)
                for (auto p : face.vertices)
                {
                    valid = true;
                    bounds.minimum = {std::min(bounds.minimum.x, p.x), std::min(bounds.minimum.y, p.y),
                                      std::min(bounds.minimum.z, p.z)};
                    bounds.maximum = {std::max(bounds.maximum.x, p.x), std::max(bounds.maximum.y, p.y),
                                      std::max(bounds.maximum.z, p.z)};
                }
        }
        if (!valid)
            return;
        const auto &a = bounds.minimum;
        const auto &b = bounds.maximum;
        Vec3 corners[8] = {{a.x, a.y, a.z}, {b.x, a.y, a.z}, {b.x, b.y, a.z}, {a.x, b.y, a.z},
                           {a.x, a.y, b.z}, {b.x, a.y, b.z}, {b.x, b.y, b.z}, {a.x, b.y, b.z}};
        if (active)
            for (auto p : corners)
            {
                if (!g.selected)
                {
                    g.low = g.high = p;
                    g.selected = true;
                }
                else
                {
                    g.low = {std::min(g.low.x, p.x), std::min(g.low.y, p.y), std::min(g.low.z, p.z)};
                    g.high = {std::max(g.high.x, p.x), std::max(g.high.y, p.y), std::max(g.high.z, p.z)};
                }
            }
        // This is an authoring surface and wire volume, never solid-brush geometry.
        // Entity IDs keep picking, inspector edits and whole-volume movement aligned.
        auto fluid_first = g.solid.size();
        auto fluid_material = entity.property("water_material");
        request_surface(g, fluid_material);
        auto dimensions = material_dimensions(fluid_material);
        for (auto indices : std::array<std::array<unsigned, 3>, 2>{{{4, 5, 6}, {4, 6, 7}}})
        {
            g.triangles.push_back({corners[indices[0]], corners[indices[1]], corners[indices[2]], entity.id});
            if (!s.wire)
                for (auto index : indices)
                    g.solid.push_back(vertex(corners[index], {.12, .42, .67}, active ? 1.f : 0.f, {0, 0, 1},
                                             {corners[index].x / dimensions[0], -corners[index].y / dimensions[1]}));
        }
        material_range(g, fluid_first, {fluid_material, 0});
        for (unsigned i = 0; i < 4; ++i)
        {
            auto color = active ? Vec3{1, .72, .3} : Vec3{.19, .67, .91};
            line(g, corners[i], corners[(i + 1) % 4], color, active ? 1.f : 0.f);
            line(g, corners[i + 4], corners[(i + 1) % 4 + 4], color, active ? 1.f : 0.f);
            line(g, corners[i], corners[i + 4], color, active ? 1.f : 0.f);
        }
    };
    std::size_t model_triangles = 0;
    struct PointPreview
    {
        const Entity *entity;
        double distance;
        bool selected, front;
    };
    std::vector<PointPreview> point_previews;
    const auto priority_forward = s.camera.forward();
    // Per-entity classname lookups and point-entity origins are computed in parallel; filtering/selection stay serial.
    const auto &build_entities = s.editor.document().entities;
    std::vector<const std::string *> entity_classes(build_entities.size());
    std::vector<PointPreview> point_candidates(build_entities.size());
    std::vector<unsigned char> point_kind(build_entities.size());
    parallel_ranges(build_entities.size(), 8192, [&](std::size_t begin, std::size_t end) {
        build_checkpoint();
        for (std::size_t i = begin; i < end; ++i)
        {
            if (!(i & 4095))
                build_checkpoint();
            const auto &entity = build_entities[i];
            const auto &cls = entity_value(entity, "classname");
            entity_classes[i] = &cls;
            if (!entity.brushes.empty() || rb_is_world_class_s3(cls))
                continue;
            point_kind[i] = entity_value(entity, "model").empty() ? 2 : 1;
            const auto relative = entity.origin() - s.camera.eye;
            point_candidates[i] = {&entity, dot(relative, relative), false, dot(relative, priority_forward) >= 0};
        }
    });
    auto class_of = [&](const Entity &e) -> const std::string & {
        return *entity_classes[std::size_t(&e - build_entities.data())];
    };
    MarkerDefaultsCache marker_defaults;
    build_checkpoint();
    point_previews.reserve(build_entities.size());
    for (std::size_t i = 0; i < build_entities.size(); ++i)
        if (point_kind[i] && !filtered_out(build_entities[i], *entity_classes[i]))
        {
            auto &candidate = point_candidates[i];
            candidate.selected = selected(s, build_entities[i].id);
            point_previews.push_back(candidate);
        }
    if (s.effects.model_triangle_budget)
        std::sort(std::execution::par, point_previews.begin(), point_previews.end(), [](const auto &a, const auto &b) {
            if (a.selected != b.selected)
                return a.selected;
            if (a.front != b.front)
                return a.front;
            if (a.distance != b.distance)
                return a.distance < b.distance;
            return a.entity < b.entity;
        });
    std::unordered_map<std::string, ModelLookup> model_lookups;
    g.catalog_revision = map_assets_catalog_revision();
    g.prop_serial = next_prop_serial();
    g.probes =
        splice                                ? splice->probes
        : s.editor.document().entities.empty() ? nullptr
                                               : map::load_apex_lightprobes(s.editor.document().entities.front().property("_resource_import_lightprobes"));
    g.prop_lighting.assign(g.probes ? 1 : 0, map::ModelInstanceGpu{});
    g.prop_lighting_group.assign(g.prop_lighting.size(), 0);
    g.prop_lighting_group_index.clear();
    g.prop_lighting_rep = {0};
    g.prop_lighting_rep_order = {UINT32_MAX};
    // Instanced props are collected in build order, computed in parallel (transform, bounds, probe record) and
    // committed serially.
    struct DeferredProp
    {
        const Entity *entity;
        const std::string *name;
        const std::shared_ptr<const ModelPreview> *model;
        PropTransform transform;
        unsigned lod;
        bool selected;
    };
    std::vector<DeferredProp> deferred_props;
    std::vector<const std::string *> point_model_names;
    // Game-data model of entities without a model key (an NPC's AI settings), the same rule as the placement
    // hologram (placement::class_model); filled serially because the class_model cache is not thread-safe.
    std::vector<std::string> class_models;
    std::vector<const ModelLookup *> point_lookups;
    std::vector<PropTransform> point_transforms;
    std::vector<const char *> point_transform_errors;
    std::size_t current_point = 0;
    std::unordered_map<const ModelPreview *, unsigned> preview_lods;
    auto model_lookup = [&](const std::string &name, bool sky) -> const ModelLookup & {
        auto [it, added] = model_lookups.try_emplace(name);
        if (added)
        {
            // A previous map's catalog can still be active while ReSearch opens this one.
            if (defer_models && !name.starts_with('*'))
                it->second.pending = true;
            else
                it->second = lookup_model(name, sky);
            if (it->second.pending && !s.wire)
                g.pending_order.push_back({name, sky});
        }
        return it->second;
    };
    auto model_entity = [&](const Entity &entity, bool &skip_marker) -> bool {
        const auto object_first = g.solid.size();
        const auto &name = *point_model_names[current_point];
        if (name.empty())
            return false;
        const auto &info = prop_body_lookup(entity, name, *point_lookups[current_point], model_lookups, g);
        const auto &model = info.model;
        auto warn = [&](std::string why) {
            asset_warn(g, name, std::move(why));
        };
        if (!model)
        {
            ++g.model_pending;
            warn(info.pending           ? "loading the model"
                 : info.blocker.empty() ? "no loaded package has this model"
                                        : info.blocker);
            g.models_unavailable |= !info.pending;
            // Still loading: no marker; append_arrived_props adds the instance when the model arrives.
            if (info.pending && !s.wire)
            {
                auto &queue = g.pending_props[name];
                // Only the motion of a model that is here already is still being prepared.
                if (queue.empty() && !point_lookups[current_point]->pending)
                    g.pending_order.push_back({name, false});
                queue.push_back(std::uint32_t(&entity - s.editor.document().entities.data()));
                skip_marker = !selected(s, entity.id);
            }
            return false;
        }
        if (!info.valid)
        {
            warn("the model file is damaged, so only a marker is shown");
            return false;
        }
        if (!info.blocker.empty())
            warn("shown without its animation: " + info.blocker);
        PropTransform transform = point_transforms[current_point];
        if (const char *why = point_transform_errors[current_point])
        {
            warn(why);
            return false;
        }
        // Instanced path: the model is uploaded once per distinct model by the canvas; each entity only contributes a
        // transform and bounds.
        if (!s.wire)
        {
            auto [lod_entry, lod_added] = preview_lods.try_emplace(model.get(), 0u);
            if (lod_added)
                lod_entry->second = prop_preview_lod(*model);
            if (lod_entry->second == UINT_MAX)
            {
                warn("the model has no shape to draw, so only a marker is shown");
                return false;
            }
            deferred_props.push_back({&entity, &name, &model, transform, lod_entry->second, selected(s, entity.id)});
            return true;
        }
        const Vec3 origin = transform.origin, angles = transform.angles;
        const double scale = transform.scale;
        double pitch = angles.x * .017453292519943295, yaw = angles.y * .017453292519943295,
               roll = angles.z * .017453292519943295, cp = cos(pitch), sp = sin(pitch), cy = cos(yaw), sy = sin(yaw),
               cr = cos(roll), sr = sin(roll);
        auto rotate = [&](Vec3 p) {
            double y = cr * p.y - sr * p.z, z = sr * p.y + cr * p.z, x = cp * p.x + sp * z;
            z = -sp * p.x + cp * z;
            return Vec3{cy * x - sy * y, sy * x + cy * y, z};
        };
        bool active = selected(s, entity.id);
        bool emitted = false;
        unsigned maximum_lod = 0;
        std::size_t wanted_triangles = 0;
        for (const auto &mesh : model->submeshes)
            if (mesh.bodymodel == 0)
            {
                maximum_lod = std::max(maximum_lod, mesh.lod);
                if ((s.wire && mesh.lod) || mesh.lod > 7)
                    continue;
                wanted_triangles += mesh.index_count / 3;
            }
        Vec3 local_center{(model->bounds_min[0] + model->bounds_max[0]) * .5,
                          (model->bounds_min[1] + model->bounds_max[1]) * .5,
                          (model->bounds_min[2] + model->bounds_max[2]) * .5};
        Vec3 local_extent{(model->bounds_max[0] - model->bounds_min[0]) * .5,
                          (model->bounds_max[1] - model->bounds_min[1]) * .5,
                          (model->bounds_max[2] - model->bounds_min[2]) * .5};
        const bool limited =
            !active && s.effects.model_triangle_budget &&
            wanted_triangles > std::size_t(s.effects.model_triangle_budget) -
                                   std::min(model_triangles, std::size_t(s.effects.model_triangle_budget));
        if (limited)
        {
            ++g.model_budget_deferred;
            g.deferred_models.insert(entity.id);
            warn("too many triangles to draw at once, so its bounds are shown. Select it to draw it first");
            std::array<Vec3, 8> corners;
            for (unsigned i = 0; i < 8; ++i)
            {
                auto local = Vec3{i & 1 ? model->bounds_max[0] : model->bounds_min[0],
                                  i & 2 ? model->bounds_max[1] : model->bounds_min[1],
                                  i & 4 ? model->bounds_max[2] : model->bounds_min[2]};
                corners[i] = origin + rotate(local) * scale;
                if (active)
                {
                    if (!g.selected)
                    {
                        g.low = g.high = corners[i];
                        g.selected = true;
                    }
                    else
                    {
                        g.low = {std::min(g.low.x, corners[i].x), std::min(g.low.y, corners[i].y),
                                 std::min(g.low.z, corners[i].z)};
                        g.high = {std::max(g.high.x, corners[i].x), std::max(g.high.y, corners[i].y),
                                  std::max(g.high.z, corners[i].z)};
                    }
                }
            }
            for (unsigned i = 0; i < 8; ++i)
                for (unsigned bit : {1u, 2u, 4u})
                    if (!(i & bit))
                        line(g, corners[i], corners[i | bit], active ? Vec3{1, .72, .3} : Vec3{.95, .57, .23},
                             active ? 1.f : 0.f);
            constexpr unsigned faces[12][3] = {{0, 2, 1}, {1, 2, 3}, {4, 5, 6}, {5, 7, 6}, {0, 1, 4}, {1, 5, 4},
                                               {2, 6, 3}, {3, 6, 7}, {0, 4, 2}, {2, 4, 6}, {1, 3, 5}, {3, 7, 5}};
            for (const auto &face : faces)
                g.triangles.push_back({corners[face[0]], corners[face[1]], corners[face[2]], entity.id});
            return true;
        }
        const auto lod_group = std::uint32_t(g.model_lods.size());
        g.model_lods.push_back({origin + rotate(local_center) * scale,
                                float(std::max(.01, length(local_extent) * scale)), std::min(maximum_lod, 7u)});
        for (const auto &mesh : model->submeshes)
        {
            if ((s.wire && mesh.lod) || mesh.lod > 7 || mesh.bodymodel)
                continue;
            std::uint32_t slot = mesh.material_slot;
            if (!model->skin_families.empty() && slot < model->skin_families[0].size())
                slot = model->skin_families[0][slot];
            MaterialKey key;
            if (slot < model->materials.size())
            {
                key.guid = model->materials[slot].guid;
                key.name = model->materials[slot].name;
                if (key.guid)
                {
                    map_assets_request_material_guid(key.guid);
                    if (!map_assets_get_material_guid(key.guid) && g.asset_warnings.size() < 16)
                        g.asset_warnings.push_back(key.name + ": a material of this model is still loading or in no loaded package");
                }
                else
                    request_surface(g, key.name);
            }
            auto first = g.solid.size();
            for (std::size_t i = 0; i < mesh.index_count; i += 3)
            {
                std::array<Vertex, 3> verts;
                std::array<Vec3, 3> positions;
                bool valid = true;
                for (unsigned j = 0; j < 3; ++j)
                {
                    auto index = model->indices[mesh.first_index + i + j];
                    if (index >= model->vertices.size())
                    {
                        valid = false;
                        break;
                    }
                    const auto &v = model->vertices[index];
                    auto p = origin + rotate({v.position[0], v.position[1], v.position[2]}) * scale;
                    auto n = normalized(rotate({v.normal[0], v.normal[1], v.normal[2]}));
                    for (double value : {p.x, p.y, p.z, n.x, n.y, n.z, double(v.uv[0]), double(v.uv[1])})
                        valid &= std::isfinite(value);
                    positions[j] = p;
                    verts[j] = vertex(p,
                                      {double(v.color & 255) / 255., double((v.color >> 8) & 255) / 255.,
                                       double((v.color >> 16) & 255) / 255.},
                                      active ? 1.f : 0.f, n, {v.uv[0], v.uv[1]});
                    verts[j].weights[0] = float((v.color >> 24) & 255) / 255.f;
                }
                if (!valid)
                {
                    warn("parts of the model with broken positions are left out");
                    continue;
                }
                ++model_triangles;
                emitted = true;
                if (mesh.lod == 0)
                    g.triangles.push_back({positions[0], positions[1], positions[2], entity.id});
                if (!s.wire)
                { /* model indices run clockwise; document winding is counterclockwise unless the scale mirrors */
                    if (scale > 0)
                        std::swap(verts[1], verts[2]);
                    g.solid.insert(g.solid.end(), verts.begin(), verts.end());
                }
                else
                    for (unsigned j = 0; j < 3; ++j)
                        line(g, positions[j], positions[(j + 1) % 3], {.4, .5, .6}, active ? 1.f : 0.f);
                if (active)
                    for (auto p : positions)
                    {
                        if (!g.selected)
                        {
                            g.low = g.high = p;
                            g.selected = true;
                        }
                        else
                        {
                            g.low = {std::min(g.low.x, p.x), std::min(g.low.y, p.y), std::min(g.low.z, p.z)};
                            g.high = {std::max(g.high.x, p.x), std::max(g.high.y, p.y), std::max(g.high.z, p.z)};
                        }
                    }
            }
            material_range(g, first, std::move(key), lod_group * 8 + mesh.lod);
        }
        if (g.solid.size() > object_first)
            g.solid_objects.push_back({object_first, g.solid.size() - object_first, entity.id});
        if (!emitted)
            warn("the model has no shape to draw, so only a marker is shown");
        else
            ++g.model_instances;
        g.model_triangles = model_triangles;
        return emitted;
    };
    MarkerDefaultsCache trigger_defaults;
    auto trigger_entity = [&](const Entity &entity) {
        const auto &defaults = class_marker_defaults(trigger_defaults, class_of(entity));
        const Vec3 color = defaults.type_color.value_or(defaults.derived_color);
        Geometry::VolumeFill fill{entity.id, color, float(defaults.fill), {}, false};
        std::optional<Vec3> low, high;
        for (const auto &box : entity.brushes)
        {
            if (!polygons(box, faces, error))
                continue;
            bool active = selected(s, entity.id) || selected(s, box.id);
            fill.selected = fill.selected || active;
            for (const auto &face : faces)
            {
                for (auto p : face.vertices)
                {
                    low = low ? Vec3{std::min(low->x, p.x), std::min(low->y, p.y), std::min(low->z, p.z)} : p;
                    high = high ? Vec3{std::max(high->x, p.x), std::max(high->y, p.y), std::max(high->z, p.z)} : p;
                    if (active)
                    {
                        if (!g.selected)
                        {
                            g.low = g.high = p;
                            g.selected = true;
                        }
                        else
                        {
                            g.low = {std::min(g.low.x, p.x), std::min(g.low.y, p.y), std::min(g.low.z, p.z)};
                            g.high = {std::max(g.high.x, p.x), std::max(g.high.y, p.y), std::max(g.high.z, p.z)};
                        }
                    }
                }
                for (std::size_t j = 1; j + 1 < face.vertices.size(); ++j)
                {
                    g.triangles.push_back({face.vertices[0], face.vertices[j], face.vertices[j + 1], entity.id,
                                           std::numeric_limits<std::size_t>::max(), true});
                    if (fill.opacity > 0)
                        fill.corners.insert(fill.corners.end(),
                                            {face.vertices[0], face.vertices[j], face.vertices[j + 1]});
                }
                for (std::size_t j = 0; j < face.vertices.size(); ++j)
                    line(g, face.vertices[j], face.vertices[(j + 1) % face.vertices.size()],
                         color, active ? 1.f : 0.f);
            }
        }
        if (low)
        {
            const auto *type = entity_previews::type_style(class_of(entity));
            g.marker_labels.push_back({{(low->x + high->x) / 2, (low->y + high->y) / 2, high->z},
                                       (type ? type->label + "  " : std::string()) +
                                           marker_label_text(entity, class_of(entity)),
                                       entity.id, defaults.type_color});
        }
        if (!fill.corners.empty())
        {
            g.volume_fills.push_back(std::move(fill));
            g.volume_fills_changed();
        }
    };
    for (const auto &e : s.editor.document().entities)
    {
        if (e.brushes.empty() && !rb_is_world_class_s3(class_of(e)))
            continue;
        build_checkpoint();
        if (!e.brushes.empty() && filtered_out(e, class_of(e)))
            continue;
        const auto line_first = g.lines.size();
        if (rb_class_is_s3("trigger_volume", class_of(e)) && !e.brushes.empty())
        {
            trigger_entity(e);
            g.line_objects.push_back({line_first, g.lines.size() - line_first, e.id});
            continue;
        }
        if (rb_class_is_s3("fluid_volume", class_of(e)))
        {
            const auto first = g.solid.size();
            fluid(e);
            g.line_objects.push_back({line_first, g.lines.size() - line_first, e.id});
            if (g.solid.size() > first)
                g.solid_objects.push_back({first, g.solid.size() - first, e.id});
            continue;
        }
        if (e.brushes.empty() && !rb_is_world_class_s3(entity_value(e, "classname")))
            continue;
        for (const auto &b : e.brushes)
            if (!s.hidden_objects.contains(b.id))
                brush(b, b.id, selected(s, b.id) || selected(s, e.id), false, Vec3{});
        shade_brushes();
    }
    // Model names, lookups (one asset-service query per distinct name) and transforms are resolved in parallel up
    // front.
    point_model_names.resize(point_previews.size());
    class_models.assign(point_previews.size(), {});
    for (std::size_t i = 0; i < point_previews.size(); ++i)
        if (const auto &e = *point_previews[i].entity; entity_value(e, "model").empty())
            class_models[i] = placement::class_model(entity_value(e, "classname"), entity_value(e, "aisettings"));
    point_lookups.resize(point_previews.size());
    point_transforms.resize(point_previews.size());
    point_transform_errors.resize(point_previews.size());
    {
        // A sky vista is distant from the player but close to the sky camera.
        // This is a queue hint only. Decoded bounds still decide membership.
        std::optional<Vec3> sky_origin;
        if (s.effects.projected_sky && !s.wire)
            for (const auto &point : point_previews)
            {
                if (!rb_class_is_s3("sky_camera", class_of(*point.entity)))
                    continue;
                if (sky_origin)
                {
                    sky_origin.reset();
                    break;
                }
                sky_origin = point.entity->origin();
            }
        const auto parts =
            std::clamp<std::size_t>(point_previews.size() / 8192, 1, std::max(1u, std::thread::hardware_concurrency()));
        struct NameRank
        {
            bool sky, unselected, back;
            double distance;
            bool operator<(const NameRank &other) const
            {
                if (sky != other.sky)
                    return sky;
                if (unselected != other.unselected)
                    return other.unselected;
                if (back != other.back)
                    return other.back;
                return distance < other.distance;
            }
        };
        std::vector<std::unordered_map<std::string_view, NameRank>> part_names(parts);
        parallel_ranges(parts, 1, [&](std::size_t pb, std::size_t pe) {
            for (auto part = pb; part < pe; ++part)
                for (auto i = point_previews.size() * part / parts; i < point_previews.size() * (part + 1) / parts; ++i)
                {
                    if (!(i & 4095))
                        build_checkpoint();
                    const auto &point = point_previews[i];
                    const auto &own = entity_value(*point.entity, "model");
                    const auto &name = own.empty() ? class_models[i] : own;
                    point_model_names[i] = &name;
                    if (name.empty())
                        continue;
                    point_transform_errors[i] = parse_prop_transform(*point.entity, point_transforms[i]);
                    bool sky = false;
                    if (sky_origin && !point_transform_errors[i])
                    {
                        const auto delta = point_transforms[i].origin - *sky_origin;
                        sky = dot(delta, delta) <= 64. * 64.;
                    }
                    const NameRank rank{sky, !point.selected, !point.front, point.distance};
                    auto [at, fresh] = part_names[part].try_emplace(name, rank);
                    if (!fresh && rank < at->second)
                        at->second = rank;
                }
        });
        // Decode requests go out nearest-first (selected, then in front of the camera, then by distance): the FIFO
        // decode queue then finishes visible props first.
        std::unordered_map<std::string_view, NameRank> ranked;
        for (const auto &names : part_names)
            for (const auto &[name, rank] : names)
            {
                auto [at, fresh] = ranked.try_emplace(name, rank);
                if (!fresh && rank < at->second)
                    at->second = rank;
            }
        std::vector<std::pair<NameRank, std::string_view>> order;
        order.reserve(ranked.size());
        for (const auto &[name, rank] : ranked)
            order.emplace_back(rank, name);
        std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) {
            return a.first < b.first || (!(b.first < a.first) && a.second < b.second);
        });
        std::unordered_map<std::string_view, const ModelLookup *> resolved;
        resolved.reserve(order.size());
        build_checkpoint();
        for (const auto &[rank, name] : order)
        {
            if (!(resolved.size() & 255))
                build_checkpoint();
            resolved.emplace(name, &model_lookup(std::string(name), rank.sky));
        }
        build_checkpoint();
        parallel_ranges(point_previews.size(), 8192, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i)
                if (!point_model_names[i]->empty())
                    point_lookups[i] = resolved.at(*point_model_names[i]);
        });
    }
    build_checkpoint();
    // Markers are built for every point entity whatever the camera (marker_distance is a per-frame draw filter, see
    // Geometry::marker_solid), then emitted in Morton order of their origins so each render chunk is spatially compact
    // and the per-frame frustum/distance chunk cull can reject them.
    std::vector<const PointPreview *> marker_points;
    for (const auto &point : point_previews)
    {
        if (!((&point - point_previews.data()) & 1023))
            build_checkpoint();
        current_point = std::size_t(&point - point_previews.data());
        const auto &e = *point.entity;
        const auto line_first = g.lines.size();
        bool skip_marker = false;
        if (model_entity(e, skip_marker))
            g.line_objects.push_back({line_first, g.lines.size() - line_first, e.id});
        else if (skip_marker)
            g.filtered.insert(e.id);
        else if (!point.selected && s.hide_point_markers)
            g.filtered.insert(e.id);
        else
            marker_points.push_back(&point);
    }
    if (marker_points.size() > 1)
    {
        Vec3 lo = marker_points.front()->entity->origin(), hi = lo;
        for (const auto *m : marker_points)
        {
            const auto o = m->entity->origin();
            lo = {std::min(lo.x, o.x), std::min(lo.y, o.y), std::min(lo.z, o.z)};
            hi = {std::max(hi.x, o.x), std::max(hi.y, o.y), std::max(hi.z, o.z)};
        }
        const auto spread = [](std::uint64_t v) {
            v &= 0x1fffff;
            v = (v | v << 32) & 0x1f00000000ffffull;
            v = (v | v << 16) & 0x1f0000ff0000ffull;
            v = (v | v << 8) & 0x100f00f00f00f00full;
            v = (v | v << 4) & 0x10c30c30c30c30c3ull;
            v = (v | v << 2) & 0x1249249249249249ull;
            return v;
        };
        const auto axis = [](double v, double low, double high) {
            return std::uint64_t(high > low ? std::clamp((v - low) / (high - low), 0., 1.) * 0x1fffff : 0.);
        };
        std::vector<std::pair<std::uint64_t, const PointPreview *>> keyed(marker_points.size());
        parallel_ranges(marker_points.size(), 8192, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i)
            {
                const auto o = marker_points[i]->entity->origin();
                keyed[i] = {spread(axis(o.x, lo.x, hi.x)) | spread(axis(o.y, lo.y, hi.y)) << 1 |
                                spread(axis(o.z, lo.z, hi.z)) << 2,
                            marker_points[i]};
            }
        });
        std::sort(std::execution::par, keyed.begin(), keyed.end(), [](const auto &a, const auto &b) {
            return a.first != b.first ? a.first < b.first : a.second < b.second;
        });
        for (std::size_t i = 0; i < keyed.size(); ++i)
            marker_points[i] = keyed[i].second;
    }
    build_checkpoint();
    g.marker_solid = {g.solid.size(), 0};
    g.marker_lines = {g.lines.size(), 0};
    for (std::size_t marker_index = 0; marker_index < marker_points.size(); ++marker_index)
    {
        const auto &point = *marker_points[marker_index];
        if (!(marker_index & 1023))
            build_checkpoint();
        current_point = std::size_t(&point - point_previews.data());
        const auto &e = *point.entity;
        {
            const auto p = e.origin();
            const bool active = selected(s, e.id);
            const auto style = marker_style(marker_defaults, e, class_of(e), s.effects.marker_size);
            // Volumes (entity-authored mins/maxs) are regions the game never draws: outline only, so a map-sized volume
            // cannot hide the map.
            if (style.region)
            {
                const auto box_first = g.lines.size();
                const Vec3 lo = p + style.mins, hi = p + style.maxs;
                const auto corner = [&](int i) {
                    return Vec3{i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z};
                };
                for (int i = 0; i < 8; ++i)
                    for (int bit = 1; bit < 8; bit <<= 1)
                        if (!(i & bit))
                            line(g, corner(i), corner(i | bit), style.color, active ? 1.f : 0.f);
                g.line_objects.push_back({box_first, g.lines.size() - box_first, e.id});
                Geometry::VolumeFill fill{e.id, style.color, float(style.fill), {}, active};
                // Same box as the outline, as volume pick triangles (like trigger brushes): viewport selection hits it,
                // surface tools (placement, paint) ignore it.
                for (int axis = 0; axis < 3; ++axis)
                    for (int side = 0; side < 2; ++side)
                    {
                        const int u = 1 << ((axis + 1) % 3), v = 1 << ((axis + 2) % 3), base = side ? 1 << axis : 0;
                        const Vec3 q0 = corner(base), q1 = corner(base | u), q2 = corner(base | u | v),
                                   q3 = corner(base | v);
                        g.triangles.push_back({q0, q1, q2, e.id, std::numeric_limits<std::size_t>::max(), true});
                        g.triangles.push_back({q0, q2, q3, e.id, std::numeric_limits<std::size_t>::max(), true});
                        if (fill.opacity > 0)
                            fill.corners.insert(fill.corners.end(), {q0, q1, q2, q0, q2, q3});
                    }
                if (!fill.corners.empty())
                {
                    g.volume_fills.push_back(std::move(fill));
                    g.volume_fills_changed();
                }
                if (active)
                    for (const Vec3 q : {lo, hi})
                    {
                        if (!g.selected)
                        {
                            g.low = g.high = q;
                            g.selected = true;
                        }
                        else
                        {
                            g.low = {std::min(g.low.x, q.x), std::min(g.low.y, q.y), std::min(g.low.z, q.z)};
                            g.high = {std::max(g.high.x, q.x), std::max(g.high.y, q.y), std::max(g.high.z, q.z)};
                        }
                    }
            }
            else
                brush(make_box(e.id, p + style.mins, p + style.maxs), e.id, active, true, style.color);
            if (style.oriented)
            {
                const auto arrow_first = g.lines.size();
                marker_arrow(g, p + (style.mins + style.maxs) * .5, style, style.color, active ? 1.f : 0.f);
                g.line_objects.push_back({arrow_first, g.lines.size() - arrow_first, e.id});
            }
            g.marker_labels.push_back({p + Vec3{0, 0, style.maxs.z}, marker_label_text(e, class_of(e)), e.id,
                                       style.typed ? std::optional(style.color) : std::nullopt});
        }
    }
    g.marker_solid.second = g.solid.size() - g.marker_solid.first;
    g.marker_lines.second = g.lines.size() - g.marker_lines.first;
    rsr::load_trace("editor: markers " + std::to_string(marker_points.size()) + " (solid " +
                    std::to_string(g.marker_solid.second) + ", line " + std::to_string(g.marker_lines.second) +
                    " vertices, labels " + std::to_string(g.marker_labels.size()) + ")");
    if (!deferred_props.empty())
    {
        struct BuiltProp
        {
            PropInstance prop;
            map::ModelInstanceGpu record;
            std::uint64_t key{};
            bool lit{};
        };
        std::vector<BuiltProp> built(deferred_props.size());
        parallel_ranges(built.size(), 4096, [&](std::size_t begin, std::size_t end) {
            build_checkpoint();
            for (std::size_t i = begin; i < end; ++i)
            {
                if (!(i & 1023))
                    build_checkpoint();
                const auto &d = deferred_props[i];
                auto &out = built[i];
                prop_instance_geometry(**d.model, d.transform, out.prop);
                out.prop.id = d.entity->id;
                out.prop.selected = d.selected;
                out.lit = prop_probe_compute(g, *d.entity, d.transform.origin, out.prop, out.record, out.key);
                map_portal_prop(g, out.prop);
            }
        });
        const auto *entity_base = s.editor.document().entities.data();
        g.props.reserve(g.props.size() + built.size());
        std::unordered_map<const ModelPreview *, std::uint32_t> slots;
        for (std::size_t i = 0; i < built.size(); ++i)
        {
            if (!(i & 4095))
                build_checkpoint();
            const auto &d = deferred_props[i];
            auto &prop = built[i].prop;
            auto [slot, fresh] = slots.try_emplace(d.model->get(), 0u);
            if (fresh)
                slot->second = prop_model_slot(g, *d.entity, *d.name, *d.model);
            prop.model = slot->second;
            prop.lighting = built[i].lit ? prop_probe_register(g, built[i].record, built[i].key,
                                                               std::uint32_t(d.entity - entity_base))
                                         : 0;
            commit_prop(g, prop, **d.model, d.lod, model_triangles);
        }
    }
    // Emit terrain meshes grouped by primary material, then by coarse spatial
    // cell, so adjacent material ranges merge into fewer GPU chunks/binds while
    // chunks stay spatially compact for culling. Ranges record their own offsets.
    build_checkpoint();
    std::vector<const TerrainMesh *> terrain_order;
    terrain_order.reserve(s.editor.document().terrains.size());
    for (const auto &terrain : s.editor.document().terrains)
        terrain_order.push_back(&terrain);
    {
        auto primary = [](const TerrainMesh &t) -> const std::string & {
            static const std::string none;
            return !t.material_layers.empty() ? t.material_layers.front()
                   : !t.materials.empty()     ? t.materials.front()
                                              : none;
        };
        auto cell = [](const TerrainMesh &t) {
            if (t.vertices.empty())
                return std::uint64_t{};
            const auto &p = t.vertices.front().position;
            auto q = [](double v) {
                return std::uint64_t(std::clamp<std::int64_t>(std::int64_t(std::floor(v / 4096.)) + 32768, 0, 65535));
            };
            return (q(p.x) << 32) | (q(p.y) << 16) | q(p.z);
        };
        std::vector<std::pair<std::uint64_t, const TerrainMesh *>> keyed;
        keyed.reserve(terrain_order.size());
        for (auto *t : terrain_order)
            keyed.push_back({cell(*t), t});
        std::stable_sort(keyed.begin(), keyed.end(), [&](const auto &x, const auto &y) {
            const auto &a = primary(*x.second);
            const auto &b = primary(*y.second);
            if (x.second->kind != y.second->kind)
                return x.second->kind < y.second->kind;
            if (a != b)
                return a < b;
            return x.first < y.first;
        });
        for (std::size_t i = 0; i < keyed.size(); ++i)
            terrain_order[i] = keyed[i].second;
    }
    build_checkpoint();
    // A splice build's partial document lacks the terrains these flags read: its caller passes the full document's.
    const auto import_flags = [&]() -> std::pair<bool, bool> {
        if constexpr (std::is_same_v<S, BuildJob>)
            if (splice)
                return {s.splice_recovered_import, s.splice_vertex_tint};
        return {is_recovered_import(s.editor.document()), import_vertex_tint(s.editor.document())};
    }();
    const bool recovered_import = import_flags.first, apex_vertex_tint = import_flags.second;
    bool pick_ready = false;
    if (!s.wire)
    {
        // Non-wire terrain: serial pass decides visibility/LOD and output offsets; vertex and pick-triangle emission
        // runs in parallel per mesh into preallocated arrays; material ranges are then recorded serially in mesh order.
        struct TerrainJob
        {
            const TerrainMesh *terrain;
            bool active;
            std::span<const TerrainTriangle> rendered;
            std::size_t triangle_first, solid_first, line_first;
            std::vector<std::pair<std::size_t, std::size_t>> runs;
            std::vector<std::uint32_t> source_vertices;
            Vec3 low{}, high{};
            bool any{};
        };
        std::vector<TerrainJob> jobs;
        jobs.reserve(terrain_order.size());
        std::size_t triangle_total = g.triangles.size(), solid_total = g.solid.size();
        for (const auto *terrain_pointer : terrain_order)
        {
            const auto &terrain = *terrain_pointer;
            build_checkpoint();
            if (s.hidden_objects.contains(terrain.id))
            {
                g.filtered.insert(terrain.id);
                continue;
            }
            if (s.hide_decals && terrain.kind == TerrainMeshKind::Decal && !selected(s, terrain.id))
            {
                g.filtered.insert(terrain.id);
                continue;
            }
            if (!s.show_import_sky_planes && !selected(s, terrain.id) && recovered_import &&
                std::all_of(terrain.materials.begin(), terrain.materials.end(),
                            [](const auto &m) { return m == "tools/toolsskybox" || m == "tools/toolsskybox2d"; }))
                continue;
            if (terrain.kind == TerrainMeshKind::Surface)
                g.surface_ids.insert(terrain.id);
            bool active = selected(s, terrain.id);
            std::span<const TerrainTriangle> rendered = terrain.triangles;
            s.terrain_lod_source += terrain.triangles.size();
            if (s.terrain_preview_lod && terrain.kind == TerrainMeshKind::Surface && terrain.triangles.size() >= 4096)
            {
                auto [cached, added] = s.terrain_lod_cache.try_emplace(terrain.id);
                auto &entry = cached->second;
                if (added)
                {
                    Vec3 low{1e300, 1e300, 1e300}, high{-1e300, -1e300, -1e300};
                    for (const auto &v : terrain.vertices)
                    {
                        low = {std::min(low.x, v.position.x), std::min(low.y, v.position.y),
                               std::min(low.z, v.position.z)};
                        high = {std::max(high.x, v.position.x), std::max(high.y, v.position.y),
                                std::max(high.z, v.position.z)};
                    }
                    entry.center = (low + high) * .5;
                    entry.radius = length(high - low) * .5;
                }
                entry.distant = length(s.camera.eye - entry.center) - entry.radius > s.terrain_lod_distance;
                const bool editing = s.sculpt_mode || s.terrain_stroke || s.live_paint_transaction ||
                                     s.authoring != AuthoringMode::None || s.material_paint_mode || s.authoring_drag ||
                                     s.drag_axis >= 0;
                if (!active && !editing && !s.wire && entry.distant)
                {
                    if (!entry.attempted)
                    {
                        entry.attempted = true;
                        auto options = s.terrain_lod_options;
                        TerrainPreviewLod plan;
                        if (build_terrain_preview_lod(terrain, plan, options, entry.error))
                        {
                            const auto bytes = plan.triangles.capacity() * sizeof(TerrainTriangle);
                            if (s.terrain_lod_cache_bytes <= s.terrain_lod_cache_limit &&
                                bytes <= s.terrain_lod_cache_limit - s.terrain_lod_cache_bytes)
                            {
                                s.terrain_lod_cache_bytes += bytes;
                                entry.plan = std::move(plan);
                            }
                            else
                                entry.error = "Terrain LOD cache exceeds 32 MiB; exact geometry retained.";
                        }
                    }
                    if (!entry.plan.triangles.empty() && entry.plan.triangles.size() < terrain.triangles.size())
                    {
                        rendered = entry.plan.triangles;
                        ++s.terrain_lod_layers;
                        g.lod_terrains.insert(terrain.id);
                    }
                }
            }
            s.terrain_lod_rendered += rendered.size();
            jobs.push_back({&terrain, active, rendered, triangle_total, solid_total, g.lines.size()});
            triangle_total += terrain.triangles.size();
            solid_total += rendered.size() * 3;
        }
        WorldCache world;
        if (s.world_cache_pending && apex_vertex_tint && !jobs.empty())
            pick_ready = world.restore(s.editor.document(), g, jobs, solid_total, triangle_total);
        if (!pick_ready)
        {
            // Grown in steps after one reservation: the page faults of a multi-hundred-MB resize stay cancellable.
            {
                auto grow = [](auto &v, std::size_t total) {
                    v.reserve(total);
                    while (v.size() < total)
                    {
                        build_checkpoint();
                        v.resize(std::min(total, v.size() + (std::size_t(1) << 18)));
                    }
                };
                grow(g.triangles, triangle_total);
                grow(g.solid, solid_total);
                build_checkpoint();
            } // Large meshes are split into triangle-range pieces so one big world mesh still spreads over all cores;
              // adjacent
            // same-material runs of neighbouring pieces merge again in material_range_count.
            struct TerrainPiece
            {
                std::size_t job, triangle_begin, triangle_end, rendered_begin, rendered_end;
                std::vector<std::pair<std::size_t, std::size_t>> runs;
                std::vector<std::uint32_t> source_vertices;
                Vec3 low{}, high{};
                bool any{};
            };
            std::vector<TerrainPiece> pieces;
            for (std::size_t j = 0; j < jobs.size(); ++j)
            {
                const std::size_t T = jobs[j].terrain->triangles.size(), R = jobs[j].rendered.size(),
                                  k = std::max<std::size_t>(1, std::max(T, R) / 32768);
                for (std::size_t q = 0; q < k; ++q)
                    pieces.push_back({j, T * q / k, T * (q + 1) / k, R * q / k, R * (q + 1) / k});
            }
            std::vector<std::vector<std::array<double, 2>>> projected_sizes;
            for (const auto &owner : jobs)
                projected_sizes.push_back(terrain_projection_sizes(*owner.terrain));
            parallel_items(pieces.size(), [&](std::size_t piece_index) {
                build_checkpoint();
                auto &job = pieces[piece_index];
                const std::size_t owner_index = job.job;
                const auto &owner = jobs[owner_index];
                const auto &terrain = *owner.terrain;
                const bool active = owner.active;
                Vec3 base{.31, .53, .36};
                auto *triangle_out = g.triangles.data() + owner.triangle_first + job.triangle_begin;
                for (const auto &tri :
                     std::span(terrain.triangles).subspan(job.triangle_begin, job.triangle_end - job.triangle_begin))
                {
                    Vec3 p[3];
                    for (int i = 0; i < 3; ++i)
                    {
                        const auto &v = terrain.vertices[tri.indices[i]];
                        p[i] = {v.position.x, v.position.y, v.position.z};
                        if (active)
                        {
                            const Vec3 p0 = p[i];
                            [&](Vec3 p) {
                                if (!job.any)
                                {
                                    job.low = job.high = p;
                                    job.any = true;
                                }
                                else
                                {
                                    job.low = {std::min(job.low.x, p.x), std::min(job.low.y, p.y),
                                               std::min(job.low.z, p.z)};
                                    job.high = {std::max(job.high.x, p.x), std::max(job.high.y, p.y),
                                                std::max(job.high.z, p.z)};
                                }
                            }(p0);
                        }
                    }
                    *triangle_out++ = {p[0],  p[1], p[2], terrain.id, std::size_t(&tri - terrain.triangles.data()),
                                       false, true}; /* same identity as the serial path: mesh triangle index, so picks
                                                        resolve the triangle's material */
                }
                const bool layered_mesh = !terrain.material_layers.empty();
                const auto draw = terrain_draw_order(
                    terrain, owner.rendered.subspan(job.rendered_begin, job.rendered_end - job.rendered_begin));
                if (terrain.material_layers.size() > 1)
                    job.source_vertices.reserve((job.rendered_end - job.rendered_begin) * 3);
                Vertex *solid_out = g.solid.data() + owner.solid_first + job.rendered_begin * 3;
                std::size_t run_key = SIZE_MAX;
                for (std::size_t t = 0; t < job.rendered_end - job.rendered_begin; ++t)
                {
                    const auto &tri = layered_mesh ? *draw[t].triangle : owner.rendered[job.rendered_begin + t];
                    const std::size_t key_index =
                        layered_mesh ? draw[t].key
                                     : std::min(std::size_t(tri.material), terrain.materials.size());
                    if (key_index != run_key)
                    {
                        run_key = key_index;
                        job.runs.push_back({key_index, std::size_t(solid_out - g.solid.data())});
                    }
                    const auto uvs = terrain_triangle_uvs(terrain, tri, projected_sizes[owner_index], layered_mesh ? 0 : key_index);
                    std::size_t corner = 0;
                    for (auto index : tri.indices)
                    {
                        const auto &v = terrain.vertices[index];
                        auto out = vertex({v.position.x, v.position.y, v.position.z}, base, active ? 1.f : 0.f,
                                          {v.normal.x, v.normal.y, v.normal.z}, uvs[corner++]);
                        out.weights = {1, 0, 0, 0};
                        if (apex_vertex_tint)
                        {
                            out.r = 2 + v.color[0] / 255.f;
                            out.g = 2 + v.color[1] / 255.f;
                            out.b = 2 + v.color[2] / 255.f;
                            out.weights = {v.color[3] / 255.f, 0, 0, 0};
                        }
                        if (v.lightmap_uv[0] >= 0)
                        {
                            out.weights[2] = -1 - v.lightmap_uv[0];
                            out.weights[3] = -1 - v.lightmap_uv[1];
                        }
                        if (v.water_depth >= 0)
                            out.weights[1] = -1 - v.water_depth / 1024.f;
                        if (layered_mesh)
                            set_terrain_weights(out, terrain, draw[t].layers, index, corner - 1);
                        *solid_out++ = out;
                        if (terrain.material_layers.size() > 1)
                            job.source_vertices.push_back(index);
                    }
                }
            });
            for (const auto &piece : pieces)
            {
                build_checkpoint();
                auto &job = jobs[piece.job];
                if (piece.any)
                    for (auto p : {piece.low, piece.high})
                    {
                        if (!job.any)
                        {
                            job.low = job.high = p;
                            job.any = true;
                        }
                        else
                        {
                            job.low = {std::min(job.low.x, p.x), std::min(job.low.y, p.y), std::min(job.low.z, p.z)};
                            job.high = {std::max(job.high.x, p.x), std::max(job.high.y, p.y),
                                        std::max(job.high.z, p.z)};
                        }
                    }
                job.runs.insert(job.runs.end(), piece.runs.begin(), piece.runs.end());
                job.source_vertices.insert(job.source_vertices.end(), piece.source_vertices.begin(),
                                           piece.source_vertices.end());
            }
            // Last triangle producer. Capture before the material pass consumes source indices.
            if (world.enabled)
            {
                build_checkpoint();
                build_pick_index(g);
                pick_ready = true;
                world.save(g, jobs);
            }
        }
        for (auto &job : jobs)
        {
            const auto &terrain = *job.terrain;
            build_checkpoint();
            if (job.any)
                for (auto p : {job.low, job.high})
                {
                    if (!g.selected)
                    {
                        g.low = g.high = p;
                        g.selected = true;
                    }
                    else
                    {
                        g.low = {std::min(g.low.x, p.x), std::min(g.low.y, p.y), std::min(g.low.z, p.z)};
                        g.high = {std::max(g.high.x, p.x), std::max(g.high.y, p.y), std::max(g.high.z, p.z)};
                    }
                }
            std::vector<MaterialKey> keys;
            keys.resize(terrain_run_keys(terrain));
            std::vector<unsigned char> made(keys.size());
            auto key_at = [&](std::size_t i) -> const MaterialKey & {
                if (!made[i])
                {
                    made[i] = 1;
                    keys[i] = terrain_run_material(terrain, i);
                    request_surface(g, keys[i].name);
                    for (const auto &layer : keys[i].layers)
                        request_surface(g, layer);
                }
                return keys[i];
            };
            const std::size_t solid_end = job.solid_first + job.rendered.size() * 3;
            for (std::size_t r = 0; r < job.runs.size(); ++r)
            {
                const auto end = r + 1 < job.runs.size() ? job.runs[r + 1].second : solid_end;
                material_range_count(g, job.runs[r].second, end - job.runs[r].second, key_at(job.runs[r].first));
            }
            g.line_objects.push_back({job.line_first, 0, terrain.id});
            g.terrain_ranges.push_back({job.triangle_first, terrain.triangles.size(), job.active, terrain.id,
                                        job.solid_first, std::move(job.source_vertices), terrain.triangles.size(),
                                        job.rendered.size()});
            if (solid_end > job.solid_first)
                g.solid_objects.push_back({job.solid_first, solid_end - job.solid_first, terrain.id});
        }
    }
    else
        for (const auto *terrain_pointer : terrain_order)
        {
            const auto &terrain = *terrain_pointer;
            build_checkpoint();
            if (s.hidden_objects.contains(terrain.id))
            {
                g.filtered.insert(terrain.id);
                continue;
            }
            if (s.hide_decals && terrain.kind == TerrainMeshKind::Decal && !selected(s, terrain.id))
            {
                g.filtered.insert(terrain.id);
                continue;
            }
            if (!s.show_import_sky_planes && !selected(s, terrain.id) && recovered_import &&
                std::all_of(terrain.materials.begin(), terrain.materials.end(),
                            [](const auto &m) { return m == "tools/toolsskybox" || m == "tools/toolsskybox2d"; }))
                continue;
            const auto object_first = g.solid.size(), line_first = g.lines.size();
            if (terrain.kind == TerrainMeshKind::Surface)
                g.surface_ids.insert(terrain.id);
            bool active = selected(s, terrain.id);
            auto terrain_first = g.triangles.size();
            Vec3 base{.31, .53, .36};
            // Exact source triangles remain the sole picking/sculpting/wire source.
            for (const auto &tri : terrain.triangles)
            {
                Vec3 p[3];
                for (int i = 0; i < 3; ++i)
                {
                    const auto &v = terrain.vertices[tri.indices[i]];
                    p[i] = {v.position.x, v.position.y, v.position.z};
                    if (active)
                    {
                        if (!g.selected)
                        {
                            g.low = g.high = p[i];
                            g.selected = true;
                        }
                        else
                        {
                            g.low = {std::min(g.low.x, p[i].x), std::min(g.low.y, p[i].y), std::min(g.low.z, p[i].z)};
                            g.high = {std::max(g.high.x, p[i].x), std::max(g.high.y, p[i].y),
                                      std::max(g.high.z, p[i].z)};
                        }
                    }
                }
                g.triangles.push_back(
                    {p[0], p[1], p[2], terrain.id, std::size_t(&tri - terrain.triangles.data()), false, true});
                if (s.wire)
                    for (int i = 0; i < 3; ++i)
                        line(g, p[i], p[(i + 1) % 3], active ? Vec3{1, .72, .3} : Vec3{.24, .39, .29},
                             active ? 1.f : 0.f);
            }
            std::span<const TerrainTriangle> rendered = terrain.triangles;
            s.terrain_lod_source += terrain.triangles.size();
            if (s.terrain_preview_lod && terrain.kind == TerrainMeshKind::Surface && terrain.triangles.size() >= 4096)
            {
                auto [cached, added] = s.terrain_lod_cache.try_emplace(terrain.id);
                auto &entry = cached->second;
                if (added)
                {
                    Vec3 low{1e300, 1e300, 1e300}, high{-1e300, -1e300, -1e300};
                    for (const auto &v : terrain.vertices)
                    {
                        low = {std::min(low.x, v.position.x), std::min(low.y, v.position.y),
                               std::min(low.z, v.position.z)};
                        high = {std::max(high.x, v.position.x), std::max(high.y, v.position.y),
                                std::max(high.z, v.position.z)};
                    }
                    entry.center = (low + high) * .5;
                    entry.radius = length(high - low) * .5;
                }
                entry.distant = length(s.camera.eye - entry.center) - entry.radius > s.terrain_lod_distance;
                const bool editing = s.sculpt_mode || s.terrain_stroke || s.live_paint_transaction ||
                                     s.authoring != AuthoringMode::None || s.material_paint_mode || s.authoring_drag ||
                                     s.drag_axis >= 0;
                if (!active && !editing && !s.wire && entry.distant)
                {
                    if (!entry.attempted)
                    {
                        entry.attempted = true;
                        auto options = s.terrain_lod_options;
                        TerrainPreviewLod plan;
                        if (build_terrain_preview_lod(terrain, plan, options, entry.error))
                        {
                            const auto bytes = plan.triangles.capacity() * sizeof(TerrainTriangle);
                            if (s.terrain_lod_cache_bytes <= s.terrain_lod_cache_limit &&
                                bytes <= s.terrain_lod_cache_limit - s.terrain_lod_cache_bytes)
                            {
                                s.terrain_lod_cache_bytes += bytes;
                                entry.plan = std::move(plan);
                            }
                            else
                                entry.error = "Terrain LOD cache exceeds 32 MiB; exact geometry retained.";
                        }
                    }
                    if (!entry.plan.triangles.empty() && entry.plan.triangles.size() < terrain.triangles.size())
                    {
                        rendered = entry.plan.triangles;
                        ++s.terrain_lod_layers;
                        g.lod_terrains.insert(terrain.id);
                    }
                }
            }
            std::vector<std::uint32_t> source_vertices;
            if (terrain.material_layers.size() > 1)
                source_vertices.reserve(rendered.size() * 3);
            s.terrain_lod_rendered += rendered.size();
            if (!s.wire)
            {
                // Resolve material keys once per mesh/material index; emit one range per run.
                std::vector<MaterialKey> keys;
                const bool layered_mesh = !terrain.material_layers.empty();
                keys.resize(terrain_run_keys(terrain));
                std::vector<unsigned char> made(keys.size());
                auto key_at = [&](std::size_t i) -> const MaterialKey & {
                    if (!made[i])
                    {
                        made[i] = 1;
                        keys[i] = terrain_run_material(terrain, i);
                        request_surface(g, keys[i].name);
                        for (const auto &layer : keys[i].layers)
                            request_surface(g, layer);
                    }
                    return keys[i];
                };
                if (const auto need = g.solid.size() + rendered.size() * 3; need > g.solid.capacity())
                    g.solid.reserve(std::max(need, g.solid.capacity() * 2));
                const auto projected_sizes = terrain_projection_sizes(terrain);
                std::size_t run_key = SIZE_MAX, run_first = g.solid.size();
                const auto draw = terrain_draw_order(terrain, rendered);
                for (std::size_t t = 0; t < rendered.size(); ++t)
                {
                    const auto &tri = layered_mesh ? *draw[t].triangle : rendered[t];
                    const std::size_t key_index =
                        layered_mesh ? draw[t].key
                                     : std::min(std::size_t(tri.material), terrain.materials.size());
                    if (key_index != run_key)
                    {
                        if (run_key != SIZE_MAX)
                            material_range(g, run_first, key_at(run_key));
                        run_key = key_index;
                        run_first = g.solid.size();
                    }
                    const auto uvs = terrain_triangle_uvs(terrain, tri, projected_sizes, layered_mesh ? 0 : key_index);
                    std::size_t corner = 0;
                    for (auto index : tri.indices)
                    {
                        const auto &v = terrain.vertices[index];
                        auto out = vertex({v.position.x, v.position.y, v.position.z}, base, active ? 1.f : 0.f,
                                          {v.normal.x, v.normal.y, v.normal.z}, uvs[corner++]);
                        out.weights = {1, 0, 0, 0};
                        if (apex_vertex_tint)
                        {
                            out.r = 2 + v.color[0] / 255.f;
                            out.g = 2 + v.color[1] / 255.f;
                            out.b = 2 + v.color[2] / 255.f;
                            out.weights = {v.color[3] / 255.f, 0, 0, 0};
                        }
                        if (v.lightmap_uv[0] >= 0)
                        {
                            out.weights[2] = -1 - v.lightmap_uv[0];
                            out.weights[3] = -1 - v.lightmap_uv[1];
                        }
                        if (v.water_depth >= 0)
                            out.weights[1] = -1 - v.water_depth / 1024.f;
                        if (layered_mesh)
                            set_terrain_weights(out, terrain, draw[t].layers, index, corner - 1);
                        g.solid.push_back(out);
                        if (terrain.material_layers.size() > 1)
                            source_vertices.push_back(index);
                    }
                }
                if (run_key != SIZE_MAX)
                    material_range(g, run_first, key_at(run_key));
            }
            g.line_objects.push_back({line_first, g.lines.size() - line_first, terrain.id});
            g.terrain_ranges.push_back({terrain_first, g.triangles.size() - terrain_first, active, terrain.id,
                                        object_first, std::move(source_vertices), terrain.triangles.size(),
                                        rendered.size()});
            if (g.solid.size() > object_first)
                g.solid_objects.push_back({object_first, g.solid.size() - object_first, terrain.id});
        }
    // Per-object overlays: line objects of their entity, so a splice rebuilds them with it.
    build_checkpoint();
    for (const auto &e : s.editor.document().entities)
        entity_overlay_lines(s, g, e, class_of(e));
    // Relational overlays: one line range per kind over the whole document. A splice build reruns only the kinds its
    // caller asks for, over the full document (BuildJob::splice_document).
    build_checkpoint();
    {
        const Document *relational_document = &s.editor.document();
        unsigned kinds = (1u << RelationalKinds) - 1;
        if constexpr (std::is_same_v<S, BuildJob>)
            if (splice)
            {
                relational_document = s.splice_document;
                kinds = relational_document ? s.splice_relational : 0u;
            }
        for (unsigned k = 0; k < RelationalKinds; ++k)
            if (kinds >> k & 1)
            {
                auto &r = g.relational[k];
                r.first = g.lines.size();
                static constexpr const char *timer_names[] = {"relational:node-links", "relational:audio",
                                                              "relational:ropes", "relational:pairs"};
                StallTimer timer{timer_names[k]};
                relational_overlay(s, *relational_document, g, k, r);
                r.count = g.lines.size() - r.first;
            }
    }
    // Parse light entities once per document revision. Pixel evaluation, normal
    // interpolation and attenuation stay on the GPU; no CPU face shading occurs.
    build_checkpoint();
    const environment_lights::CompiledFalloff falloff(g.probes ? worldlights::Bytes(g.probes->world_light_bytes)
                                                               : worldlights::Bytes{});
    for (const auto &entity : s.editor.document().entities)
        if (rb_class_is_s3("local_light", class_of(entity)) && !s.hidden_objects.contains(entity.id))
        {
            ViewportLight light;
            if (!environment_lights::read(entity, rb_class_is_s3("spot_light", class_of(entity)), light))
            {
                ++g.invalid_lights;
                g.invalid_light_ids.insert(entity.id);
                continue;
            }
            falloff.apply(entity, light);
            light.selected = selected(s, entity.id);
            g.lights.push_back(light);
        }
        else if (entity_previews::light(class_of(entity)) && !s.hidden_objects.contains(entity.id))
        {
            ViewportLight light;
            const auto state = entity_previews::read_light(entity, light);
            if (state == entity_previews::LightState::invalid)
            {
                ++g.invalid_lights;
                g.invalid_light_ids.insert(entity.id);
            }
            if (state != entity_previews::LightState::lit)
                continue;
            light.selected = selected(s, entity.id);
            g.lights.push_back(light);
        }
        else if (!splice && class_of(entity) == "color_correction")
        {
            g.corrections.collect(entity);
            g.correction_ids.insert(entity.id);
        }
    build_checkpoint();
    if (!splice)
    {
        collect_effects(s, g);
        g.map_light = derive_import_lighting(s.editor.document());
        g.apex_sky = s.editor.document().apex_sky;
        g.lightmap_path =
            s.editor.document().entities.empty()
                ? std::string()
                : std::string(s.editor.document().entities.front().property("_resource_import_lightmap"));
    }
    // Spare scene lines for per-object splices (zero vertices: no chunk covers them, see Geometry::line_spare).
    if (!splice && !s.wire)
    {
        g.line_spare = splice_spare(g.lines.size());
        g.lines.resize(g.lines.size() + g.line_spare, Vertex{});
    }
    g.scene_line_vertices = g.lines.size();
    if (!splice)
        refresh_background_grid(s, false);
    build_checkpoint();
    if (!pick_ready && splice) // spliced triangles are picked linearly after the BVH (see pick_surface)
        triangle_object_bounds(g);
    else if (!pick_ready)
        build_pick_index(g);
    build_checkpoint();
    for (const auto &prop : g.props)
    {
        auto corners = prop_corners(prop);
        MoveSnapBounds bounds{prop.id, corners[0], corners[0]};
        for (auto p : corners)
        {
            bounds.minimum = {std::min(bounds.minimum.x, p.x), std::min(bounds.minimum.y, p.y),
                              std::min(bounds.minimum.z, p.z)};
            bounds.maximum = {std::max(bounds.maximum.x, p.x), std::max(bounds.maximum.y, p.y),
                              std::max(bounds.maximum.z, p.z)};
        }
        g.object_bounds.push_back(bounds);
    }
    // Spare solid corners for per-object splices, last in the stream (Geometry::solid_spare).
    if (!splice && !s.wire && !g.solid.mapped()) // mapped from the scene cache: made by the first splice
    {
        g.solid_spare = splice_spare(g.solid.size());
        g.solid.resize(g.solid.size() + g.solid_spare);
    }
    triangle_runs(g);
    build_checkpoint();
    geometry_id_index(g); // on the build worker for asynchronous builds: edits and selection only read it
}
void build(State &s)
{
    struct BuildTimer
    {
        State &s;
        std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        ~BuildTimer()
        {
            s.last_build_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (s.last_build_seconds > .05)
                rsr::load_trace("editor: build " + std::to_string(int(s.last_build_seconds * 1000)) + " ms");
        }
    };
    cancel_build_job(s);
    BuildTimer build_timer{s};
    GeometryKey wanted;
    if (build_reuse(s, wanted))
        return;
    build_retire(s, wanted);
    build_lod_reset(s);
    s.geometry_owner = std::make_unique<Geometry>();
    build_scene(s, s.geometry(), universal_map_packages_pending());
    // Same post-pass as the background worker, inside this already-blocking build: the auto sky (parked in
    // auto_sky_pending for prepare_auto_sky) on a helper thread while the prop grid is computed here, so neither costs
    // a later frame. std::async: a throw on either side propagates (get() rethrows; the future's destructor waits
    // during unwinding) instead of terminating.
    {
        auto &g = s.geometry();
        std::future<decltype(compute_auto_sky(s.editor.document(), g))> sky_worker;
        if (s.effects.projected_sky && !s.wire && !g.props.empty())
            sky_worker = std::async(std::launch::async, [&s, &g, place = rsr::job_log::here] { const rsr::job_log::Bind bound(place); return compute_auto_sky(s.editor.document(), g); });
        compute_prop_grid(g.props, g.prop_grid);
        g.prop_grid.serial = g.prop_serial;
        g.prop_hash.valid = false;
        prop_hashes_extend(g);
        if (sky_worker.valid())
        {
            s.auto_sky_pending = sky_worker.get();
            s.auto_sky_pending_serial = g.prop_serial;
        }
    }
    s.geometry_key = scene_history_key(s);
    ++s.geometry_generation;
    s.rendered_revision = s.editor.revision();
    s.rebuild = false;
    s.world_cache_pending = false;
}
bool selected(const BuildJob &s, ObjectId id)
{
    return s.selection.contains(id);
}
void BuildJobDeleter::operator()(BuildJob *job) const
{
    if (!job)
        return;
    if (job->worker.joinable())
    {
        if (!job->done)
            build_cancel_requested = true;
        job->worker.join();
        build_cancel_requested = false;
    }
    delete job;
}
// Joins a running job: cancel=true aborts it (result discarded), otherwise waits for its result. Restores the
// terrain LOD cache the job borrowed when the result is discarded.
void finish_build_job(State &s, bool cancel)
{
    auto &job = s.build_job;
    if (!job)
        return;
    if (job->worker.joinable())
    {
        if (cancel && !job->done)
            build_cancel_requested = true;
        job->worker.join();
        build_cancel_requested = false;
    }
    // The worker is done reading: hand the snapshot back so the next launch syncs it instead of copying the map.
    job->editor.snapshot.reset();
    // Generation token: a job launched for a document that has since been replaced (map open, import, recovery
    // restore) is discarded whatever its state, so no result of the previous map is ever installed or reported.
    const bool stale = job->editor.load_generation_ != s.editor.load_generation();
    if (stale || job->cancelled || job->failed)
    {
        if (stale)
            s.build_cancels = 0;
        else if (job->failed)
        {
            s.build_async_failed = true;
            s.status = "The 3D view could not be updated: " + job->error;
            rsr::load_trace("editor: async build failed: " + job->error);
        }
        else
            ++s.build_cancels;
        if (!stale && s.terrain_lod_cache.empty())
        {
            s.terrain_lod_cache = std::move(job->terrain_lod_cache);
            s.terrain_lod_cache_bytes = job->terrain_lod_cache_bytes;
        }
        std::thread([discarded = std::move(job)]() mutable { discarded.reset(); }).detach();
        s.rebuild = true;
    }
} // partial geometry frees off the UI thread
void cancel_build_job(State &s)
{
    finish_build_job(s, true);
}
// Editor before-write hook. A running build reads its own document snapshot, so it is neither cancelled nor awaited:
// it finishes, installs, and the newer revision follows (incrementally where the journal allows).
void save_before_write(State &s); // map_editor_save_job.inl: waits only for a running save's serialization
void build_before_write(State &s)
{
    save_before_write(s);
}
bool build_in_flight(const State &s)
{
    return s.build_job && s.build_job->editor.revision() == s.editor.revision();
}
void poll_build(State &s)
{
    StallTimer stall_timer{"poll-build"};
    auto &job = s.build_job;
    if (!job || !job->done.load())
        return;
    finish_build_job(s, false);
    if (!job)
        return;
    std::unique_ptr<BuildJob, BuildJobDeleter> finished = std::move(job);
    s.build_cancels = 0;
    static const bool geometry_deltas_on = [] {
        const char *v = rsr::env_setting("RSR_GEOMETRY_DELTA");
        return v && std::string_view(v) == "1";
    }(); /* opt-in until restore exactness is image-verified on KC */
    /* Terrain-LOD / marker rebuilds usually leave the prop set untouched: adopting the previous serials (and its
     * auto-sky prop split) avoids a synchronous full re-cull + prop-grid rebuild + auto-sky snapshot at install (12-40
     * ms spikes). Exact comparison, so any prop difference still takes the full path. */
    bool props_same = false;
    std::optional<StallTimer> pb_t;
    pb_t.emplace(StallTimer{"poll-build:compare"});
    if (const Geometry *prev = s.geometry_owner.get(); prev && finished->owner)
    {
        auto &n = *finished->owner;
        static_assert(std::is_trivially_copyable_v<map::ModelInstanceGpu>);
        const auto same_instance = [](const PropInstance &a, const PropInstance &b) {
            return a.rows == b.rows && a.sphere == b.sphere && a.local_low == b.local_low &&
                   a.local_high == b.local_high && a.scale_squared == b.scale_squared &&
                   a.fade_squared == b.fade_squared && a.id == b.id && a.portal_id == b.portal_id &&
                   a.model == b.model && a.lighting == b.lighting && a.selected == b.selected && a.screen == b.screen;
        };
        /* exact comparison of ~450k props split across the cores (was 10-20 ms single-threaded on the UI thread per
         * terrain-LOD install) */
        pb_t.reset();
        pb_t.emplace(StallTimer{"poll-build:vectors"});
        const auto parallel_same = [](std::size_t count, auto &&same_range) {
            StallTimer par_t{"poll-build:par"};
            std::atomic<bool> ok{true};
            parallel_ranges(count, 32768, [&](std::size_t i0, std::size_t i1) {
                if (ok.load(std::memory_order_relaxed) && !same_range(i0, i1))
                    ok = false;
            });
            return ok.load();
        };
        /* hashes from the build worker (n) and from the live set (prev, extended over streamed appends only) replace
         * the ~9 ms memcmp; any unrecorded change falls back to the exact comparison */
        if (prop_hashes_prefix_valid(*prev) &&
            (prev->prop_hash.props != prev->props.size() || prev->prop_hash.lights != prev->prop_lighting.size()))
            prop_hashes_extend(*s.geometry_owner);
        const auto hash_current = [](const Geometry &g) {
            return prop_hashes_prefix_valid(g) && g.prop_hash.props == g.props.size() &&
                   g.prop_hash.lights == g.prop_lighting.size();
        };
        const bool hashed = hash_current(*prev) && hash_current(n);
        stall_note(hashed ? "install:hash-compare" : "install:exact-compare");
        const bool same_layout =
            prev->prop_serial && prev->props.size() == n.props.size() && prev->props_hidden == n.props_hidden &&
            prev->prop_models == n.prop_models && prev->prop_model_screen == n.prop_model_screen &&
            prev->prop_model_names == n.prop_model_names && prev->prop_lighting_group == n.prop_lighting_group &&
            prev->prop_lighting_rep == n.prop_lighting_rep &&
            prev->prop_lighting_rep_order == n.prop_lighting_rep_order &&
            prev->prop_lighting.size() == n.prop_lighting.size();
        props_same = same_layout &&
                     (hashed ? prev->prop_hash.light_ranges == n.prop_hash.light_ranges
                             : parallel_same(n.prop_lighting.size(),
                                             [&](std::size_t i0, std::size_t i1) {
                                                 return !std::memcmp(prev->prop_lighting.data() + i0,
                                                                     n.prop_lighting.data() + i0,
                                                                     (i1 - i0) * sizeof(map::ModelInstanceGpu));
                                             })) &&
                     (hashed ? prev->prop_hash.prop_ranges == n.prop_hash.prop_ranges
                             : parallel_same(n.props.size(), [&](std::size_t i0, std::size_t i1) {
                                   return std::equal(prev->props.begin() + std::ptrdiff_t(i0),
                                                     prev->props.begin() + std::ptrdiff_t(i1),
                                                     n.props.begin() + std::ptrdiff_t(i0), same_instance);
                               }));
        if (!props_same && same_layout && hashed && prev->prop_hash.prop_ranges == n.prop_hash.prop_ranges &&
            prev->sky_props.empty() && !prev->sky_props_serial && !prev->prop_transform_serial)
            finished->install.compatible_from = prev->prop_serial;
        pb_t.reset();
        pb_t.emplace(StallTimer{"poll-build:adopt"});
        if (props_same)
        {
            n.prop_serial = prev->prop_serial;
            n.prop_grid.serial = prev->prop_serial;
            n.prop_transform_serial = prev->prop_transform_serial;
            n.prop_transform_from = prev->prop_transform_from;
            n.prop_moved = prev->prop_moved;
            n.prop_append_from_serial = prev->prop_append_from_serial;
            n.prop_append_from_count = prev->prop_append_from_count;
            n.prop_append_base = prev->prop_append_base;
            n.prop_append_base_count = prev->prop_append_base_count;
            n.prop_pick = prev->prop_pick; // same props: the pick tree and its loose list stay valid
            if (n.prop_hash.valid)
            {
                n.prop_hash.serial = n.prop_serial;
                n.prop_hash.transform_serial = n.prop_transform_serial;
            } /* same content, adopted serials */
            /* adopt the current sky split even when the worker computed a new one: prepare_auto_sky keeps its serial
             * when the new split is identical, so an unchanged sky set no longer forces a synchronous full re-cull per
             * install */
            n.sky_props = prev->sky_props;
            n.sky_prop_indices = prev->sky_prop_indices;
            n.sky_props_serial = prev->sky_props_serial;
        }
    }
    pb_t.reset();
    pb_t.emplace(StallTimer{"poll-build:retire"});
    build_retire(s, finished->key, geometry_deltas_on ? finished->owner.get() : nullptr);
    pb_t.reset();
    auto retired = std::move(s.geometry_owner);
    s.geometry_owner = std::move(finished->owner);
    s.world_cache_pending = false;
    if (!props_same && s.canvas)
    {
        StallTimer t{"poll-build:props"};
        s.canvas->queue_props(std::move(finished->install));
    }
    if (finished->sky.computed)
    {
        s.auto_sky_pending = std::move(finished->sky);
        s.auto_sky_pending_serial = s.geometry_owner->prop_serial;
    }
    // Release the replaced geometry (up to ~1 GB of vectors and sets) off the UI thread.
    if (retired)
        std::thread([old = std::move(retired)]() mutable { old.reset(); }).detach();
    std::swap(s.terrain_lod_cache,
              finished->terrain_lod_cache); /* the replaced cache is freed with the job, off the UI thread */
    s.terrain_lod_cache_bytes = finished->terrain_lod_cache_bytes;
    s.terrain_lod_source = finished->terrain_lod_source;
    s.terrain_lod_rendered = finished->terrain_lod_rendered;
    s.terrain_lod_layers = finished->terrain_lod_layers;
    s.marker_eye = finished->marker_eye;
    s.geometry_key = finished->key;
    ++s.geometry_generation;
    if (props_same)
        s.props_same_generation = s.geometry_generation;
    s.rendered_revision = finished->editor.revision();
    s.last_build_seconds = finished->seconds;
    if (!s.geometry_owner->pending_order.empty())
        s.asset_append_more = true;
    rsr::load_trace("editor: async build " + std::to_string(int(finished->seconds * 1000)) + " ms installed");
    pb_t.emplace(StallTimer{"poll-build:grid"});
    refresh_background_grid(s, false);
    pb_t.reset();
    if (s.editor.selection_revision() != finished->selection_revision)
        selection_changed(s);
    std::thread([job = std::move(finished)]() mutable {
        job.reset();
    }).detach(); /* selection sets and the old terrain LOD cache: freed off the UI thread (worker already joined) */
}
// Everything build_scene reads from State besides the document and the terrain LOD cache (launch_build and the
// per-object splice build share it).
void copy_build_settings(const State &s, BuildJob &j)
{
    j.selection_list = s.editor.selection();
    j.selection_revision = s.editor.selection_revision();
    j.world_cache_pending = s.world_cache_pending;
    j.wire = s.wire;
    j.hidden_objects = s.hidden_objects;
    j.hide_triggers = s.hide_triggers;
    j.hide_point_markers = s.hide_point_markers;
    j.hide_decals = s.hide_decals;
    j.show_import_sky_planes = s.show_import_sky_planes;
    j.terrain_preview_lod = s.terrain_preview_lod;
    j.sculpt_mode = s.sculpt_mode;
    j.terrain_stroke = s.terrain_stroke;
    j.live_paint_transaction = s.live_paint_transaction;
    j.material_paint_mode = s.material_paint_mode;
    j.authoring_drag = s.authoring_drag;
    j.show_grid = s.show_grid;
    j.authoring = s.authoring;
    j.drag_axis = s.drag_axis;
    j.grid = s.grid;
    j.terrain_lod_distance = s.terrain_lod_distance;
    j.hidden_prefixes = s.hidden_prefixes;
    j.effects = s.effects;
    j.camera = s.camera;
    j.marker_eye = s.marker_eye;
    j.terrain_lod_cache_bytes = s.terrain_lod_cache_bytes;
    j.terrain_lod_cache_limit = s.terrain_lod_cache_limit;
    j.terrain_lod_options = s.terrain_lod_options;
}
void launch_build(State &s)
{
    GeometryKey wanted;
    if (s.compact_pending && !s.rebuild)
    {
        // Compaction of the spliced streams: the same state rebuilt in full (no reuse of the installed geometry).
        s.compact_pending = false;
        wanted = scene_history_key(s);
        rsr::load_trace("editor: compacting spliced geometry (" + std::to_string(s.geometry().splice_dead) +
                        " dead vertices" + (s.geometry().splice_grown ? ", spare grown" : "") + ")");
    }
    else if (build_reuse(s, wanted))
        return;
    build_lod_reset(s);
    std::unique_ptr<BuildJob, BuildJobDeleter> job(new BuildJob);
    auto &j = *job;
    {
        StallTimer t{"launch-build:snapshot"};
        j.editor = {s.editor.reader_snapshot(), s.editor.revision(), s.editor.load_generation(),
                    s.editor.original_import()};
    }
    copy_build_settings(s, j);
    j.terrain_lod_cache = std::move(s.terrain_lod_cache);
    s.terrain_lod_cache.clear();
    j.owner = std::make_unique<Geometry>();
    j.key = wanted;
    s.rebuild = false;
    s.editor.set_before_write([&s] { build_before_write(s); });
    if (s.canvas)
        s.canvas->snapshot_props(j.install);
    s.geometry_history.set_discard([](std::unique_ptr<Geometry> &&old) {
        if (old)
            std::thread([g = std::move(old)]() mutable { g.reset(); }).detach();
    }); // large geometries free off the UI thread
    // Below-normal priority: the render thread keeps its core while the build runs (its parallel_for helpers inherit
    // it).
    j.worker = std::thread([&j, defer_models = universal_map_packages_pending()] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        const auto start = std::chrono::steady_clock::now();
        rsr::job_log::Job log("rebuild", "scene of the open map");
        try
        {
            j.selection.insert(j.selection_list.begin(), j.selection_list.end());
            build_scene(j, *j.owner, defer_models);
            auto &g = *j.owner;
            // Swap-frame work done here instead of on the UI thread: auto sky, prop grid, world tangents.
            if (j.effects.projected_sky && !j.wire && !g.props.empty())
                j.sky = compute_auto_sky(j.editor.document(), g);
            compute_prop_grid(g.props, g.prop_grid);
            g.prop_grid.serial = g.prop_serial;
            g.prop_hash.valid = false;
            prop_hashes_extend(g);
            j.install.prepare(g, [] { build_checkpoint(); });
            if (g.vertex_serial != g.solid_tangents_serial && g.vertex_serial && !g.solid.empty())
            {
                g.solid_tangents = map::native_vertex_tangents(reinterpret_cast<const float *>(g.solid.data()),
                                                               sizeof(Vertex) / sizeof(float), g.solid.size());
                g.solid_tangents_serial = g.vertex_serial;
            }
            if (g.vertex_serial)
            {
                const auto count = g.solid.size() + g.lines.size();
                g.vertex_block_hashes.assign((count + geometry_upload_block - 1) / geometry_upload_block, 0);
                parallel_ranges(g.vertex_block_hashes.size(), 4, [&](std::size_t b0, std::size_t b1) {
                    for (auto b = b0; b < b1; ++b)
                        g.vertex_block_hashes[b] = geometry_block_hash(
                            g, b * geometry_upload_block, std::min(count, (b + 1) * geometry_upload_block));
                });
                g.vertex_block_hashes_serial = g.vertex_serial;
                compute_render_chunks(g, g.pre_chunks, g.pre_chunk_materials, g.pre_portals);
                g.pre_chunks_hidden = hidden_signature(g);
                g.pre_chunks_serial = g.vertex_serial;
            }
        }
        catch (const BuildCancelled &)
        {
            j.cancelled = true;
        }
        catch (const std::exception &e)
        {
            j.failed = true;
            j.error = e.what();
        }
        catch (...)
        {
            j.failed = true;
            j.error = "unknown error";
        }
        if (j.failed)
            log.fail(j.error);
        j.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        j.done = true;
    });
    s.build_job = std::move(job);
}
void apply_pending_focus(State &s)
{
    if (!s.focus_pending || s.rebuild || s.build_job)
        return;
    s.focus_pending = false;
    if (s.geometry().selected)
        focus(s);
    else if (const auto *e = s.focus_entity ? find_entity(s, s.focus_entity) : nullptr)
        s.camera.eye = e->origin() - s.camera.forward() * 256;
    s.focus_entity = {};
}
// Selected ids plus the brushes of selected entities (looked up, not scanned), sorted and unique.
std::vector<ObjectId> expanded_selection(State &s)
{
    std::vector<ObjectId> sel(s.editor.selection().begin(), s.editor.selection().end());
    for (const auto id : s.editor.selection())
        if (const auto *entity = find_entity(s, id))
            for (const auto &brush : entity->brushes)
                sel.push_back(brush.id);
    std::sort(sel.begin(), sel.end());
    sel.erase(std::unique(sel.begin(), sel.end()), sel.end());
    return sel;
}
// g.selected / low / high from the bounds of the given ids (index lookups, cost proportional to the selection).
void selection_bounds(Geometry &g, const std::vector<ObjectId> &sel)
{
    g.selected = false;
    for (const auto id : sel)
        for_geometry_id(g, id, [&](const Geometry::IdSlot &slot) {
            if (slot.kind != IdBounds)
                return;
            const auto &bounds = g.object_bounds[slot.index];
            if (!g.selected)
            {
                g.low = bounds.minimum;
                g.high = bounds.maximum;
                g.selected = true;
            }
            else
            {
                g.low = {std::min(g.low.x, bounds.minimum.x), std::min(g.low.y, bounds.minimum.y),
                         std::min(g.low.z, bounds.minimum.z)};
                g.high = {std::max(g.high.x, bounds.maximum.x), std::max(g.high.y, bounds.maximum.y),
                          std::max(g.high.z, bounds.maximum.z)};
            }
        });
}
// Per-object scene splice ("only what changed is rebuilt"). Walks the view journal from the displayed revision to the
// current one and patches the installed geometry for exactly the objects the steps touched (ViewChange::objects):
//  - an object still a loaded instanced prop with the same model slot and lighting class is rewritten in place;
//  - an object that stopped being one (deleted, model or lighting class changed, now filtered or pending) has its
//    prop tombstoned in place (degenerate rows, id 0) and its bounds removed;
//  - an object that became one (placed, pasted, undo of a delete) is appended through the streamed-append path;
//  - a now-pending model is queued for append_arrived_props.
// The id index, selection bookkeeping, lighting classes and the canvas chains (prop_transform_serial for in-place
// slots, prop_append_from_serial for appended ones) are kept current. Brushes, terrains and drawn
// markers splice per object through a mini build (Blocks A-D); sky and relational overlays return false with the reason
// traced: the caller builds.
bool apply_incremental_edit(State &s)
{
    StallTimer stall_timer{"incremental-edit"};
    std::optional<StallTimer> phase{StallTimer{"incremental-edit:plan"}}; // per-phase stall sections
    static const bool enabled = [] {
        const char *v = rsr::env_setting("RSR_INCREMENTAL_EDIT");
        return !v || std::string_view(v) != "0";
    }();
    if (!enabled || !s.geometry_owner || !s.geometry_key || s.wire)
        return false;
    const auto revision = s.editor.revision(), base = s.geometry_key->state_id;
    if (base == revision)
        return false; // nothing to catch up (called every frame while a build runs)
    if (s.incremental_refused_base == base && s.incremental_refused == revision)
        return false; // refused for this journal span already (the running build catches up)
    if (s.rendered_revision != base)
    {
        rsr::load_trace("editor: incremental edit skipped (base " + std::to_string(base) + " revision " +
                        std::to_string(revision) + " rendered " + std::to_string(s.rendered_revision) + ")");
        return false;
    }
    const auto wanted = scene_history_key(s);
    if (wanted.state_id != revision || wanted.render_settings != s.geometry_key->render_settings ||
        wanted.asset_geometry_revision != s.geometry_key->asset_geometry_revision)
    {
        rsr::load_trace("editor: incremental edit skipped (key " + std::to_string(wanted.state_id != revision) +
                        std::to_string(wanted.render_settings != s.geometry_key->render_settings) +
                        std::to_string(wanted.asset_geometry_revision != s.geometry_key->asset_geometry_revision) +
                        ")");
        return false;
    }
    auto skip = [&](const std::string &why) {
        s.incremental_refused_base = base;
        s.incremental_refused = revision;
        rsr::load_trace("editor: incremental edit skipped (" + why + ")");
        return false;
    };
    // Journal walk: the union of the objects, brushes and terrains every step touched.
    const auto &log = s.editor.view_changes();
    std::vector<ObjectId> idv, brush_changes, property_changes;
    std::vector<std::uint64_t> terrain_changes;
    bool structural = false, sky_changed = false;
    std::size_t at = log.size();
    for (auto state = revision; state != base;)
    {
        while (at && log[at - 1].to != state)
            --at;
        if (!at)
            return skip("journal");
        const auto &change = log[--at];
        sky_changed = sky_changed || change.sky; // the projected sky region: read by auto sky only (refreshed below)
        structural = structural || !change.entities_only;
        idv.insert(idv.end(), change.objects.begin(), change.objects.end());
        brush_changes.insert(brush_changes.end(), change.brush_ids.begin(), change.brush_ids.end());
        property_changes.insert(property_changes.end(), change.property_objects.begin(),
                                change.property_objects.end());
        terrain_changes.insert(terrain_changes.end(), change.terrain_ids.begin(), change.terrain_ids.end());
        state = change.from;
    }
    auto unique = [](auto &v) {
        std::sort(v.begin(), v.end());
        v.erase(std::unique(v.begin(), v.end()), v.end());
    };
    unique(idv);
    unique(brush_changes);
    unique(property_changes);
    unique(terrain_changes);
    auto &g = s.geometry();
    const auto &entities = s.editor.document().entities;
    // Pending-model queues hold document indices: valid only while no entity was inserted or removed.
    if (structural && !g.pending_props.empty())
        return skip("pending models with inserted or removed entities");
    auto find = [&](ObjectId id) { return s.editor.find_entity(id); };
    geometry_id_index(g); // current before any position changes (normally already built by the worker)
    const auto sizes_before = geometry_id_sizes(g);
    const bool applied_current = g.selection_applied_valid && g.selection_applied_serial == g.vertex_serial &&
                                 g.selection_applied_sizes == sizes_before;
    auto applied_flag = [&](ObjectId id) {
        return applied_current ? std::binary_search(g.selection_applied.begin(), g.selection_applied.end(), id)
                               : selected(s, id);
    };
    const auto hidden_prefixes = hidden_prefix_list(s.hidden_prefixes);
    std::unordered_map<std::string, ModelLookup> lookups, body_variants;
    enum class Next
    {
        None,
        Filtered,
        Pending,
        Prop
    };
    struct Plan
    {
        ObjectId id{};
        const Entity *entity{};
        std::uint32_t order{};
        std::size_t old_prop{SIZE_MAX}, old_bounds{SIZE_MAX};
        Next next{Next::None};
        const std::string *name{};
        const ModelLookup *model{};
        PropTransform transform;
        bool in_place{};
        PropInstance prop; // in place: the rewritten instance
        map::ModelInstanceGpu record;
        std::uint64_t key{};
        bool lit{};
    };
    std::vector<Plan> plans;
    std::deque<std::string> class_names; // game-data models (placement::class_model) that Plan::name points at
    plans.reserve(idv.size());
    // Per-object splice (brushes, terrains, point markers, lights; research/rebuild_splice_design.md): `tomb` lists
    // the ids whose drawn geometry is collapsed in place; the objects still present are rebuilt by a build of only them
    // (build_scene with BuildJob::splice_base) and written into the spare streams. Objects other objects draw from
    // (overlays, link targets) and world-class properties still rebuild the scene.
    std::vector<ObjectId> tomb;
    std::vector<std::size_t> whole;                             // entity positions rebuilt whole
    std::map<std::size_t, std::vector<ObjectId>> world_brushes; // world-class entity position -> brushes rebuilt
    // Relational overlay kinds an edited (or removed: now null) entity reaches: what each kind read last time (ids,
    // names), and what the entity's current state makes it read now. Corrections and the sky camera are re-derived.
    unsigned relational_kinds = 0;
    bool corrections_changed = false, sky_camera_changed = false, effects_changed = false;
    // Zipline link gate changes of this edit (id -> link_guid definitions now; empty when none or removed).
    std::unordered_map<ObjectId, std::vector<std::uint64_t>> link_current;
    std::unordered_map<std::uint64_t, std::int64_t> link_delta;
    auto reach = [&](ObjectId id, const Entity *now) {
        for (unsigned k = 0; k < RelationalKinds; ++k)
            if (g.relational[k].ids.contains(id) || (g.relational[k].failed_global && structural))
                relational_kinds |= 1u << k;
        corrections_changed = corrections_changed || g.correction_ids.contains(id);
        effects_changed = effects_changed || g.placed_effects.reached_by(id, now);
        // Zipline pairs over an entity that only carries links: its link_guid definitions leave the gate and the new
        // ones join it. A rerun only when a value would be rejected, a definition becomes ambiguous, or the last run
        // failed (an edit of linked entities can clear its cause).
        if (!(relational_kinds >> RelationalPairs & 1))
        {
            // Read-only here: the gate is updated after the splice commits (link_updates), never on a refusal.
            const auto &pairs = g.relational[RelationalPairs];
            auto definitions = [&](std::uint64_t n) {
                const auto c = pairs.link_definitions.find(n);
                return std::int64_t(c == pairs.link_definitions.end() ? 0 : c->second) + link_delta[n];
            };
            bool linked = false, rerun = false;
            const auto old = link_current.contains(id) ? link_current.find(id) : link_current.end();
            const std::vector<std::uint64_t> *before = nullptr;
            if (old != link_current.end())
                before = &old->second;
            else if (const auto found = pairs.link_guids.find(id); found != pairs.link_guids.end())
                before = &found->second;
            if (before)
            {
                linked = linked || !before->empty();
                for (const auto n : *before)
                    --link_delta[n];
            }
            std::vector<std::uint64_t> defined;
            if (now)
                for (const auto &[key, value] : now->properties)
                    if (entity_link_key(key))
                    {
                        linked = true;
                        std::uint64_t n{};
                        if (!zipline_link_value(value, n))
                            rerun = true;
                        else if (key.size() == 9)
                            defined.push_back(n);
                    }
            for (const auto n : defined)
            {
                ++link_delta[n];
                rerun = rerun || definitions(n) > 1;
            }
            link_current.insert_or_assign(id, std::move(defined));
            if (rerun || (linked && pairs.failed_global))
                relational_kinds |= 1u << RelationalPairs;
        }
        if (!now)
            return;
        const auto &cls = entity_value(*now, "classname");
        if (rb_class_is_s3("node_link", cls))
            relational_kinds |= 1u << RelationalNodeLinks;
        else if (const auto *profile = ai_graph_point_profile(cls); profile && profile->node)
            relational_kinds |= 1u << RelationalNodeLinks;
        const auto &name = entity_value(*now, "targetname"), &guid = entity_value(*now, "link_guid");
        const auto &audio = g.relational[RelationalAudio].names;
        if ((find_audio_entity(cls) && selected(s, id)) || (!name.empty() && audio.contains(name)) ||
            (!guid.empty() && audio.contains(guid)))
            relational_kinds |= 1u << RelationalAudio;
        if (zipline_rope_entity(*now) ||
            (!name.empty() && g.relational[RelationalRopes].names.contains(ascii_folded(name))))
            relational_kinds |= 1u << RelationalRopes;
        if (zipline_pair_entity(*now))
            relational_kinds |= 1u << RelationalPairs;
        corrections_changed = corrections_changed || cls == "color_correction";
        sky_camera_changed = sky_camera_changed || rb_class_is_s3("sky_camera", cls);
    };
    // A changed brush also changes the shading of the curve it is or was part of: the brushes linked to it through
    // smooth edges are rebuilt with it.
    {
        struct Shaded
        {
            std::vector<FacePolygon> polygons;
            std::vector<SmoothingFace> faces;
        };
        auto shades = [](const Shaded &b) {
            return std::any_of(b.faces.begin(), b.faces.end(), [](const SmoothingFace &f) {
                return f.smoothing.value_or(0) != 0 ||
                       (!f.smoothing && int(f.normal.x == 0) + int(f.normal.y == 0) + int(f.normal.z == 0) < 2);
            });
        };
        std::unordered_map<std::size_t, std::unordered_map<ObjectId, const Brush *>> brushes_of;
        auto lookup = [&](ObjectId id) -> const Brush * {
            const auto holder = s.editor.entity_holding(id);
            if (holder >= entities.size() || !rb_is_world_class_s3(entity_value(entities[holder], "classname")))
                return nullptr; // the brushes of other entities are always rebuilt together
            auto &known = brushes_of[holder];
            if (known.empty())
                for (const auto &b : entities[holder].brushes)
                    known.emplace(b.id, &b);
            const auto found = known.find(id);
            return found == known.end() ? nullptr : found->second;
        };
        auto current = [&](const Brush &b) {
            Shaded out;
            std::string why;
            if (polygons(b, out.polygons, why))
                append_smoothing_faces(b, out.polygons, out.faces);
            return out;
        };
        std::unordered_set<ObjectId> linked(brush_changes.begin(), brush_changes.end());
        std::vector<Shaded> open;
        for (const auto id : brush_changes)
        {
            if (const auto *b = lookup(id))
                if (auto now = current(*b); shades(now))
                    open.push_back(std::move(now));
            // As drawn before the edit. Its old setting is not known here, so it counts as both kinds.
            Shaded drawn;
            g.find_face(id, 0); // brings face_first up to date
            if (const auto first = g.face_first.find(id); first != g.face_first.end())
                for (std::size_t at = first->second; at < g.faces.size() && g.faces[at].brush_id == id; ++at)
                {
                    const auto &points = g.faces[at].points;
                    const auto normal = normalized(cross(points[1] - points[0], points[2] - points[0]));
                    drawn.faces.push_back({id, points, normal, std::nullopt});
                    drawn.faces.push_back({id, points, normal, ~std::uint32_t{}});
                }
            if (!drawn.faces.empty())
                open.push_back(std::move(drawn));
        }
        std::vector<ObjectId> reached;
        while (!open.empty())
        {
            const auto from = std::move(open.back());
            open.pop_back();
            Vec3 low = from.faces.front().points.front(), high = low;
            for (const auto &f : from.faces)
                for (const auto &p : f.points)
                {
                    low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
                    high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
                }
            // Corners weld within float32 rounding of their coordinates (smoothing_linked); so do the bounds.
            double reach = 0;
            for (const auto v : {low.x, low.y, low.z, high.x, high.y, high.z})
                reach = std::max(reach, std::abs(v));
            const double weld = std::max(1e-5, reach * 2 * double(std::numeric_limits<float>::epsilon()));
            const Vec3 pad{weld, weld, weld};
            low = low - pad;
            high = high + pad;
            for (const auto &box : g.object_bounds)
            {
                if (box.minimum.x > high.x || box.minimum.y > high.y || box.minimum.z > high.z ||
                    box.maximum.x < low.x || box.maximum.y < low.y || box.maximum.z < low.z ||
                    linked.contains(box.id) || !g.surface_ids.contains(box.id))
                    continue;
                const auto *b = lookup(box.id);
                if (!b)
                    continue;
                auto next = current(*b);
                if (!shades(next) || !smoothing_linked(from.faces, next.faces))
                    continue;
                linked.insert(box.id);
                reached.push_back(box.id);
                open.push_back(std::move(next));
            }
        }
        brush_changes.insert(brush_changes.end(), reached.begin(), reached.end());
        unique(brush_changes);
    }
    for (const auto b : brush_changes)
    {
        tomb.push_back(b);
        const auto holder = s.editor.entity_holding(b);
        if (holder >= entities.size())
            continue; // removed: collapsed only
        const auto &owner = entities[holder];
        reach(owner.id, &owner);
        if (rb_is_world_class_s3(entity_value(owner, "classname")))
            world_brushes[holder].push_back(b);
        else
            whole.push_back(holder);
    }
    for (const auto id : idv)
    {
        if (const auto *now = find(id))
        {
            const auto &cls = entity_value(*now, "classname");
            if (rb_is_world_class_s3(cls))
            {
                if (std::binary_search(property_changes.begin(), property_changes.end(), id))
                    return skip("world entity properties");
                continue; // its changed brushes are spliced above
            }
            reach(id, now);
            if (!now->brushes.empty() || rb_class_is_s3("local_light", cls) || entity_previews::light(cls) ||
                entity_previews::wind(cls) || entity_previews::beam(cls))
            {
                whole.push_back(std::size_t(now - entities.data()));
                continue;
            }
        }
        else
            reach(id, nullptr);
        Plan p;
        p.id = id;
        bool other = false;
        unsigned props = 0, bounds = 0;
        for_geometry_id(g, id, [&](const Geometry::IdSlot &slot) {
            if (slot.kind == IdProp)
            {
                p.old_prop = slot.index;
                ++props;
            }
            else if (slot.kind == IdBounds)
            {
                p.old_bounds = slot.index;
                ++bounds;
            }
            else if (!((slot.kind == IdLine && !g.line_objects[slot.index].count) ||
                       (slot.kind == IdSolid && !g.solid_objects[slot.index].count)))
                other = true; // empty ranges (the instanced-prop line record) carry no geometry
        });
        if (props > 1 || bounds > 1 || (props && !bounds))
            return skip("object with several instances");
        if (other || !props)
        {
            if (other || bounds)
                tomb.push_back(id); // marker or other drawn geometry: collapsed (bounds with it)
            p.old_bounds = SIZE_MAX;
        }
        if (g.deferred_models.contains(id))
            return skip("budget-deferred prop");
        // An auto-sky member: spliced like any prop, then the sky is recomputed (membership may change).
        sky_camera_changed = sky_camera_changed || g.sky_props.contains(id);
        p.entity = find(id);
        if (p.entity)
        {
            const auto &e = *p.entity;
            p.order = std::uint32_t(p.entity - entities.data());
            const auto &cls = entity_value(e, "classname");
            const auto &own = entity_value(e, "model");
            const auto &name = own.empty() ? class_names.emplace_back(placement::class_model(
                                                 cls, entity_value(e, "aisettings")))
                                           : own;
            p.name = &name;
            // A point entity drawn as a marker is rebuilt by the splice build (its old prop, if any, is removed here).
            auto marker = [&] {
                whole.push_back(p.order);
                p.next = Next::None;
            };
            if (entity_filtered(s, e, cls, hidden_prefixes))
                p.next = Next::Filtered;
            else if (name.empty())
            {
                if (!s.hide_point_markers || selected(s, id))
                    marker();
                else
                    p.next = Next::Filtered;
            }
            else
            {
                auto [found, fresh] = lookups.try_emplace(name);
                if (fresh)
                    found->second = lookup_model(name);
                const auto &variant = prop_body_lookup(e, name, found->second, body_variants, g);
                p.model = &variant;
                if (!variant.model)
                {
                    if (!variant.pending || selected(s, id))
                        marker();
                    else
                        p.next = Next::Pending;
                }
                else if (!variant.valid || parse_prop_transform(e, p.transform) ||
                         prop_preview_lod(*variant.model) == UINT_MAX)
                    marker();
                else
                    p.next = Next::Prop;
            }
        }
        // In place: same model slot, same lighting kind.
        if (p.next == Next::Prop && p.old_prop != SIZE_MAX && p.old_bounds != SIZE_MAX)
        {
            const auto &old = g.props[p.old_prop];
            const auto &model = p.model->model;
            if (old.model < g.prop_models.size() && g.prop_models[old.model] &&
                g.prop_model_names[old.model] == *p.name && prop_body_slot_matches(g, *p.entity, *p.name, *model, old.model))
            {
                prop_instance_geometry(*g.prop_models[old.model], p.transform, p.prop);
                p.prop.id = p.id;
                p.prop.model = old.model;
                p.prop.selected = old.selected;
                p.prop.screen = old.screen;
                p.prop.lighting = old.lighting;
                p.lit = prop_probe_compute(g, *p.entity, p.transform.origin, p.prop, p.record, p.key);
                p.in_place = p.lit == (old.lighting != 0) && (!p.lit || old.lighting < g.prop_lighting.size());
                if (p.in_place)
                    map_portal_prop(g, p.prop);
            }
        }
        plans.push_back(std::move(p));
    }
    // Splice set: the objects rebuilt whole (their entity id and every brush), the changed brushes and terrains. Their
    // old geometry slots are taken before anything is written.
    unique(whole);
    for (const auto at : whole)
    {
        tomb.push_back(entities[at].id);
        for (const auto &b : entities[at].brushes)
            tomb.push_back(b.id);
    }
    tomb.insert(tomb.end(), terrain_changes.begin(), terrain_changes.end());
    unique(tomb);
    std::vector<Geometry::IdSlot> tomb_slots;
    {
        std::unordered_set<ObjectId> planned;
        for (const auto &p : plans)
            planned.insert(p.id);
        bool prop = false;
        for (const auto id : tomb)
            for_geometry_id(g, id, [&](const Geometry::IdSlot &slot) {
                if (slot.kind != IdProp)
                    tomb_slots.push_back(slot);
                else if (!planned.contains(id))
                    prop = true;
            });
        if (prop)
            return skip("instanced prop of a rebuilt object");
    }
    // The build of only the rebuilt objects: a partial document (world-class entities keep only their changed brushes)
    // through the same build_scene, with the displayed geometry's probes and the full document's import flags.
    const auto splice_start = std::chrono::steady_clock::now();
    phase.emplace(StallTimer{"incremental-edit:mini-build"});
    std::unique_ptr<BuildJob> part;
    {
        const auto &doc = s.editor.document();
        Document mini;
        std::vector<std::size_t> order = whole;
        for (auto &[at, ids] : world_brushes)
        {
            std::sort(ids.begin(), ids.end());
            if (!std::binary_search(whole.begin(), whole.end(), at))
                order.push_back(at);
        }
        std::sort(order.begin(), order.end());
        for (const auto at : order)
        {
            const auto &e = entities[at];
            if (std::binary_search(whole.begin(), whole.end(), at))
            {
                mini.entities.push_back(e);
                continue;
            }
            const auto &ids = world_brushes[at];
            Entity copy;
            copy.id = e.id;
            copy.properties = e.properties;
            for (const auto &b : e.brushes)
                if (std::binary_search(ids.begin(), ids.end(), b.id))
                    copy.brushes.push_back(b);
            mini.entities.push_back(std::move(copy));
        }
        if (!terrain_changes.empty())
            for (const auto &terrain : doc.terrains)
                if (std::binary_search(terrain_changes.begin(), terrain_changes.end(), terrain.id))
                    mini.terrains.push_back(terrain);
        if (!mini.entities.empty() || !mini.terrains.empty() || relational_kinds)
        {
            part = std::make_unique<BuildJob>();
            auto &j = *part;
            copy_build_settings(s, j);
            j.splice_document = &doc;
            j.splice_relational = relational_kinds;
            j.world_cache_pending = false;
            j.selection.insert(j.selection_list.begin(), j.selection_list.end());
            if (!mini.terrains.empty())
            {
                j.splice_recovered_import = is_recovered_import(doc);
                j.splice_vertex_tint = import_vertex_tint(doc);
            }
            j.editor = {std::make_shared<const Document>(std::move(mini)), revision, s.editor.load_generation(), false};
            j.splice_base = &g;
            j.owner = std::make_unique<Geometry>();
            // LOD plans of the edited terrains are stale; the others stay cached.
            for (const auto id : terrain_changes)
                if (auto it = s.terrain_lod_cache.find(id); it != s.terrain_lod_cache.end())
                {
                    s.terrain_lod_cache_bytes -= std::min(s.terrain_lod_cache_bytes, it->second.plan.triangles.capacity() *
                                                                                          sizeof(TerrainTriangle));
                    s.terrain_lod_cache.erase(it);
                }
            j.terrain_lod_cache_bytes = s.terrain_lod_cache_bytes;
            auto &m = *j.owner;
            std::swap(m.requested_materials, g.requested_materials);
            std::swap(m.material_guids, g.material_guids);
            bool failed = false;
            try
            {
                build_scene(j, m);
            }
            catch (...)
            {
                failed = true;
            }
            std::swap(m.requested_materials, g.requested_materials);
            std::swap(m.material_guids, g.material_guids);
            if (failed)
                return skip("splice build");
            // Instanced props and pending models of the rebuilt objects are taken below. Budget-deferred models and
            // per-LOD model draws exist only in wire mode, where the splice is off (s.wire refuses above).
            if (!m.deferred_models.empty() || !m.model_lods.empty() || m.scene_line_vertices != m.lines.size() ||
                std::any_of(m.material_ranges.begin(), m.material_ranges.end(),
                            [](const MaterialRange &r) { return r.lod_code != UINT_MAX; }))
                return skip("rebuilt object draws per-LOD models");
            for (const auto &pr : m.props)
            {
                const auto *e = find(pr.id);
                PropTransform t;
                if (!e || pr.model >= m.prop_models.size() || !m.prop_models[pr.model] || parse_prop_transform(*e, t))
                    return skip("rebuilt object's prop");
            }
        }
    }
    // Validated: commit.
    std::vector<Geometry::IdSlot> index_erase, index_add;
    std::vector<std::uint32_t> moved;
    std::vector<std::size_t> bounds_remove;
    std::size_t updated = 0, removed = 0, appended = 0, pending = 0;
    std::unordered_set<std::uint32_t> vacated; // lighting classes whose representative left
    bool sky_hit = false;
    const Vec3 sky_origin = s.auto_sky_active ? s.auto_sky_camera.origin : s.auto_sky_probe_origin;
    const bool sky_check = s.auto_sky_generation != ~std::uint64_t{0} && (s.auto_sky_active || s.auto_sky_probe_valid);
    g.prop_hash.valid = false;
    phase.emplace(StallTimer{"incremental-edit:tombstones"});
    // Splice, old geometry: collapsed in place (degenerate, unselected, id 0), so no other object's offsets move.
    std::vector<std::pair<std::size_t, std::size_t>> dirty_solid, dirty_lines;
    bool collapsed_selected = false;
    if (!tomb.empty())
    {
        auto collapse = [&](auto &vertices, SolidObjectRange &range,
                            std::vector<std::pair<std::size_t, std::size_t>> &dirty) {
            if (range.count)
            {
                auto first = vertices[range.first];
                first.selected = 0;
                for (auto i = range.first; i < range.first + range.count; ++i)
                {
                    collapsed_selected = collapsed_selected || vertices[i].selected != 0;
                    vertices[i] = first;
                }
                dirty.push_back({range.first, range.count});
                g.splice_dead += range.count;
            }
            range.count = 0;
            range.id = 0;
        };
        std::vector<std::size_t> light_remove;
        for (const auto &slot : tomb_slots)
            switch (slot.kind)
            {
            case IdBounds:
                bounds_remove.push_back(slot.index);
                break;
            case IdSolid:
                index_erase.push_back(slot);
                collapse(g.solid, g.solid_objects[slot.index], dirty_solid);
                break;
            case IdLine:
                index_erase.push_back(slot);
                collapse(g.lines, g.line_objects[slot.index], dirty_lines);
                break;
            case IdTerrain: {
                index_erase.push_back(slot);
                auto &range = g.terrain_ranges[slot.index];
                range.id = 0;
                range.count = 0;
                range.selected = false;
                std::vector<std::uint32_t>().swap(range.source_vertices);
                break;
            }
            case IdLight:
                light_remove.push_back(slot.index);
                break;
            case IdTriangle: {
                index_erase.push_back(slot);
                auto &run = g.triangle_objects[slot.index];
                for (auto i = run.first; i < run.first + run.count; ++i)
                {
                    auto &triangle = g.triangles[i];
                    triangle.b = triangle.c = triangle.a;
                    triangle.id = 0;
                }
                run.count = 0;
                run.id = 0;
                break;
            }
            default:
                break;
            }
        // Lights keep their order (stable removal); the id index follows every moved entry.
        if (!light_remove.empty())
        {
            std::sort(light_remove.begin(), light_remove.end());
            std::size_t write = light_remove.front(), k = 0;
            for (auto read = light_remove.front(); read < g.lights.size(); ++read)
            {
                if (k < light_remove.size() && light_remove[k] == read)
                {
                    index_erase.push_back({g.lights[read].id, read, IdLight});
                    while (k < light_remove.size() && light_remove[k] == read)
                        ++k;
                    continue;
                }
                if (write != read)
                {
                    index_erase.push_back({g.lights[read].id, read, IdLight});
                    index_add.push_back({g.lights[read].id, write, IdLight});
                    g.lights[write] = std::move(g.lights[read]);
                }
                ++write;
            }
            g.lights.resize(write);
        }
        for (const auto id : tomb)
            g.invalid_light_ids.erase(id);
        g.invalid_lights = g.invalid_light_ids.size();
        const std::unordered_set<ObjectId> dead(tomb.begin(), tomb.end());
        g.find_face(0, 0); // the brush -> first face map, current for the faces below
        for (const auto id : tomb)
        {
            if (const auto it = g.face_first.find(id); it != g.face_first.end())
            {
                for (auto i = std::size_t(it->second); i < g.faces.size() && g.faces[i].brush_id == id; ++i)
                {
                    g.faces[i].brush_id = 0;
                    std::vector<Vec3>().swap(g.faces[i].points);
                }
                g.face_first.erase(it);
            }
            g.surface_ids.erase(id);
            g.filtered.erase(id);
            g.lod_terrains.erase(id);
        }
        std::erase_if(g.marker_labels, [&](const Geometry::MarkerLabel &label) { return dead.contains(label.id); });
        if (std::erase_if(g.volume_fills, [&](const Geometry::VolumeFill &fill) { return dead.contains(fill.id); }))
            g.volume_fills_changed();
    }
    for (auto &p : plans)
    {
        if (p.old_prop != SIZE_MAX && sky_check && auto_sky_member(g.props[p.old_prop], sky_origin))
            sky_hit = true;
        if (p.in_place)
        {
            // Records keep their slots; a record moves between lighting classes with the build's representative rule
            // (earliest document order among the class members).
            auto &prop = g.props[p.old_prop];
            prop_pick_touched(g, p.old_prop);
            prop = p.prop;
            if (p.lit)
            {
                const auto index = prop.lighting;
                g.prop_lighting[index] = p.record;
                const auto previous = g.prop_lighting_group[index];
                const auto [it, fresh] =
                    g.prop_lighting_group_index.emplace(p.key, std::uint32_t(g.prop_lighting_rep.size()));
                if (fresh)
                {
                    g.prop_lighting_rep.push_back(index);
                    g.prop_lighting_rep_order.push_back(p.order);
                }
                else if (p.order < g.prop_lighting_rep_order[it->second] ||
                         g.prop_lighting_group[g.prop_lighting_rep[it->second]] != it->second)
                {
                    g.prop_lighting_rep[it->second] = index;
                    g.prop_lighting_rep_order[it->second] = p.order;
                }
                g.prop_lighting_group[index] = it->second;
                if (previous != it->second && g.prop_lighting_rep[previous] == index)
                    vacated.insert(previous);
            }
            auto &bounds = g.object_bounds[p.old_bounds];
            const auto corners = prop_corners(prop);
            bounds.minimum = bounds.maximum = corners[0];
            for (auto c : corners)
            {
                bounds.minimum = {std::min(bounds.minimum.x, c.x), std::min(bounds.minimum.y, c.y),
                                  std::min(bounds.minimum.z, c.z)};
                bounds.maximum = {std::max(bounds.maximum.x, c.x), std::max(bounds.maximum.y, c.y),
                                  std::max(bounds.maximum.z, c.z)};
            }
            moved.push_back(std::uint32_t(p.old_prop));
            if (sky_check && auto_sky_member(prop, sky_origin))
                sky_hit = true;
            ++updated;
            continue;
        }
        if (p.old_prop != SIZE_MAX)
        {
            // Tombstone: degenerate rows draw nothing, a zero sphere is never picked or culled in, id 0 is no object.
            // Its lighting record stays (other members of its class may use it as representative).
            auto &prop = g.props[p.old_prop];
            prop.rows = {};
            prop.sphere[3] = 0;
            prop.scale_squared = 0;
            prop.gather_inv = 0;
            prop.id = 0;
            prop.selected = false;
            moved.push_back(std::uint32_t(p.old_prop));
            index_erase.push_back({p.id, p.old_prop, IdProp});
            if (g.model_instances)
                --g.model_instances;
            ++removed;
        }
        if (p.old_bounds != SIZE_MAX)
            bounds_remove.push_back(p.old_bounds);
        g.filtered.erase(p.id);
        if (p.next == Next::Filtered)
            g.filtered.insert(p.id);
        else if (p.next == Next::Pending)
        {
            auto &queue = g.pending_props[*p.name];
            if (queue.empty() && std::none_of(g.pending_order.begin(), g.pending_order.end(),
                                              [&](const auto &item) { return item.name == *p.name; }))
                g.pending_order.push_back({*p.name, false});
            queue.push_back(p.order);
            ++g.model_pending;
            asset_warn(g, *p.name, "loading the model");
            g.filtered.insert(p.id); // build_scene: no marker while loading unless selected (refused above)
            ++pending;
        }
    }
    if (!vacated.empty())
    {
        std::unordered_map<ObjectId, std::uint32_t> members; // remaining members of vacated classes: entity -> record
        for (const auto &prop : g.props)
            if (prop.id && prop.lighting && prop.lighting < g.prop_lighting_group.size() &&
                vacated.contains(g.prop_lighting_group[prop.lighting]))
                members.emplace(prop.id, prop.lighting);
        if (!members.empty())
            for (std::size_t i = 0; i < entities.size(); ++i)
                if (const auto m = members.find(entities[i].id); m != members.end())
                {
                    const auto c = g.prop_lighting_group[m->second];
                    if (g.prop_lighting_group[g.prop_lighting_rep[c]] != c ||
                        std::uint32_t(i) < g.prop_lighting_rep_order[c])
                    {
                        g.prop_lighting_rep[c] = m->second;
                        g.prop_lighting_rep_order[c] = std::uint32_t(i);
                    }
                }
    }
    // Bounds removal: swap with the last entry (order carries no meaning); the id index follows every move.
    if (!bounds_remove.empty())
    {
        std::sort(bounds_remove.begin(), bounds_remove.end(), std::greater<>());
        bounds_remove.erase(std::unique(bounds_remove.begin(), bounds_remove.end()), bounds_remove.end());
        std::unordered_map<std::size_t, std::size_t> origin; // current position -> original position of a moved entry
        for (const auto r : bounds_remove)
        {
            index_erase.push_back({g.object_bounds[r].id, r, IdBounds});
            const auto last = g.object_bounds.size() - 1;
            if (r != last)
            {
                g.object_bounds[r] = g.object_bounds[last];
                const auto o = origin.find(last);
                const auto from = o != origin.end() ? o->second : last;
                if (o != origin.end())
                    origin.erase(o);
                origin[r] = from;
            }
            g.object_bounds.pop_back();
        }
        for (const auto &[now, from] : origin)
            if (now < g.object_bounds.size())
            {
                index_erase.push_back({g.object_bounds[now].id, from, IdBounds});
                index_add.push_back({g.object_bounds[now].id, now, IdBounds});
            }
    }
    // Relational overlay kinds the splice build reran: their old lines collapse like a tombstoned object's.
    for (unsigned k = 0; k < RelationalKinds; ++k)
        if (relational_kinds >> k & 1)
        {
            auto &r = g.relational[k];
            if (r.count)
            {
                auto first = g.lines[r.first];
                first.selected = 0;
                for (auto i = r.first; i < r.first + r.count; ++i)
                {
                    collapsed_selected = collapsed_selected || g.lines[i].selected != 0;
                    g.lines[i] = first;
                }
                dirty_lines.push_back({r.first, r.count});
                g.splice_dead += r.count;
            }
            r.count = 0;
        }
    if (relational_kinds >> RelationalPairs & 1)
        std::erase_if(g.asset_warnings, [](const std::string &w) { return w.starts_with("Zipline: "); });
    // Appends: the streamed-append path (model slot, probe record, portal, statistics), then bounds.
    phase.emplace(StallTimer{"incremental-edit:prop-appends"});
    const auto props_before = g.props.size();
    {
        std::size_t model_triangles = g.model_triangles;
        for (auto &p : plans)
        {
            if (p.in_place || p.next != Next::Prop)
                continue;
            if (!append_prop_instance(s, g, *p.entity, *p.name, p.model->model, p.transform, model_triangles))
                continue; // refused above (no preview LOD); unreachable
            auto &prop = g.props.back();
            prop.selected = applied_flag(p.id);
            const auto corners = prop_corners(prop);
            MoveSnapBounds bounds{prop.id, corners[0], corners[0]};
            for (auto c : corners)
            {
                bounds.minimum = {std::min(bounds.minimum.x, c.x), std::min(bounds.minimum.y, c.y),
                                  std::min(bounds.minimum.z, c.z)};
                bounds.maximum = {std::max(bounds.maximum.x, c.x), std::max(bounds.maximum.y, c.y),
                                  std::max(bounds.maximum.z, c.z)};
            }
            index_add.push_back({p.id, g.props.size() - 1, IdProp});
            index_add.push_back({p.id, g.object_bounds.size(), IdBounds});
            g.object_bounds.push_back(bounds);
            if (sky_check && auto_sky_member(prop, sky_origin))
                sky_hit = true;
            ++appended;
        }
        // Instanced props and pending models the splice build made (its rebuilt objects' own models).
        if (part)
        {
            const auto &m = *part->owner;
            for (const auto &pr : m.props)
            {
                const auto *e = find(pr.id);
                PropTransform t;
                parse_prop_transform(*e, t); // validated above
                if (!append_prop_instance(s, g, *e, m.prop_model_names[pr.model], m.prop_models[pr.model], t,
                                          model_triangles))
                    continue;
                auto &prop = g.props.back();
                prop.selected = applied_flag(pr.id);
                index_add.push_back({pr.id, g.props.size() - 1, IdProp}); // bounds come with the build's object bounds
                if (sky_check && auto_sky_member(prop, sky_origin))
                    sky_hit = true;
                ++appended;
            }
            const auto &mini_entities = part->editor.snapshot->entities;
            for (const auto &[name, queue] : m.pending_props)
            {
                auto &into = g.pending_props[name];
                for (const auto at : queue)
                    if (const auto *e = at < mini_entities.size() ? find(mini_entities[at].id) : nullptr)
                    {
                        into.push_back(std::uint32_t(e - entities.data()));
                        ++pending;
                    }
                if (into.empty())
                    g.pending_props.erase(name);
            }
            for (const auto &item : m.pending_order)
                if (g.pending_props.contains(item.name) &&
                    std::none_of(g.pending_order.begin(), g.pending_order.end(),
                                 [&](const auto &have) { return have.name == item.name; }))
                    g.pending_order.push_back(item);
            g.model_pending += m.model_pending;
        }
    }
    // Splice, new geometry: the rebuilt objects written into the spare streams (grown when exhausted), every offset
    // rebased, then render chunks for only those ranges.
    phase.emplace(StallTimer{"incremental-edit:spare-append"});
    bool grown = false;
    const auto material_from = g.material_ranges.size(), chunk_from = g.splice_chunks.size();
    std::size_t line_from = 0, line_count = 0;
    if (part)
    {
        auto &m = *part->owner;
        if (m.solid.size() > g.solid_spare)
        {
            const auto add = splice_spare(g.solid.size(), m.solid.size() - g.solid_spare);
            g.solid.resize(g.solid.size() + add);
            g.solid_spare += add;
            grown = true;
        }
        const auto so = g.solid.size() - g.solid_spare;
        std::copy(m.solid.begin(), m.solid.end(), g.solid.data() + so);
        g.solid_spare -= m.solid.size();
        if (!m.solid.empty())
            dirty_solid.push_back({so, m.solid.size()});
        if (m.lines.size() > g.line_spare)
        {
            const auto add = splice_spare(g.scene_line_vertices, m.lines.size() - g.line_spare);
            g.lines.insert(g.lines.begin() + std::ptrdiff_t(g.scene_line_vertices), add, Vertex{});
            g.scene_line_vertices += add;
            g.line_spare += add;
            grown = true;
        }
        const auto lo = g.scene_line_vertices - g.line_spare;
        std::copy(m.lines.begin(), m.lines.end(), g.lines.begin() + std::ptrdiff_t(lo));
        g.line_spare -= m.lines.size();
        if (!m.lines.empty())
            dirty_lines.push_back({lo, m.lines.size()});
        line_from = lo;
        line_count = m.lines.size();
        for (unsigned k = 0; k < RelationalKinds; ++k)
            if (relational_kinds >> k & 1)
            {
                auto &from = m.relational[k];
                auto &r = g.relational[k];
                r.first = from.first + lo;
                r.count = from.count;
                r.ids = std::move(from.ids);
                r.names = std::move(from.names);
                r.failed = from.failed;
                r.failed_global = from.failed_global;
                r.link_guids = std::move(from.link_guids);
                r.link_definitions = std::move(from.link_definitions);
            }
        const auto to = g.triangles.size();
        g.triangles.insert(g.triangles.end(), m.triangles.begin(), m.triangles.end());
        for (auto range : m.material_ranges)
        {
            range.first += so;
            g.material_ranges.push_back(std::move(range));
        }
        auto rebase = [&](std::vector<SolidObjectRange> &into, const std::vector<SolidObjectRange> &from,
                          std::size_t offset, std::uint8_t kind) {
            for (auto range : from)
            {
                range.first += offset;
                index_add.push_back({range.id, into.size(), kind});
                into.push_back(range);
            }
        };
        rebase(g.solid_objects, m.solid_objects, so, IdSolid);
        rebase(g.line_objects, m.line_objects, lo, IdLine);
        rebase(g.triangle_objects, m.triangle_objects, to, IdTriangle);
        for (auto &range : m.terrain_ranges)
        {
            range.first += to;
            range.solid_first += so;
            index_add.push_back({range.id, g.terrain_ranges.size(), IdTerrain});
            g.terrain_ranges.push_back(std::move(range));
        }
        for (const auto &bounds : m.object_bounds)
        {
            index_add.push_back({bounds.id, g.object_bounds.size(), IdBounds});
            g.object_bounds.push_back(bounds);
        }
        g.invalid_light_ids.insert(m.invalid_light_ids.begin(), m.invalid_light_ids.end());
        g.invalid_lights = g.invalid_light_ids.size();
        for (auto &light : m.lights)
        {
            index_add.push_back({light.id, g.lights.size(), IdLight});
            g.lights.push_back(std::move(light));
        }
        const bool face_map = g.face_first_count == g.faces.size();
        for (auto &face : m.faces)
        {
            if (face_map)
                g.face_first.try_emplace(face.brush_id, std::uint32_t(g.faces.size()));
            g.faces.push_back(std::move(face));
        }
        if (face_map)
            g.face_first_count = g.faces.size();
        for (auto &label : m.marker_labels)
            g.marker_labels.push_back(std::move(label));
        if (!m.volume_fills.empty())
        {
            std::move(m.volume_fills.begin(), m.volume_fills.end(), std::back_inserter(g.volume_fills));
            g.volume_fills_changed();
        }
        g.surface_ids.insert(m.surface_ids.begin(), m.surface_ids.end());
        g.filtered.insert(m.filtered.begin(), m.filtered.end());
        g.lod_terrains.insert(m.lod_terrains.begin(), m.lod_terrains.end());
        for (auto &warning : m.asset_warnings)
            if (std::find(g.asset_warnings.begin(), g.asset_warnings.end(), warning) == g.asset_warnings.end())
                g.asset_warnings.push_back(std::move(warning));
        auto marker_span = [](std::vector<std::pair<std::size_t, std::size_t>> &spans, std::size_t first,
                              std::size_t count) {
            if (!count)
                return;
            const std::pair<std::size_t, std::size_t> span{first, count};
            spans.insert(std::upper_bound(spans.begin(), spans.end(), span), span);
        };
        marker_span(g.marker_solid_spliced, m.marker_solid.first + so, m.marker_solid.second);
        marker_span(g.marker_lines_spliced, m.marker_lines.first + lo, m.marker_lines.second);
        s.terrain_lod_cache_bytes = part->terrain_lod_cache_bytes;
        for (auto &[id, entry] : part->terrain_lod_cache)
            s.terrain_lod_cache.insert_or_assign(id, std::move(entry));
        if (s.terrain_lod_revision == base)
            s.terrain_lod_revision = revision;
    }
    if (!(relational_kinds >> RelationalPairs & 1)) // a rerun replaced the gate with the full document's
    {
        auto &pairs = g.relational[RelationalPairs];
        for (const auto &[n, d] : link_delta)
            if (d)
            {
                const auto total = std::int64_t(pairs.link_definitions[n]) + d;
                if (total > 0)
                    pairs.link_definitions[n] = std::uint32_t(total);
                else
                    pairs.link_definitions.erase(n);
            }
        for (auto &[id, defined] : link_current)
            if (defined.empty())
                pairs.link_guids.erase(id);
            else
                pairs.link_guids.insert_or_assign(id, std::move(defined));
    }
    if (corrections_changed)
        collect_corrections(s.editor.document(), g);
    if (effects_changed)
        collect_effects(s, g);
    phase.emplace(StallTimer{"incremental-edit:id-index"});
    id_index_splice(g, std::move(index_erase), std::move(index_add));
    phase.emplace(StallTimer{"incremental-edit:chunks"});
    if (applied_current)
        g.selection_applied_sizes = geometry_id_sizes(g);
    // Canvas chains: in-place slots through prop_transform_serial (prop_serial kept: model bindings, auto sky and the
    // prop grid stay valid), appended ones through prop_append_from_serial. Both in one step simply re-cull fully.
    g.portal_data.reset();
    const bool vertices = !dirty_solid.empty() || !dirty_lines.empty() || grown;
    if (vertices)
    {
        if (material_from < g.material_ranges.size() || line_count)
        {
            PortalChunks unmapped;
            const RenderChunkTail tail{material_from, line_from, line_from + line_count};
            compute_render_chunks(g, g.splice_chunks, g.splice_chunk_materials, unmapped, &tail);
        }
        ++g.splice_serial;
        if (g.solid_tangents_serial == g.vertex_serial && g.solid_tangents.size() == g.solid.size())
            for (const auto &[first, count] : dirty_solid)
            {
                const auto tangents = map::native_vertex_tangents(
                    reinterpret_cast<const float *>(g.solid.data() + first), sizeof(Vertex) / sizeof(float), count);
                std::copy(tangents.begin(), tangents.end(), g.solid_tangents.begin() + std::ptrdiff_t(first));
            }
        else
            g.solid_tangents_serial = 0;
        if (grown)
        {
            // Stream sizes changed: full upload, chunks and block hashes recomputed.
            g.vertex_block_hashes_serial = 0;
            g.pre_chunks_serial = 0;
        }
        else
        {
            if (g.pre_chunks_serial == g.vertex_serial)
            {
                if (collapsed_selected)
                    g.pre_chunks_serial = 0; // chunk selected flags of the collapsed ranges are stale
                else
                {
                    g.pre_chunks.insert(g.pre_chunks.end(), g.splice_chunks.begin() + std::ptrdiff_t(chunk_from),
                                        g.splice_chunks.end());
                    g.pre_chunk_materials.insert(g.pre_chunk_materials.end(),
                                                 g.splice_chunk_materials.begin() + std::ptrdiff_t(chunk_from),
                                                 g.splice_chunk_materials.end());
                }
            }
            for (const auto &[first, count] : dirty_solid)
            {
                s.selection_dirty.push_back({first, count});
                refresh_geometry_block_hashes(g, first, count);
            }
            for (const auto &[first, count] : dirty_lines)
            {
                s.selection_dirty.push_back({g.solid.size() + first, count});
                refresh_geometry_block_hashes(g, g.solid.size() + first, count);
            }
        }
        // History deltas taken against this geometry's bytes no longer apply (it was rewritten in place).
        for (auto it = s.geometry_deltas.begin(); it != s.geometry_deltas.end();)
            if (it->base_vertex_serial == g.vertex_serial)
            {
                s.geometry_delta_bytes -= std::min(s.geometry_delta_bytes, it->bytes);
                it = s.geometry_deltas.erase(it);
            }
            else
                ++it;
    }
    phase.emplace(StallTimer{"incremental-edit:serials"});
    if (!moved.empty())
    {
        g.prop_transform_from = g.prop_transform_serial;
        g.prop_transform_serial = next_prop_serial();
        g.prop_moved = std::move(moved);
        if (g.prop_grid.serial == g.prop_serial)
            g.prop_grid = PropGridData{}; /* a not-yet-consumed precomputed grid would miss the new spheres */
    }
    if (g.props.size() > props_before)
    {
        if (!g.prop_append_base)
        {
            g.prop_append_base = g.prop_serial;
            g.prop_append_base_count = props_before;
        }
        g.prop_append_from_serial = g.prop_serial;
        g.prop_append_from_count = props_before;
        const auto old_prop_serial = g.prop_serial;
        g.prop_serial = next_prop_serial();
        prop_hashes_appended(g, old_prop_serial);
    }
    if (sky_hit || sky_changed || sky_camera_changed || (s.auto_sky_generation != ~std::uint64_t{0} && s.auto_sky_pending.computed &&
                    s.auto_sky_pending_serial == g.prop_serial))
    {
        s.auto_sky_generation = ~std::uint64_t{0};
        s.auto_sky_pending = {};
        s.auto_sky_pending_serial = 0;
        rsr::load_trace("editor: incremental auto-sky refresh");
    }
    s.geometry_key = wanted;
    s.rendered_revision = revision;
    s.rebuild = false;
    // No world vertex changed: the new generation (reflections key on it) needs no upload when the last one is current
    // (an upload would also force a full synchronous prop re-cull); props reach the canvas through their serials.
    // Spliced vertices go up as a partial upload of the dirty ranges (plus the new chunks) unless a stream grew.
    {
        const bool current = s.uploaded_geometry_generation == s.geometry_generation,
                   partial = current || s.partial_generation == s.geometry_generation;
        ++s.geometry_generation;
        if (!vertices && current)
            s.uploaded_geometry_generation = s.geometry_generation;
        else if (partial && !grown)
            s.partial_generation = s.geometry_generation;
    }
    terrain_lod_statistics(s);
    g.splice_grown = g.splice_grown || grown;
    const auto picked = std::min(g.pick_indices.size(), g.triangles.size()); // the rest is picked linearly
    if (g.splice_grown ||
        g.splice_dead > splice_spare(g.solid.size() - g.solid_spare + g.scene_line_vertices - g.line_spare) ||
        g.triangles.size() - picked > splice_spare(picked))
        s.compact_pending = true;
    s.incremental_installed = true;
    phase.reset();
    // Selection flags and bounds: spliced slots carry the applied selection; the editor's current one is applied as a
    // difference (index lookups).
    selection_changed(s);
    rsr::load_trace("editor: incremental edit " + std::to_string(plans.size()) + " objects (" +
                    std::to_string(updated) + " updated, " + std::to_string(removed) + " removed, " +
                    std::to_string(appended) + " appended, " + std::to_string(pending) + " pending), spliced " +
                    std::to_string(tomb.size()) + " ids" + (grown ? " (spare grown)" : "") +
                    (relational_kinds ? ", relational overlays " + std::to_string(relational_kinds) : std::string()) +
                    " in " +
                    std::to_string(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                                             splice_start)
                                       .count()) +
                    " ms");
    return true;
}
void update_build(State &s)
{
    s.incremental_installed = false;
    poll_build(s);
    // A running build keeps its snapshot; prop-transform edits made meanwhile still show at once (the installed
    // result is caught up through the journal), anything else waits for the next build.
    if (!s.rebuild || s.build_job)
    {
        if (s.rebuild && s.build_job)
            apply_incremental_edit(s);
        // Splice garbage compaction: a background full build of the current state while nothing is being dragged,
        // stroked or painted; edits made meanwhile are caught up through the journal when it installs.
        else if (s.compact_pending && !s.build_job && s.geometry_key && s.drag_axis < 0 && !s.authoring_drag &&
                 !s.terrain_stroke && !s.live_paint_transaction)
            launch_build(s);
        apply_pending_focus(s);
        return;
    }
    if (apply_incremental_edit(s))
    {
        apply_pending_focus(s);
        return;
    }
    static const bool force_sync = rsr::env_setting("RSR_EDITOR_SYNC_BUILD") != nullptr;
    // The first build of a large document (map import/open) also runs on the worker so the UI never blocks on it;
    // the viewport shows the "Building viewport" overlay until poll_build installs the result.
    const bool first_large = s.geometry_generation == 0 && s.editor.document().entities.size() >= 512;
    if (force_sync || s.build_async_failed || (s.last_build_seconds < .04 && !first_large && !s.world_cache_pending))
    {
        // A failed build ends the request: retrying the same input every frame never finishes (the loading screen and
        // status bar waited on s.rebuild forever). The next edit, asset arrival or setting change requests it again.
        try
        {
            build(s);
            // The synchronous retry after a failed background build succeeded: later builds go back to the
            // worker, so one transient async failure does not make every following build block the UI.
            s.build_async_failed = false;
        }
        catch (const std::exception &e)
        {
            s.rebuild = false;
            s.status = std::string("The 3D view could not be updated: ") + e.what();
            rsr::load_trace("editor: build failed: " + std::string(e.what()));
        }
    }
    else
        launch_build(s);
    apply_pending_focus(s);
}
// Panel edits: request the (background) rebuild and focus the selection once the geometry that contains it is
// installed. entity: fallback camera target when the selection has no geometry bounds.
void rebuild_and_focus(State &s, bool want_focus, ObjectId entity /* = {} */)
{
    update_build(s);
    if (!want_focus)
        return;
    if (s.rebuild || (s.build_job && build_in_flight(s)))
    {
        s.focus_pending = true;
        s.focus_entity = entity;
        return;
    }
    s.focus_pending = false;
    if (s.geometry().selected)
        focus(s);
    else if (const auto *e = entity ? find_entity(s, entity) : nullptr)
        s.camera.eye = e->origin() - s.camera.forward() * 256;
}
// build()'s 16-unit point-entity marker as an instanced prop model (marker colour, no material), so a model that
// fails after build() gets its marker without a full rebuild.
// Instanced marker for props whose model failed after the build; same style (colour, mins/maxs) as build_scene's
// markers.
std::shared_ptr<const ModelPreview> marker_model(const MarkerStyle &style)
{
    static std::mutex lock;
    static std::map<std::array<double, 9>, std::shared_ptr<const ModelPreview>> models;
    const std::array<double, 9> key{style.color.x, style.color.y, style.color.z, style.mins.x, style.mins.y,
                                    style.mins.z,  style.maxs.x,  style.maxs.y,  style.maxs.z};
    std::lock_guard guard(lock);
    if (auto found = models.find(key); found != models.end())
        return found->second;
    auto m = std::make_shared<ModelPreview>();
    m->name = "<marker>";
    auto channel = [](double c) {
        return std::uint32_t(std::lround(std::clamp(c, 0., 1.) * 255));
    };
    const std::uint32_t color =
        0xff000000u | (channel(style.color.z) << 16) | (channel(style.color.y) << 8) | channel(style.color.x);
    const float low[3] = {float(style.mins.x), float(style.mins.y), float(style.mins.z)},
                high[3] = {float(style.maxs.x), float(style.maxs.y), float(style.maxs.z)};
    for (int axis = 0; axis < 3; ++axis)
        for (int sign = -1; sign <= 1; sign += 2)
        {
            const int u = (axis + 1) % 3, v = (axis + 2) % 3;
            const auto first = std::uint32_t(m->vertices.size());
            for (int corner = 0; corner < 4; ++corner)
            {
                PreviewVertex vertex;
                vertex.position[axis] = sign > 0 ? high[axis] : low[axis];
                vertex.position[u] = (corner & 1) ? high[u] : low[u];
                vertex.position[v] = (corner & 2) ? high[v] : low[v];
                vertex.normal[axis] = float(sign);
                vertex.color = color;
                m->vertices.push_back(vertex);
            }
            const std::uint32_t quad[6] = {0, 1, 3, 0, 3, 2};
            for (int k = 0; k < 6; ++k)
                m->indices.push_back(first + (sign > 0 ? quad[k] : quad[5 - k]));
        }
    PreviewSubmesh mesh;
    mesh.vertex_count = std::uint32_t(m->vertices.size());
    mesh.index_count = std::uint32_t(m->indices.size());
    m->submeshes.push_back(mesh);
    m->bounds_min = {low[0], low[1], low[2]};
    m->bounds_max = {high[0], high[1], high[2]};
    return models.emplace(key, std::move(m)).first->second;
}
AppendResult append_arrived_props(State &s, double budget_seconds /* = .025 */)
{
    if (!s.geometry_owner || !s.geometry_key || s.wire)
        return AppendResult::Full;
    const auto wanted = scene_history_key(s);
    if (s.geometry_key->state_id != wanted.state_id || s.geometry_key->render_settings != wanted.render_settings)
        return AppendResult::Full;
    const auto start = std::chrono::steady_clock::now();
    auto expired = [&] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() > budget_seconds;
    };
    auto &g = s.geometry();
    const auto &entities = s.editor.document().entities;
    if (universal_map_packages_pending() || map_assets_progress().indexing)
        return AppendResult::More;
    if (const auto catalog = map_assets_catalog_revision(); catalog != g.catalog_revision)
    {
        g.catalog_revision = catalog;
        // Newly indexed packages may hold a model that failed before; only a full build replaces its marker.
        if (g.models_unavailable)
            return AppendResult::Full;
        // Replay the original camera order when indexing finished after the build.
        for (const auto &item : g.pending_order)
            if (g.pending_props.contains(item.name))
            {
                if (item.sky)
                    map_assets_request_sky_model(item.name);
                else
                    map_assets_request_model(item.name);
            }
        for (const auto &name : g.requested_materials)
            map_assets_request_material(name);
    }
    bool appended = false, marker = false, more = false;
    std::size_t model_triangles = g.model_triangles;
    const auto props_before = g.props.size(), bounds_before = g.object_bounds.size();
    // A current id index and selection bookkeeping stay current through the append (no full re-index or full
    // selection pass on the next edit or click).
    const auto sizes_before = geometry_id_sizes(g);
    const bool index_current = g.id_index_serial == g.vertex_serial && g.id_index_sizes == sizes_before,
               applied_current = g.selection_applied_valid && g.selection_applied_serial == g.vertex_serial &&
                                 g.selection_applied_sizes == sizes_before;
    std::string failed_example;
    // Reserve once for every still-pending instance: geometric growth across ~400k streamed props otherwise keeps
    // old+new vector copies alive per reallocation (transient private-memory spike while the queue drains).
    {
        std::size_t pending_total = 0;
        for (const auto &[pending_name, pending_indices] : g.pending_props)
            pending_total += pending_indices.size();
        const auto want = g.props.size() + pending_total;
        if (want > g.props.capacity())
            g.props.reserve(want);
        if (g.object_bounds.size() + pending_total > g.object_bounds.capacity())
            g.object_bounds.reserve(g.object_bounds.size() + pending_total);
    }
    // A failed model needs a full build only when one of its entities would show a marker (every marker is built;
    // marker_distance is applied per frame).
    auto needs_marker = [&](const Entity &) { return !s.hide_point_markers; };
    MarkerDefaultsCache marker_defaults;
    auto add_marker = [&](const Entity &e, const std::string &failed_model) {
        if (!needs_marker(e))
            return;
        PropTransform at;
        at.origin = e.origin();
        const auto &cls = entity_value(e, "classname");
        const auto style = marker_style(marker_defaults, e, cls, s.effects.marker_size);
        if (style.region)
        {
            marker = true;
            if (failed_example.empty())
                failed_example = failed_model;
            return;
        } /* volume outline: drawn by the full build */
        if (append_prop_instance(s, g, e, "<marker>", marker_model(style), at, model_triangles))
        {
            g.filtered.erase(e.id);
            g.marker_labels.push_back({at.origin + Vec3{0, 0, style.maxs.z}, marker_label_text(e, cls), e.id,
                                       style.typed ? std::optional(style.color) : std::nullopt});
            appended = true;
        }
    };
    std::unordered_map<std::string, ModelLookup> body_variants;
    // Resume a bounded pass. If a model completed behind the cursor, make
    // another pass after this one instead of restarting on every arrival.
    if (!g.pending_cursor)
        g.pending_revision = wanted.asset_geometry_revision;
    bool advanced = false;
    while (g.pending_cursor < g.pending_order.size())
    {
        if (advanced && expired())
        {
            more = true;
            break;
        }
        const auto &item = g.pending_order[g.pending_cursor];
        const auto &name = item.name;
        auto it = g.pending_props.find(name);
        if (it == g.pending_props.end())
        {
            ++g.pending_cursor;
            continue;
        }
        const auto info = lookup_model(name, item.sky);
        if (info.pending)
        {
            ++g.pending_cursor;
            advanced = true;
            continue;
        }
        auto &indices = it->second;
        std::vector<std::uint32_t> waiting; // their motion is still being prepared
        while (!indices.empty())
        {
            if (advanced && expired())
            {
                more = true;
                break;
            }
            advanced = true;
            const auto index = indices.back();
            indices.pop_back();
            if (g.model_pending)
                --g.model_pending;
            if (index >= entities.size())
                continue;
            const auto &e = entities[index];
            if (!info.model)
            {
                g.models_unavailable = true;
                add_marker(e, name);
                continue;
            }
            PropTransform transform;
            const auto &variant = prop_body_lookup(e, name, info, body_variants, g);
            if (variant.pending)
            {
                waiting.push_back(index);
                ++g.model_pending;
                continue;
            }
            if (!variant.valid || parse_prop_transform(e, transform))
            {
                add_marker(e, name);
                continue;
            }
            const auto before = g.props.size();
            if (!append_prop_instance(s, g, e, name, variant.model, transform, model_triangles))
            {
                add_marker(e, name);
                continue;
            }
            g.filtered.erase(e.id);
            appended = true;
            for (auto i = before; i < g.props.size(); ++i)
            {
                const auto corners = prop_corners(g.props[i]);
                MoveSnapBounds bounds{g.props[i].id, corners[0], corners[0]};
                for (auto p : corners)
                {
                    bounds.minimum = {std::min(bounds.minimum.x, p.x), std::min(bounds.minimum.y, p.y),
                                      std::min(bounds.minimum.z, p.z)};
                    bounds.maximum = {std::max(bounds.maximum.x, p.x), std::max(bounds.maximum.y, p.y),
                                      std::max(bounds.maximum.z, p.z)};
                }
                g.object_bounds.push_back(bounds);
            }
        }
        const bool unfinished = !indices.empty();
        indices.insert(indices.begin(), waiting.begin(), waiting.end());
        if (unfinished)
            break;
        if (!indices.empty())
        {
            ++g.pending_cursor;
            continue;
        }
        std::erase(g.asset_warnings, name + ": loading the model");
        g.pending_props.erase(it);
        ++g.pending_cursor;
    }
    if (g.pending_cursor == g.pending_order.size())
    {
        g.pending_cursor = 0;
        more = !g.pending_props.empty() && g.pending_revision != wanted.asset_geometry_revision;
        if (g.pending_props.empty())
            g.pending_order.clear();
    }
    if (appended)
    {
        if (applied_current)
            for (auto i = props_before; i < g.props.size(); ++i)
                g.props[i].selected =
                    std::binary_search(g.selection_applied.begin(), g.selection_applied.end(), g.props[i].id);
        if (index_current)
        {
            std::vector<Geometry::IdSlot> add;
            add.reserve(g.props.size() - props_before + g.object_bounds.size() - bounds_before);
            for (auto i = props_before; i < g.props.size(); ++i)
                add.push_back({g.props[i].id, i, IdProp});
            for (auto i = bounds_before; i < g.object_bounds.size(); ++i)
                add.push_back({g.object_bounds[i].id, i, IdBounds});
            id_index_splice(g, {}, std::move(add));
        }
        if (applied_current)
            g.selection_applied_sizes = geometry_id_sizes(g);
        if (!g.prop_append_base)
        {
            g.prop_append_base = g.prop_serial;
            g.prop_append_base_count = props_before;
        }
        g.prop_append_from_serial = g.prop_serial;
        g.prop_append_from_count = props_before;
        const auto old_prop_serial = g.prop_serial;
        g.prop_serial = next_prop_serial();
        prop_hashes_appended(g, old_prop_serial);
    }
    // An unrelated world append cannot invalidate a compact sky snapshot.
    if (appended && s.auto_sky_job.valid() && s.auto_sky_job_serial == g.prop_append_from_serial)
    {
        const auto first = g.props.begin() + props_before;
        if (std::none_of(first, g.props.end(),
                         [&](const auto &prop) { return auto_sky_member(prop, s.auto_sky_job_origin); }))
            s.auto_sky_job_serial = g.prop_serial;
    }
    // Summarised: one line per second of appends (and when the last pending model lands), not one per frame.
    static std::size_t appended_since_trace = 0;
    static auto last_trace = std::chrono::steady_clock::time_point{};
    appended_since_trace += g.props.size() - props_before;
    if ((appended || marker) &&
        (marker || g.pending_props.empty() || std::chrono::steady_clock::now() - last_trace >= std::chrono::seconds(1)))
    {
        last_trace = std::chrono::steady_clock::now();
        const auto count = std::exchange(appended_since_trace, 0);
        rsr::load_trace("editor: appended " + std::to_string(count) + " props, " +
                        std::to_string(g.pending_props.size()) + " models pending" +
                        (marker ? ", marker rebuild due (" + failed_example + ")" : ""));
    }
    if (marker)
        s.asset_marker_rebuild = true;
    s.geometry_key = wanted;
    return more ? AppendResult::More : AppendResult::Done;
}
bool project(const Camera &c, Vec3 p, ImVec2 origin, ImVec2 size, ImVec2 &result)
{
    p = p - c.eye;
    double z = dot(p, c.forward());
    if (z < 1)
        return false;
    double factor = size.y * .8660254 / z;
    result = {origin.x + size.x * .5f + float(dot(p, c.right()) * factor),
              origin.y + size.y * .5f - float(dot(p, c.up()) * factor)};
    return true;
}
double intersect(Vec3 origin, Vec3 direction, const Triangle &t)
{
    auto e1 = t.b - t.a, e2 = t.c - t.a, p = cross(direction, e2);
    double det = dot(e1, p);
    if (std::abs(det) < 1e-10)
        return -1;
    double inv = 1 / det;
    auto v = origin - t.a;
    double u = dot(v, p) * inv;
    if (u < 0 || u > 1)
        return -1;
    auto q = cross(v, e1);
    double w = dot(direction, q) * inv;
    if (w < 0 || u + w > 1)
        return -1;
    double distance = dot(e2, q) * inv;
    return distance > 0 ? distance : -1;
}
// Keep the nearest surface even when it cannot be painted: terrain and entity
// proxies occlude brushes instead of allowing painting through them.
void prop_pick_touched(const Geometry &g, std::size_t slot)
{
    auto &state = g.prop_pick;
    if (!state.tree && !state.job)
        return; // no tree yet: the first build snapshots the current props
    state.loose.push_back({std::uint32_t(slot), ++state.epoch});
}
namespace
{
std::shared_ptr<const PropPickTree> build_prop_pick_tree(std::vector<std::array<float, 4>> spheres, std::uint64_t epoch)
{
    // Median split on sphere centres along the longest axis of the centre bounds; node bounds enclose the spheres.
    // Same leaf size and layout rules as the triangle pick index (build_pick_index).
    auto tree = std::make_shared<PropPickTree>();
    tree->covered = spheres.size();
    tree->epoch = epoch;
    for (std::uint32_t i = 0; i < spheres.size(); ++i)
        if (spheres[i][3] > 0)
            tree->items.push_back(i);
    if (tree->items.empty())
        return tree;
    tree->nodes.reserve(tree->items.size() / 4 + 1);
    auto build = [&](auto &&self, std::uint32_t begin, std::uint32_t end) -> std::uint32_t {
        const auto index = std::uint32_t(tree->nodes.size());
        tree->nodes.push_back({});
        constexpr double inf = std::numeric_limits<double>::infinity();
        Vec3 low{inf, inf, inf}, high{-inf, -inf, -inf}, centre_low = low, centre_high = high;
        for (auto i = begin; i < end; ++i)
        {
            const auto &s = spheres[tree->items[i]];
            const Vec3 c{s[0], s[1], s[2]};
            low = {std::min(low.x, c.x - s[3]), std::min(low.y, c.y - s[3]), std::min(low.z, c.z - s[3])};
            high = {std::max(high.x, c.x + s[3]), std::max(high.y, c.y + s[3]), std::max(high.z, c.z + s[3])};
            centre_low = {std::min(centre_low.x, c.x), std::min(centre_low.y, c.y), std::min(centre_low.z, c.z)};
            centre_high = {std::max(centre_high.x, c.x), std::max(centre_high.y, c.y), std::max(centre_high.z, c.z)};
        }
        tree->nodes[index].low = low;
        tree->nodes[index].high = high;
        if (end - begin <= 8)
        {
            tree->nodes[index].begin = begin;
            tree->nodes[index].count = end - begin;
            return index;
        }
        const Vec3 extent = centre_high - centre_low;
        const int axis = extent.x >= extent.y && extent.x >= extent.z ? 0 : extent.y >= extent.z ? 1 : 2;
        const auto middle = begin + (end - begin) / 2;
        std::nth_element(tree->items.begin() + begin, tree->items.begin() + middle, tree->items.begin() + end,
                         [&](std::uint32_t a, std::uint32_t b) { return spheres[a][axis] < spheres[b][axis]; });
        const auto left = self(self, begin, middle);
        const auto right = self(self, middle, end);
        tree->nodes[index].left = left;
        tree->nodes[index].right = right;
        return index;
    };
    build(build, 0, std::uint32_t(tree->items.size()));
    return tree;
}
} // namespace
const PropPickTree *prop_pick_tree(const Geometry &g)
{
    auto &state = g.prop_pick;
    if (state.job && state.job->done.load(std::memory_order_acquire))
    {
        state.tree = std::move(state.job->result);
        state.job.reset();
        std::erase_if(state.loose, [&](const auto &e) { return e.second <= state.tree->epoch; });
    }
    if ((state.tree && state.tree->covered > g.props.size()) || (state.job && g.props.empty()))
        state = {}; // the props were replaced wholesale: start over (a running job is dropped with its result)
    // Rebuild in the background once the linearly tested part (rewritten + appended slots) exceeds the square root of
    // the tree's size, the point where it costs more than a tree descent over the rest.
    const std::size_t covered = state.tree ? state.tree->covered : 0;
    const std::size_t linear = state.loose.size() + (g.props.size() - covered);
    if (!state.job && !g.props.empty() && (!state.tree || linear * linear > covered))
    {
        std::vector<std::array<float, 4>> spheres(g.props.size());
        for (std::size_t i = 0; i < spheres.size(); ++i)
        {
            const auto &p = g.props[i];
            spheres[i] = {p.sphere[0], p.sphere[1], p.sphere[2], p.id ? p.sphere[3] : 0.f};
        }
        auto job = std::make_shared<PropPickState::Job>();
        state.job = job;
        state.job_epoch = state.epoch;
        std::thread([job, spheres = std::move(spheres), epoch = state.epoch]() mutable {
            job->result = build_prop_pick_tree(std::move(spheres), epoch);
            job->done.store(true, std::memory_order_release);
        }).detach();
    }
    return state.tree.get();
}
PickResult pick_surface(const Geometry &geometry, Vec3 eye, Vec3 ray, Vec3 forward, std::size_t *tested /* = nullptr */,
                        bool ignore_trigger_volumes /* = true */, const std::unordered_set<ObjectId> *excluded /* = nullptr */,
                        std::vector<PickResult> *all /* = nullptr */)
{
    // The renderer clips camera-forward depth, not Euclidean ray distance.
    // Reject outside this identical interval before choosing the closest face.
    double forward_rate = dot(ray, forward);
    PickResult hit;
    if (tested)
        *tested = 0;
    if (all)
        all->clear();
    if (forward_rate <= 0)
        return hit;
    double nearest = viewport_clip.far_depth / forward_rate, near_distance = viewport_clip.near_depth / forward_rate;
    // Collecting every hit keeps the search interval open; otherwise the nearest hit so far prunes the rest.
    auto record = [&](double distance, const PickResult &found) {
        if (all)
            all->push_back(found);
        else
        {
            nearest = distance;
            hit = found;
        }
    };
    auto triangle_hit = [&](const Triangle &t) {
        if ((ignore_trigger_volumes && t.trigger_volume) || (excluded && excluded->contains(t.id)))
            return;
        // Point-marker faces beyond marker_distance are not drawn (per-frame chunk cull), so they cannot be hit.
        if (const double reach = viewport_clip.marker_distance;
            reach > 0 && !t.mesh_face && t.face_index == std::numeric_limits<std::size_t>::max())
        {
            const Vec3 lo{std::min({t.a.x, t.b.x, t.c.x}), std::min({t.a.y, t.b.y, t.c.y}),
                          std::min({t.a.z, t.b.z, t.c.z})},
                hi{std::max({t.a.x, t.b.x, t.c.x}), std::max({t.a.y, t.b.y, t.c.y}),
                   std::max({t.a.z, t.b.z, t.c.z})};
            const Vec3 gap{std::max({lo.x - eye.x, eye.x - hi.x, 0.}), std::max({lo.y - eye.y, eye.y - hi.y, 0.}),
                           std::max({lo.z - eye.z, eye.z - hi.z, 0.})};
            if (dot(gap, gap) > reach * reach)
                return;
        }
        if (tested)
            ++*tested;
        double d = intersect(eye, ray, t);
        if (d >= near_distance && d <= nearest)
        {
            record(d, {t.id, t.face_index, eye + ray * d, normalized(cross(t.b - t.a, t.c - t.a)), t.mesh_face});
        }
    };
    auto bounds_hit = [&](const PickNode &node) {
        double lower = near_distance, upper = nearest;
        const double origins[] = {eye.x, eye.y, eye.z}, directions[] = {ray.x, ray.y, ray.z},
                     minimum[] = {node.low.x, node.low.y, node.low.z},
                     maximum[] = {node.high.x, node.high.y, node.high.z};
        for (int axis = 0; axis < 3; ++axis)
        {
            if (std::abs(directions[axis]) < 1e-14)
            {
                if (origins[axis] < minimum[axis] || origins[axis] > maximum[axis])
                    return false;
            }
            else
            {
                double a = (minimum[axis] - origins[axis]) / directions[axis],
                       b = (maximum[axis] - origins[axis]) / directions[axis];
                if (a > b)
                    std::swap(a, b);
                lower = std::max(lower, a);
                upper = std::min(upper, b);
                if (lower > upper)
                    return false;
            }
        }
        return true;
    };
    // Instanced props pick against their oriented model bounds (ray in local space).
    const double ray_squared = std::max(1e-30, dot(ray, ray));
    auto prop_hit = [&](const PropInstance &prop) {
        {
            if (!prop.id || (excluded && excluded->contains(prop.id)) || (geometry.props_hidden && !prop.selected))
                return;
            const Vec3 center{prop.sphere[0], prop.sphere[1], prop.sphere[2]};
            const auto v = center - eye;
            const double along = dot(v, ray);
            const double radius = prop.sphere[3];
            if (dot(v, v) - along * along / ray_squared > radius * radius)
                return;
            if (along / ray_squared + radius / std::sqrt(ray_squared) < near_distance)
                return;
            if (tested)
                ++*tested;
            const auto &r = prop.rows;
            const Vec3 relative = eye - Vec3{r[3], r[7], r[11]};
            const double inverse = 1. / std::max(1e-12, double(prop.scale_squared));
            const double o[3] = {(r[0] * relative.x + r[4] * relative.y + r[8] * relative.z) * inverse,
                                 (r[1] * relative.x + r[5] * relative.y + r[9] * relative.z) * inverse,
                                 (r[2] * relative.x + r[6] * relative.y + r[10] * relative.z) * inverse};
            const double d[3] = {(r[0] * ray.x + r[4] * ray.y + r[8] * ray.z) * inverse,
                                 (r[1] * ray.x + r[5] * ray.y + r[9] * ray.z) * inverse,
                                 (r[2] * ray.x + r[6] * ray.y + r[10] * ray.z) * inverse};
            double lower = near_distance, upper = nearest;
            int entered = -1;
            double entered_sign = 0;
            bool miss = false;
            for (int axis = 0; axis < 3 && !miss; ++axis)
            {
                if (std::abs(d[axis]) < 1e-14)
                {
                    if (o[axis] < prop.local_low[axis] || o[axis] > prop.local_high[axis])
                        miss = true;
                    continue;
                }
                double a = (prop.local_low[axis] - o[axis]) / d[axis], b = (prop.local_high[axis] - o[axis]) / d[axis];
                double sign = -1;
                if (a > b)
                {
                    std::swap(a, b);
                    sign = 1;
                }
                if (a > lower)
                {
                    lower = a;
                    entered = axis;
                    entered_sign = sign;
                }
                upper = std::min(upper, b);
                if (lower > upper)
                    miss = true;
            }
            if (miss)
                return;
            // Loaded models pick against their preview-LOD triangles (local space, same ray parameter);
            // a box hit alone lets map-sized terrain props swallow every click.
            if (prop.model < geometry.prop_models.size() && geometry.prop_models[prop.model])
            {
                const auto &model = *geometry.prop_models[prop.model];
                const auto lod = prop_preview_lod(model);
                double best = upper;
                std::array<double, 3> best_normal{};
                bool found = false;
                for (const auto &mesh : model.submeshes)
                {
                    if (mesh.bodymodel || mesh.lod != lod)
                        continue;
                    for (std::uint64_t i = 0; i + 2 < mesh.index_count; i += 3)
                    {
                        std::array<double, 3> v[3];
                        bool valid = true;
                        for (unsigned k = 0; k < 3; ++k)
                        {
                            auto index = std::uint64_t(mesh.first_index) + i + k;
                            if (index >= model.indices.size() || model.indices[index] >= model.vertices.size())
                            {
                                valid = false;
                                break;
                            }
                            const auto &q = model.vertices[model.indices[index]].position;
                            v[k] = {q[0], q[1], q[2]};
                        }
                        if (!valid)
                            continue;
                        const double e1[3] = {v[1][0] - v[0][0], v[1][1] - v[0][1], v[1][2] - v[0][2]},
                                     e2[3] = {v[2][0] - v[0][0], v[2][1] - v[0][1], v[2][2] - v[0][2]};
                        const double pv[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2],
                                              d[0] * e2[1] - d[1] * e2[0]};
                        const double det = e1[0] * pv[0] + e1[1] * pv[1] + e1[2] * pv[2];
                        if (std::abs(det) < 1e-12)
                            continue;
                        const double inv = 1. / det;
                        const double tv[3] = {o[0] - v[0][0], o[1] - v[0][1], o[2] - v[0][2]};
                        const double u = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) * inv;
                        if (u < 0 || u > 1)
                            continue;
                        const double qv[3] = {tv[1] * e1[2] - tv[2] * e1[1], tv[2] * e1[0] - tv[0] * e1[2],
                                              tv[0] * e1[1] - tv[1] * e1[0]};
                        const double w = (d[0] * qv[0] + d[1] * qv[1] + d[2] * qv[2]) * inv;
                        if (w < 0 || u + w > 1)
                            continue;
                        const double t = (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]) * inv;
                        if (t < near_distance || t >= best)
                            continue;
                        best = t;
                        found = true;
                        best_normal = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
                                       e1[0] * e2[1] - e1[1] * e2[0]};
                    }
                }
                if (!found)
                    return;
                Vec3 normal = normalized(Vec3{r[0] * best_normal[0] + r[1] * best_normal[1] + r[2] * best_normal[2],
                                              r[4] * best_normal[0] + r[5] * best_normal[1] + r[6] * best_normal[2],
                                              r[8] * best_normal[0] + r[9] * best_normal[1] + r[10] * best_normal[2]});
                if (dot(normal, ray) > 0)
                    normal = normal * -1.;
                record(best, {prop.id, std::numeric_limits<std::size_t>::max(), eye + ray * best, normal});
                return;
            }
            // A box alone has a surface only where the ray enters it: from inside (the eye within a not yet loaded
            // model's bounds) there is no face in front, and a hit at the near plane would put cursor work at the camera.
            if (entered < 0)
                return;
            const Vec3 normal = normalized(Vec3{r[entered], r[4 + entered], r[8 + entered]} * entered_sign);
            record(lower, {prop.id, std::numeric_limits<std::size_t>::max(), eye + ray * lower, normal});
        }
    };
    auto prop_hits = [&]() {
        const auto *tree = prop_pick_tree(geometry);
        const auto &props = geometry.props;
        if (!tree)
        {
            for (const auto &prop : props)
                prop_hit(prop);
            return;
        }
        auto visit = [&](auto &&self, std::uint32_t index) -> void {
            const auto &node = tree->nodes[index];
            if (!bounds_hit(node))
                return;
            if (node.count)
            {
                for (auto i = node.begin; i < node.begin + node.count; ++i)
                    prop_hit(props[tree->items[i]]);
            }
            else
            {
                self(self, node.left);
                self(self, node.right);
            }
        };
        if (!tree->nodes.empty())
            visit(visit, 0);
        // Slots rewritten in place since the tree's snapshot, then slots appended after it.
        for (const auto &[slot, epoch] : geometry.prop_pick.loose)
            if (epoch > tree->epoch && slot < props.size())
                prop_hit(props[slot]);
        for (auto i = tree->covered; i < props.size(); ++i)
            prop_hit(props[i]);
    };
    auto finish = [&]() {
        if (all && !all->empty())
        {
            std::stable_sort(all->begin(), all->end(), [&](const PickResult &a, const PickResult &b) {
                return dot(a.position - eye, ray) < dot(b.position - eye, ray);
            });
            hit = all->front();
        }
        return hit;
    };
    // The BVH covers the triangles of the build; per-object splices append theirs after it (tested linearly).
    if (geometry.pick_nodes.empty() || geometry.pick_indices.size() > geometry.triangles.size())
    {
        for (const auto &t : geometry.triangles)
            triangle_hit(t);
        prop_hits();
        return finish();
    }
    // Median splits guarantee logarithmic depth; recurse on cached bounds without
    // allocating per hover. Nearest distance prunes farther subtrees as hits arrive.
    auto visit = [&](auto &&self, std::uint32_t index) -> void {
        const auto &node = geometry.pick_nodes[index];
        if (!bounds_hit(node))
            return;
        if (node.count)
        {
            for (auto i = node.begin; i < node.begin + node.count; ++i)
                triangle_hit(geometry.triangles[geometry.pick_indices[i]]);
        }
        else
        {
            self(self, node.left);
            self(self, node.right);
        }
    };
    visit(visit, 0);
    for (auto i = geometry.pick_indices.size(); i < geometry.triangles.size(); ++i)
        triangle_hit(geometry.triangles[i]);
    prop_hits();
    return finish();
}

void distinct_picks(std::vector<PickResult> &hits, bool by_face)
{
    std::set<std::tuple<ObjectId, std::size_t, bool>> seen;
    std::erase_if(hits, [&](const PickResult &h) {
        return !seen.emplace(h.id, by_face ? h.face_index : 0, by_face && h.mesh).second;
    });
}

std::size_t find_pick(const std::vector<PickResult> &hits, const State::ClickCycle &last, bool by_face)
{
    std::size_t i = 0;
    while (i < hits.size() &&
           !(hits[i].id == last.id && (!by_face || (hits[i].face_index == last.face_index && hits[i].mesh == last.mesh))))
        ++i;
    return i;
}

bool click_repeats(const State &s, ImVec2 mouse)
{
    const auto &c = s.click_cycle;
    const auto forward = s.camera.forward();
    const float dx = mouse.x - c.mouse.x, dy = mouse.y - c.mouse.y, slack = ImGui::GetIO().MouseDragThreshold;
    return c.armed && dx * dx + dy * dy <= slack * slack && c.eye.x == s.camera.eye.x && c.eye.y == s.camera.eye.y &&
           c.eye.z == s.camera.eye.z && c.forward.x == forward.x && c.forward.y == forward.y &&
           c.forward.z == forward.z && c.load == s.editor.load_generation() && c.revision == s.editor.revision() &&
           c.selection == s.editor.selection_revision();
}

void remember_click(State &s, ImVec2 mouse, const PickResult &target)
{
    s.click_cycle = {true,
                     target.mesh,
                     mouse,
                     s.camera.eye,
                     s.camera.forward(),
                     std::uint64_t(s.editor.load_generation()),
                     std::uint64_t(s.editor.revision()),
                     s.editor.selection_revision(),
                     target.id,
                     target.face_index};
}

void paint_hover(const State &s, const PickResult &hit, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    if (!hit.brush_face())
        return;
    // Face polygons are cached with revision-built render geometry; hovering
    // never repeats convex brush clipping or rebuilds/uploads the scene. Indexed lookup, not a scan of every face.
    const auto *found = s.geometry().find_face(hit.id, hit.face_index);
    if (!found)
        return;
    const auto &face = *found;
    // Clip before projection so a corner crossing the eye doesn't hide a face.
    std::vector<Vec3> clipped;
    auto forward = s.camera.forward();
    const double near_plane = double(s.camera.near_plane) * 1.01; /* just in front of the camera near plane */
    for (std::size_t i = 0; i < face.points.size(); ++i)
    {
        auto point_a = face.points[i], point_b = face.points[(i + 1) % face.points.size()];
        double za = dot(point_a - s.camera.eye, forward), zb = dot(point_b - s.camera.eye, forward);
        bool a_in = za >= near_plane, b_in = zb >= near_plane;
        if (a_in)
            clipped.push_back(point_a);
        if (a_in != b_in)
            clipped.push_back(point_a + (point_b - point_a) * ((near_plane - za) / (zb - za)));
    }
    std::vector<ImVec2> points;
    points.reserve(clipped.size());
    for (const auto &p : clipped)
    {
        ImVec2 screen;
        if (!project(s.camera, p, origin, size, screen))
            return;
        points.push_back(screen);
    }
    if (points.size() >= 3)
    {
        draw->AddConvexPolyFilled(points.data(), int(points.size()), IM_COL32(92, 207, 255, 48));
        draw->AddPolyline(points.data(), int(points.size()), IM_COL32(110, 222, 255, 255), ImDrawFlags_Closed, 3);
    }
}
std::filesystem::path choose_path(bool save, const std::filesystem::path &existing)
{
    wchar_t path[32768]{};
    auto initial = existing.wstring();
    if (initial.size() < 32768)
        std::copy(initial.begin(), initial.end(), path);
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.lpstrFile = path;
    dialog.nMaxFile = 32768;
    dialog.lpstrFilter = save ? L"ReSource map project (*.rmap)\0*.rmap\0Classic brush map (*.map)\0*.map\0\0"
                              : L"Map projects and compiled maps\0*.rmap;*.map;*.bsp;*_dir.vpk\0"
                                L"Compiled map (*.bsp)\0*.bsp\0"
                                L"Retail map VPK (*.bsp.pak000_*.vpk)\0*.bsp.pak000_*.vpk\0"
                                L"ReSource map project (*.rmap)\0*.rmap\0"
                                L"Classic brush map (*.map)\0*.map\0\0";
    dialog.lpstrDefExt = L"rmap";
    dialog.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    return (save ? rsr::dialogs::save_file(&dialog) : rsr::dialogs::open_file(&dialog)) ? std::filesystem::path(path)
                                                                          : std::filesystem::path{};
}
std::string filename(const std::filesystem::path &p)
{
    auto u = p.filename().u8string();
    return {u.begin(), u.end()};
}
#include "map_editor_save_job.inl" // save(), poll_save(): serialization and file write off the UI thread

void restore_selected_recovery(State &s);
#include "map_editor_start.inl" // the map to start on: dropdown, remembered choice, first-start offer
// 1 new map, 2 open, 3 recovery, 4 the map chosen to start on
void perform(State &s, int action)
{
    if (action == 3)
    {
        restore_selected_recovery(s);
        return;
    }
    if (action == 1)
    {
        std::string error;
        s.status = open_new_map(s, StartMap::Empty, error) ? "New map" : error;
        return;
    }
    if (action == 4)
    {
        open_chosen_start(s);
        return;
    }
    auto path = s.pending_open_path.empty() ? choose_path(false, {})
                                            : std::exchange(s.pending_open_path, std::filesystem::path{});
    if (path.empty())
        return;
    std::string error;
    if (!map_editor_load_path(path, error))
        s.status = error;
}
void request(State &s, int action)
{
    if (action != 3)
        s.pending_recovery.reset();
    if (s.editor.dirty() || s.unsaved_import)
    {
        s.pending = action;
        s.show_unsaved_popup = true;
    }
    else
        perform(s, action);
}
void selection_changed(State &s)
{
    StallTimer stall_timer{"selection-changed"};
    if (!s.rebuild && build_in_flight(s))
        return; // applied to the new geometry when poll_build installs it
    if (s.rebuild || s.rendered_revision != s.editor.revision())
    {
        s.rebuild = true;
        return;
    }
    if (!s.geometry().filtered.empty() && std::any_of(s.editor.selection().begin(), s.editor.selection().end(),
                                                      [&](ObjectId id) { return s.geometry().filtered.contains(id); }))
    {
        ++s.visibility_generation;
        s.rebuild = true;
        return;
    }
    if (s.effects.model_triangle_budget &&
        std::any_of(s.editor.selection().begin(), s.editor.selection().end(),
                    [&](ObjectId id) { return s.geometry().deferred_models.contains(id); }))
    {
        ++s.model_budget_generation;
        s.rebuild = true;
        return;
    }
    // Simplified terrain previews are distant-only; selecting one needs the exact render mesh.
    if (std::any_of(s.editor.selection().begin(), s.editor.selection().end(),
                    [&](ObjectId id) { return s.geometry().lod_terrains.contains(id); }))
    {
        ++s.terrain_lod_view_generation;
        s.rebuild = true;
        return;
    }
    auto &geometry = s.geometry();
    const auto sel = expanded_selection(s);
    const auto in_sel = [&](ObjectId id) { return std::binary_search(sel.begin(), sel.end(), id); };
    selection_bounds(geometry, sel);
    bool vertices_changed = false, props_changed = false;
    auto mark = [&](auto &vertices, const SolidObjectRange &range, std::size_t base, float flag) {
        if (!range.count || vertices[range.first].selected == flag)
            return;
        for (auto i = range.first; i < range.first + range.count; ++i)
            vertices[i].selected = flag;
        s.selection_dirty.push_back({base + range.first, range.count});
        refresh_geometry_block_hashes(geometry, base + range.first, range.count);
        vertices_changed = true;
    };
    const auto sizes = geometry_id_sizes(geometry);
    if (geometry.selection_applied_valid && geometry.selection_applied_serial == geometry.vertex_serial &&
        geometry.selection_applied_sizes == sizes)
    {
        // Only the ids whose state differs from the flags this geometry carries are touched (index lookups).
        std::vector<ObjectId> flip;
        std::set_symmetric_difference(geometry.selection_applied.begin(), geometry.selection_applied.end(),
                                      sel.begin(), sel.end(), std::back_inserter(flip));
        for (const auto id : flip)
        {
            const bool on = in_sel(id);
            for_geometry_id(geometry, id, [&](const Geometry::IdSlot &slot) {
                switch (slot.kind)
                {
                case IdSolid:
                    mark(geometry.solid, geometry.solid_objects[slot.index], 0, on ? 1.f : 0.f);
                    break;
                case IdLine:
                    mark(geometry.lines, geometry.line_objects[slot.index], geometry.solid.size(), on ? 1.f : 0.f);
                    break;
                case IdTerrain:
                    geometry.terrain_ranges[slot.index].selected = on;
                    break;
                case IdLight:
                    geometry.lights[slot.index].selected = on;
                    break;
                case IdProp:
                    geometry.props[slot.index].selected = on;
                    props_changed = true;
                    break;
                default:
                    break;
                }
            });
        }
    }
    else
    {
        // Flags of unknown origin (new or restored geometry): one full pass sets every object.
        for (const auto &range : geometry.solid_objects)
            mark(geometry.solid, range, 0, in_sel(range.id) ? 1.f : 0.f);
        for (const auto &range : geometry.line_objects)
            mark(geometry.lines, range, geometry.solid.size(), in_sel(range.id) ? 1.f : 0.f);
        for (auto &range : geometry.terrain_ranges)
            range.selected = in_sel(range.id);
        for (auto &light : geometry.lights)
            light.selected = in_sel(light.id);
        for (auto &prop : geometry.props)
            prop.selected = in_sel(prop.id);
        props_changed = true;
    }
    {
        bool changed_fill = false;
        for (auto &fill : geometry.volume_fills)
            if (const bool on = in_sel(fill.id); on != fill.selected)
                fill.selected = on, changed_fill = true;
        if (changed_fill)
            geometry.volume_fills_changed();
    }
    geometry.selection_applied = sel;
    geometry.selection_applied_serial = geometry.vertex_serial;
    geometry.selection_applied_sizes = sizes;
    geometry.selection_applied_valid = true;
    if (vertices_changed)
        geometry.pre_chunks_serial = 0; /* chunk selected flags precomputed by the build are stale now */
    if (props_changed)
        geometry.prop_hash.valid = false;
    {
        const bool partial =
            s.uploaded_geometry_generation == s.geometry_generation || s.partial_generation == s.geometry_generation;
        ++s.geometry_generation;
        if (partial)
            s.partial_generation = s.geometry_generation;
    }
}
void changed(State &s)
{
    s.rebuild = true;
}
// One grid step up (direction > 0) or down: the rebuild.grid.increase/decrease action, shared by the wheel and the
// toolbar arrows.
bool step_grid(State &s, float direction)
{
    if (!std::isfinite(direction) || direction == 0)
        return false;
    float next = std::clamp(s.grid * (direction > 0 ? 2.f : .5f), 1.f, 128.f);
    if (next == s.grid)
        return false;
    s.grid = next;
    refresh_background_grid(s);
    return true;
}
bool grid_wheel(State &s, double now, float wheel)
{
    if (!std::isfinite(now) || !std::isfinite(wheel) || wheel == 0 || now - s.last_grid_wheel < .1)
        return false;
    s.last_grid_wheel = now;
    return step_grid(s, wheel);
}
void focus(State &s)
{
    if (s.geometry().selected)
    {
        auto middle = (s.geometry().low + s.geometry().high) * .5;
        double distance = std::max(128., length(s.geometry().high - s.geometry().low) * 1.5);
        s.camera.eye = middle - s.camera.forward() * distance;
    }
}
bool scene_bounds(const State &s, Vec3 &low, Vec3 &high)
{
    bool any = false;
    auto add = [&](Vec3 p) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
            return;
        if (!any)
        {
            low = high = p;
            any = true;
        }
        else
        {
            low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
    };
    // The displayed scene still belongs to the previous document until this document's first build installs (the same
    // token build_retire uses): its surfaces and objects must not size or frame the new map.
    if (s.geometry_history_load != s.editor.load_generation())
        return false;
    // Only surfaces the viewport build actually renders (hidden sky planes, filtered or hidden terrains excluded), so
    // framing matches what is drawn.
    for (const auto &t : s.editor.document().terrains)
        if (t.kind == TerrainMeshKind::Surface && s.geometry().surface_ids.contains(t.id))
            for (const auto &v : t.vertices)
                add({v.position.x, v.position.y, v.position.z});
    if (!any)
        for (const auto &b : s.geometry().object_bounds)
        {
            add(b.minimum);
            add(b.maximum);
        }
    return any;
}
void frame_bounds(State &s, Vec3 low, Vec3 high)
{
    const auto middle = (low + high) * .5;
    const double radius = std::max(256., length(high - low) * .5);
    s.camera.pitch = -.7;
    s.camera.eye = middle - s.camera.forward() * (radius * 1.1);
    if (s.effects.render_distance < radius * 2.4)
        s.effects.render_distance = float(radius * 2.4);
}
// Distance slider range: the whole scene seen from outside it (2x its diagonal), never below the current settings.
float view_distance_max(const State &s)
{
    Vec3 low{}, high{};
    const double diagonal = scene_bounds(s, low, high) ? length(high - low) : 0.;
    return float((std::max)({diagonal * 2, double(s.effects.render_distance), double(s.effects.prop_distance), 256.}));
}
void frame_all(State &s)
{
    Vec3 low{}, high{};
    if (!scene_bounds(s, low, high))
    {
        s.status = "Nothing to frame.";
        return;
    }
    frame_bounds(s, low, high);
}
void apex_import_setup(State &s, bool keep_camera)
{
    Vec3 low{}, high{};
    const bool bounded = scene_bounds(s, low, high);
    const double diagonal = bounded ? length(high - low) : 16384.;
    s.speed = float(std::clamp(diagonal / 60., 320., 4096.));
    s.effects.render_distance = float(std::max(diagonal * 1.1, double(ViewEffects{}.render_distance)));
    s.terrain_lod_distance = std::clamp(diagonal / 16., 2048., 16384.);
    s.terrain_lod_cache_limit = editor_cache_budget();
    if (keep_camera)
        return;
    const Entity *spawn = nullptr;
    int rank = 3;
    for (const auto &e : s.editor.document().entities)
    {
        const auto kind = e.property("classname");
        const int r = rb_class_is_s3("human_spawn", kind)    ? 0
                      : rb_class_is_s3("player_start", kind) ? 1
                      : rb_class_is_s3("spawn_point", kind)  ? 2
                                                             : 3;
        if (r < rank)
        {
            rank = r;
            spawn = &e;
            if (!r)
                break;
        }
    }
    if (spawn)
    {
        Vec3 angles{};
        std::istringstream input(spawn->property("angles"));
        input.imbue(std::locale::classic());
        if (!(input >> angles.x >> angles.y >> angles.z) || !std::isfinite(angles.y))
            angles = {};
        const auto origin = spawn->origin();
        if (std::isfinite(origin.x) && std::isfinite(origin.y) && std::isfinite(origin.z))
        {
            s.camera.eye = origin + Vec3{0, 0, 64};
            s.camera.yaw = angles.y * .017453292519943295;
            s.camera.pitch = 0;
            s.marker_eye = s.camera.eye;
            return;
        }
    }
    if (bounded)
        frame_all(s);
    s.marker_eye = s.camera.eye;
}
#include "map_editor_panels_state.inl"

void add_brush(State &s)
{
    activate_authoring(s, AuthoringMode::None);
    s.move_tool = true;
    s.trigger_preview = false;
    s.trigger_preview_positioned = true;
    s.trigger_template_generation = s.trigger_designer.template_generation;
    s.checked_trigger_draft = s.trigger_designer.draft;
    double c = s.cube * .5;
    s.editor.add_box({-c, -c, 0}, {c, c, s.cube}, s.material);
    changed(s);
    s.status = "Brush added and selected. Drag it to move it.";
}
void finish_terrain_stroke(State &s)
{
    if (s.terrain_stroke)
    {
        s.editor.end_transaction();
        redo_box::stroke_end(s); // the released stroke gets the adjust last operation box
    }
    s.terrain_stroke = false;
    s.terrain_stroke_id = 0;
    s.terrain_brush_time = -1e30;
    s.terrain_anchor_valid = false;
    s.terrain_stroke_stamps = 0;
}
void activate_authoring(State &s, AuthoringMode mode)
{
    layout_rt.auxiliary_tool = 0;
    s.place = {};
    s.edit_ops.clip = false;
    s.edit_ops.clip_points.clear();
    layout_rt.marks.clear();
    if (s.material_stroke)
    {
        s.editor.end_transaction();
        s.material_stroke = false;
        redo_box::stroke_end(s);
    }
    s.material_paint_mode = false;
    if (s.live_paint_transaction)
        finish_authoring_stroke(s);
    finish_terrain_stroke(s);
    s.terrain_pick_height = false;
    s.face_mode = false;
    s.authoring_page = 0;
    s.authoring = mode;
    s.authoring_drag = false;
    s.authoring_stroke.clear();
    s.paint_mode = false;
    s.sculpt_mode = false;
    s.drag = {};
    s.drag_axis = -1;
    if (mode != AuthoringMode::None)
        focus_prop_tab(s, PropTab::Authoring);
    s.status = mode == AuthoringMode::None
                   ? "Select mode"
                   : "Click or drag in the view to use the tool";
}
const char *authoring_name(AuthoringMode mode)
{
    const char *names[] = {"Select",          "Paint terrain",   "Place decals",
                           "Paint vegetation", "Place particles", "Water"};
    return names[static_cast<int>(mode)];
}
void authoring_mode_combo(State &s, const char *id)
{
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo(id, authoring_name(s.authoring)))
    {
        for (int index = 0; index < 6; ++index)
        {
            auto mode = static_cast<AuthoringMode>(index);
            if (ImGui::Selectable(authoring_name(mode), s.authoring == mode))
                activate_authoring(s, mode);
        }
        ImGui::EndCombo();
    }
}
bool ensure_recovery(State &s)
{
    if (s.recovery)
        return true;
    try
    {
        s.recovery = std::make_unique<MapRecoveryService>(default_map_recovery_directory());
        return true;
    }
    catch (const std::exception &e)
    {
        s.recovery_message = std::string("Older versions cannot be saved: ") + e.what();
        return false;
    }
}
void refresh_recovery(State &s)
{
    s.recovery_selection = -1;
    s.recovery_message.clear();
    if (!ensure_recovery(s))
        return;
    std::string error;
    if (!list_map_recovery(s.recovery->directory(), s.recovery_entries, error))
        s.recovery_message = error;
    else if (s.recovery_entries.empty())
        s.recovery_message = "No older versions yet. ReBuild keeps one from time to time while a map has unsaved changes.";
    else
        s.recovery_selection = 0; // the newest
}
void restore_selected_recovery(State &s)
{
    if (!s.pending_recovery || !ensure_recovery(s))
    {
        s.status = "Select an older version first.";
        return;
    }
    Document document;
    std::string error;
    if (!load_map_recovery(s.recovery->directory(), *s.pending_recovery, document, error))
    {
        s.status = "The older version cannot be opened: " + error;
        return;
    }
    if (s.live_paint_transaction)
        finish_authoring_stroke(s);
    finish_terrain_stroke(s);
    cancel_build_job(s); // abort the replaced document's build; its result is stale by generation
    remember_open_view();
    if (!s.editor.load_document(std::move(document), error))
    {
        s.status = "The older version cannot be opened: " + error;
        return;
    }
    s.editor.mark_unsaved();
    s.unsaved_import = true;
    s.path.clear();
    s.import_source.clear();
    s.apex_s3_import = false;
    s.drag = {};
    s.drag_axis = -1;
    s.paint_layer = 0;
    s.authoring_drag = false;
    s.authoring_stroke.clear();
    s.terrain_pick_height = false;
    s.pending_recovery.reset();
    s.rebuild = true;
    s.status = "Older version opened as a new map. Save it under a name to keep it; your map file is unchanged.";
}
void poll_recovery(State &s)
{
    const double now = ImGui::GetTime();
    const auto revision = s.editor.revision();
    if (!s.recovery_clock_started)
    {
        s.recovery_clock_started = true;
        s.recovery_observed = revision;
        s.recovery_edited = s.recovery_requested = now;
    }
    if (revision != s.recovery_observed)
    {
        s.recovery_observed = revision;
        s.recovery_edited = now;
    }
    if (s.recovery)
    {
        bool saved = false;
        std::uint64_t completed_revision{};
        std::string message;
        if (s.recovery->poll(message, &saved, &completed_revision))
        {
            s.recovery_message = message;
            if (saved)
                s.recovery_saved = completed_revision;
            else
                s.status = message;
        }
    }
    const auto &settings = text_preferences();
    if (!settings.recovery_enabled || (!s.editor.dirty() && !s.unsaved_import) || revision == s.recovery_saved ||
        s.terrain_stroke || s.live_paint_transaction || s.authoring_drag || s.flying || s.drag_axis >= 0 ||
        (s.recovery && s.recovery->busy()) || now - s.recovery_edited < 2 ||
        now - s.recovery_requested < settings.recovery_seconds)
        return;
    s.recovery_requested = now;
    if (!ensure_recovery(s))
        return;
    std::string error;
    if (!s.recovery->schedule(s.editor.document(), s.path, revision, error))
    {
        s.recovery_message = "The older version was not saved: " + error;
        s.status = s.recovery_message;
    }
    else
        s.recovery_message = "";
}
void retail_map_dialog(State &s)
{
    if (s.show_retail_maps)
    {
        ImGui::OpenPopup("Open a map from the game");
        s.show_retail_maps = false;
    }
    ImGui::SetNextWindowSize({360, 420}, ImGuiCond_Appearing);
    if (s.retail_maps_job.valid() &&
        s.retail_maps_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        try
        {
            std::tie(s.retail_maps, s.retail_maps_error) = s.retail_maps_job.get();
        }
        catch (const std::exception &e)
        {
            s.retail_maps.clear();
            s.retail_maps_error = e.what();
        }
    }
    if (!ImGui::BeginPopupModal("Open a map from the game"))
        return;
    if (s.retail_maps_job.valid())
        ImGui::TextUnformatted("Looking for maps in the game folder...");
    if (!s.retail_maps_error.empty())
        ImGui::TextWrapped("%s", s.retail_maps_error.c_str());
    if (ImGui::BeginChild("##retail-maps", {0, -ImGui::GetFrameHeightWithSpacing()}, ImGuiChildFlags_Borders))
        for (const auto &vpk : s.retail_maps)
            if (ImGui::Selectable(vpk.map.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick))
            {
                s.pending_open_path = vpk.dir_vpk;
                ImGui::CloseCurrentPopup();
                request(s, 2);
                break;
            }
    ImGui::EndChild();
    if (ImGui::Button("Cancel"))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}
void poll_vpk_open(State &s)
{
    if (s.vpk_job.valid())
    {
        if (s.vpk_job.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        auto [bsp, error] = s.vpk_job.get();
        if (s.open_requests != s.vpk_job_request)
            rsr::load_trace("editor: VPK extraction finished after a newer open request; result not opened");
        else if (error.empty() && s.editor.dirty() && s.editor.revision() != s.vpk_job_revision)
        {
            s.pending_open_path = bsp; // edited while the package was unpacked: ask before replacing those edits
            request(s, 2);
        }
        else if (!error.empty() || !map_editor_load_path(bsp, error))
        {
            s.status = error;
            if (s.start_request == s.vpk_job_request)
                starting_map_failed(s, error);
        }
    }
    if (s.pending_vpk.empty())
        return;
    auto path = std::exchange(s.pending_vpk, std::filesystem::path{});
    s.vpk_job_request = s.open_requests;
    s.vpk_job_revision = s.editor.revision();
    s.vpk_job = std::async(std::launch::async, [path] {
        map::RetailMapVpk vpk;
        std::filesystem::path bsp;
        std::string error;
        if ((!map::resolve_retail_map_vpk(path, vpk, error) || !map::extract_retail_map_vpk(vpk, bsp, error)) &&
            error.empty())
            error = "The map cannot be unpacked from " + path_text(path);
        return std::pair{bsp, error};
    });
}
// Local date and time a file was written, as "31 Dec, 14:05".
std::string saved_at(std::filesystem::file_time_type time)
{
    const auto seconds = std::chrono::system_clock::to_time_t(std::chrono::time_point_cast<std::chrono::seconds>(
        std::chrono::clock_cast<std::chrono::system_clock>(time)));
    std::tm local{};
    char text[32]{};
    if (localtime_s(&local, &seconds) || !std::strftime(text, sizeof text, "%d %b, %H:%M", &local))
        return {};
    return text;
}
void recovery_dialog(State &s)
{
    if (s.show_recovery_popup)
    {
        refresh_recovery(s);
        ImGui::OpenPopup("Older versions###Map recovery");
        s.show_recovery_popup = false;
    }
    ImGui::SetNextWindowSize({std::max(320.f, std::min(860.f, ImGui::GetIO().DisplaySize.x - 40)), 0},
                             ImGuiCond_Appearing);
    RSR_TUT_STATE("rebuild.editor.recovery_open", ImGui::IsPopupOpen("Older versions###Map recovery"));
    if (!ImGui::BeginPopupModal("Older versions###Map recovery", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    RSR_TUT_TARGET_WINDOW("rebuild.editor.recovery");
    auto &settings = text_preferences();
    if (ImGui::Checkbox("Keep older versions while I work", &settings.recovery_enabled))
        ImGui::MarkIniSettingsDirty();
    ImGui::TextUnformatted("Save one every");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderInt("##recovery-interval", &settings.recovery_seconds, 30, 900, "%d seconds"))
        ImGui::MarkIniSettingsDirty();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Saved in the background, only when the map changed. Your map files are never replaced.");
    if (ImGui::Button("Refresh"))
        refresh_recovery(s);
    if (s.recovery && ImGui::IsItemHovered())
        ImGui::SetTooltip("Read the folder again: %s", path_text(s.recovery->directory(), false).c_str());
    if (s.recovery && s.recovery->busy())
    {
        ImGui::SameLine();
        ImGui::TextUnformatted("Saving a version");
    }
    bool restore = false;
    if (ImGui::BeginChild("recovery-entries", {0, 240}, true))
    {
        ImGuiListClipper clip;
        clip.Begin(static_cast<int>(s.recovery_entries.size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                const auto &entry = s.recovery_entries[std::size_t(i)];
                std::string name = entry.source.empty()
                                       ? "Untitled map"
                                       : entry.source.substr(entry.source.find_last_of("/\\") == std::string::npos
                                                                 ? 0
                                                                 : entry.source.find_last_of("/\\") + 1);
                name += "   " + saved_at(entry.modified);
                ImGui::PushID(i);
                if (ImGui::Selectable(name.c_str(), s.recovery_selection == i, ImGuiSelectableFlags_AllowDoubleClick))
                {
                    s.recovery_selection = i;
                    restore = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
                }
                if (ImGui::IsItemHovered())
                {
                    ImGui::BeginTooltip();
                    ImGui::PushTextWrapPos(450);
                    ImGui::TextWrapped("%s", entry.source.empty() ? "This map was never saved" : entry.source.c_str());
                    ImGui::TextWrapped("Kept as %s", filename(entry.file).c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::EndTooltip();
                }
                ImGui::PopID();
            }
    }
    ImGui::EndChild();
    if (!s.recovery_message.empty())
        ImGui::TextWrapped("%s", s.recovery_message.c_str());
    const bool selected = s.recovery_selection >= 0 && std::size_t(s.recovery_selection) < s.recovery_entries.size();
    ImGui::BeginDisabled(!selected || (s.recovery && s.recovery->busy()));
    restore |= ImGui::Button("Open as a new map");
    if (restore && selected && !(s.recovery && s.recovery->busy()))
    {
        s.pending_recovery = s.recovery_entries[std::size_t(s.recovery_selection)];
        ImGui::CloseCurrentPopup();
        request(s, 3);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Close"))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}
void paint_mode(State &s, bool active)
{
    if (active)
        activate_authoring(s, AuthoringMode::None);
    s.paint_mode = active;
    if (active)
    {
        s.sculpt_mode = false;
        s.drag = {};
        s.drag_axis = -1;
    }
    s.status = active ? "Face paint: click a face" : "Select mode";
}
} // namespace map_editor_detail

} // namespace rsr

// ReBuild's point-entity marker for other modules (rsr/map_entity_marker.hpp): the same marker_style, marker_model and
// marker_arrow_segments the viewport build uses, so a marker looks the same wherever it is shown.
#include "foundation/map_entity_marker.hpp"
namespace rsr::map
{
EntityMarker entity_marker(const std::string &cls, std::span<const std::pair<std::string, std::string>> keys,
                           double size)
{
    using namespace map_editor_detail;
    static std::mutex lock;
    static MarkerDefaultsCache cache;
    Entity e;
    for (const auto &[key, value] : keys)
        e.set_property(key, value);
    e.set_property("classname", cls);
    MarkerStyle style;
    {
        std::lock_guard guard(lock);
        style = marker_style(cache, e, cls, size > 0 ? size : ViewEffects{}.marker_size);
    }
    EntityMarker out;
    out.color = {style.color.x, style.color.y, style.color.z};
    out.mins = {style.mins.x, style.mins.y, style.mins.z};
    out.maxs = {style.maxs.x, style.maxs.y, style.maxs.z};
    out.angles = {style.angles.x, style.angles.y, style.angles.z};
    out.oriented = style.oriented;
    out.region = style.region;
    if (!style.region)
        out.model = marker_model(style);
    if (style.oriented)
        for (const auto &s : marker_arrow_segments((style.mins + style.maxs) * .5, style))
            out.arrow.push_back({std::array<double, 3>{s[0].x, s[0].y, s[0].z}, {s[1].x, s[1].y, s[1].z}});
    out.label = marker_label_text(e, cls);
    return out;
}
std::array<double, 3> entity_marker_outline(const std::array<double, 3> &color)
{
    /* build_scene's point-marker outline: a shade of the marker colour (map_editor_document.cpp brush outline). */
    const double k = map_editor_detail::marker_outline_shade;
    return {color[0] * k, color[1] * k, color[2] * k};
}
} // namespace rsr::map
