// Private to the map editor translation units (map_editor*.cpp): the shared types, state and declarations.
// Generated from the former single map_editor.cpp translation unit; keep declaration order.
#pragma once
#ifndef NOMINMAX

#define NOMINMAX

#endif

#include <bit>

#include <iostream>

#include "foundation/rb_entity_schema_s3.hpp"

#include "formats/map_entity_output.hpp"

#include "map_property_sheet.hpp"
#include "map_world_index.hpp"

#include "foundation/rb_entity_schema_s3.hpp"

#include "foundation/rb_entity_schema_s3.hpp"

#include <iterator>

#include <type_traits>

#include <unordered_map>

#include "foundation/alloc_trace.hpp"
#include "foundation/load_trace.hpp"

#include "map_portal_vis.hpp"

#include "foundation/model_material_indexed.hpp"

#include "engine/texture_gpu.hpp"

#include "formats/ui_preview.hpp"

#include "modules/ReBuild/map_gpu_profile.hpp"

#include "formats/settings.hpp"

#include "modules/ReBuild/map_editor_panels.hpp"
#include "modules/ReBuild/map_terrain_blend.hpp"

#include "engine/ui_command_palette.hpp"

#include "engine/ui_kit.hpp"
#include "modules/ReBuild/map_number_fields.hpp"
#include "engine/ui_panes.hpp"

#ifndef WIN32_LEAN_AND_MEAN

#define WIN32_LEAN_AND_MEAN

#endif

#include "modules/ReBuild/map_npc_authoring_ui.hpp"
#include "formats/asset_locator.hpp"
#include "map_empty_map.hpp"
#include "map_reference_map.hpp"
#include "formats/map_guard_duty.hpp"
#include "formats/map_npc_authoring.hpp"
#include "formats/map_path_eval.hpp"

#include "modules/ReBuild/map_ai_graph_inspect_ui.hpp"

#include "formats/rb_ai_navigation.hpp"
#include "formats/rb_triggers_script.hpp"

#include "modules/ReBuild/map_ai_graph_entities.hpp"

#include <unordered_map>

#include "modules/ReBuild/map_gameplay_surface_ui.hpp"

#include "modules/ReBuild/map_face_edit.hpp"
#include "modules/ReBuild/map_brush_shape_edit.hpp"

#include "modules/ReBuild/map_geometry_transform_ui.hpp"

#include "modules/ReBuild/map_zipline_ui.hpp"

#include "formats/map_audio_entities.hpp"

#include "modules/ReBuild/map_skybox_ui.hpp"

#include "modules/ReBuild/map_skybox_workflow.hpp"

#include "modules/ReBuild/map_sky_presets.hpp"

#include "rapidjson/document.h"

#include "rapidjson/prettywriter.h"

#include "rapidjson/stringbuffer.h"

#include "modules/ReBuild/map_bsp_import.hpp"

#include "modules/ReBuild/map_import_lighting.hpp"

#include "formats/map_environment_lights.hpp"

#include "formats/color_lut.hpp"

#include "modules/ReBuild/map_environment_compiled.hpp"

#include "foundation/map_vpk_source.hpp"

#include "map_editor_quick_presets.hpp"

#include "rb_job_watch.hpp"

#include "formats/rpak.hpp"

#include "modules/ReBuild/map_terrain_hydraulic.hpp"

#include "modules/ReBuild/map_marquee.hpp"

#include "modules/ReBuild/map_multi_select.hpp"

#include "modules/ReBuild/map_typed_value.hpp"

#include "modules/ReBuild/map_view_memory.hpp"

#include "foundation/keybindings.hpp"

#include "modules/ReBuild/map_keybindings.hpp"

#include "modules/ReBuild/map_gizmo_ui.hpp"

#include "modules/ReBuild/map_recent_projects.hpp"
#include "modules/ReBuild/map_starting_map.hpp"

#include "modules/ReBuild/map_scene_history.hpp"

#include "foundation/core.hpp"

#include "foundation/rb_profile.hpp"

#include "modules/ReBuild/map_brush_primitives_ui.hpp"

#include "modules/ReBuild/map_face_surface_ui.hpp"

#include "modules/ReBuild/map_brush_groups.hpp"

#include "formats/map_terrain_material_paint.hpp"

#include "modules/ReBuild/map_prop_scatter_ui.hpp"

#include "modules/ReBuild/map_viewport_occlusion.hpp"

#include "modules/ReBuild/map_particle_preview.hpp"

#include "modules/ReBuild/map_move_targets.hpp"

#include "modules/ReBuild/map_move_snap.hpp"

#include "modules/ReBuild/map_move_collide.hpp"

#include "modules/ReBuild/map_trigger_placement.hpp"

#include "formats/map_material_audit.hpp"

#include "modules/ReBuild/map_terrain_stitch.hpp"

#include "modules/ReBuild/map_terrain_preview_lod.hpp"

#include "modules/ReBuild/map_cover_candidates_ui.hpp"

#include "modules/ReBuild/map_baked_scene_ui.hpp"

#include "formats/map_trigger_designer.hpp"

#include "modules/ReBuild/map_brush_clip.hpp"

// Original ReSource map authoring workspace. No Radiant implementation is used.
#define NOMINMAX

#define WIN32_LEAN_AND_MEAN

#include <windows.h>

#include <commdlg.h>

#include <d3d11.h>

#include <d3d11_1.h>

#include "modules/ReBuild/map_apex_lightprobes.hpp"

#include <d3dcompiler.h>

#include <wrl/client.h>

#include "formats/map_editor.hpp"

#include "engine/map_asset_preview.hpp"

#include "formats/map_material_roles.hpp"

#include "foundation/universal.hpp"

#include "foundation/map_asset_browser.hpp"
#include "engine/map_picker_tile.hpp"

#include "formats/map_model_thumbnails.hpp"

#include "formats/map_model_thumbnails.hpp"

#include "foundation/thumbnail_view.hpp"

#include "formats/animation_preview.hpp"

#include "modules/ReBuild/map_particle_preview.hpp"

#include "engine/map_graphics_device.hpp"

namespace map_editor_detail
{

inline std::chrono::steady_clock::time_point g_stream_deadline{};
inline void stream_frame_begin(bool loading)
{
    static const long long us = [] {
        const char *v = rsr::env_setting("RSR_STREAM_BUDGET_US");
        const long long n = v ? std::atoll(v) : 0;
        return n > 0 ? n : 450ll;
    }();
    g_stream_deadline = loading ? std::chrono::steady_clock::time_point{}
                                : std::chrono::steady_clock::now() + std::chrono::microseconds(us);
}
inline double stream_left_ms(double unbounded_ms)
{
    if (g_stream_deadline == std::chrono::steady_clock::time_point{})
        return unbounded_ms;
    return std::max(
        .05, std::chrono::duration<double, std::milli>(g_stream_deadline - std::chrono::steady_clock::now()).count());
}
inline double g_f3p[6]{}, g_f3c[6]{}; /*F3TMP*/
/* RSR_F3_STATS only: per-mesh prop submission timing; otherwise no clock reads in the prop draw loop */
inline std::chrono::steady_clock::time_point f3_now()
{
    static const bool on = rsr::env_setting("RSR_F3_STATS") != nullptr;
    return on ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
}
struct StallTimer
{
    const char *name;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    ~StallTimer()
    {
        static const bool on = rsr::env_setting("RSR_STALL_TRACE") != nullptr;
        if (!on)
            return;
        static const double limit = [] {
            const char *v = rsr::env_setting("RSR_STALL_TRACE_MS");
            const double x = v ? std::atof(v) : 0.;
            return x > 0 ? x : 2.;
        }();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (ms > limit)
            rsr::load_trace(std::string("stall: ") + name + " " + std::to_string(ms) + " ms");
    }
};
inline void stall_note(const char *what)
{
    static const bool on = rsr::env_setting("RSR_STALL_TRACE") != nullptr;
    if (on)
        rsr::load_trace(std::string("note: ") + what);
}
} // namespace map_editor_detail
using namespace map_editor_detail;

namespace ui_create_trace
{

bool after_load();
inline DWORD ui_thread = 0;
inline void *originals[24]{};
inline const char *kind(int slot)
{
    switch (slot)
    {
    case 11:
        return "InputLayout";
    case 12:
        return "VertexShader";
    case 13:
    case 14:
        return "GeometryShader";
    case 15:
        return "PixelShader";
    case 16:
        return "HullShader";
    case 17:
        return "DomainShader";
    case 18:
        return "ComputeShader";
    case 20:
        return "BlendState";
    case 21:
        return "DepthStencilState";
    case 22:
        return "RasterizerState";
    case 23:
        return "SamplerState";
    default:
        return "?";
    }
}
template <int Slot, class F> struct Hook;
template <int Slot, class C, class... A> struct Hook<Slot, HRESULT (STDMETHODCALLTYPE C::*)(A...)>
{
    static HRESULT STDMETHODCALLTYPE call(C *self, A... a)
    {
        const auto start = std::chrono::steady_clock::now();
        const HRESULT hr = reinterpret_cast<HRESULT(STDMETHODCALLTYPE *)(C *, A...)>(originals[Slot])(self, a...);
        if (GetCurrentThreadId() == ui_thread)
        {
            const double ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            rsr::load_trace(std::string(after_load() ? "ui-create: " : "ui-create-loading: ") + kind(Slot) + " " +
                            std::to_string(ms) + " ms");
        }
        return hr;
    }
    static void install(void **table)
    {
        originals[Slot] = table[Slot];
        table[Slot] = reinterpret_cast<void *>(&call);
    }
};
inline void install(ID3D11Device *device)
{
    static const bool on = rsr::env_setting("RSR_STALL_TRACE") != nullptr;
    if (!on || !device || ui_thread)
        return;
    ui_thread = GetCurrentThreadId();
    void **table = *reinterpret_cast<void ***>(device);
    DWORD old = 0;
    if (!VirtualProtect(table + 11, 13 * sizeof(void *), PAGE_READWRITE, &old))
        return;
    Hook<11, decltype(&ID3D11Device::CreateInputLayout)>::install(table);
    Hook<12, decltype(&ID3D11Device::CreateVertexShader)>::install(table);
    Hook<13, decltype(&ID3D11Device::CreateGeometryShader)>::install(table);
    Hook<14, decltype(&ID3D11Device::CreateGeometryShaderWithStreamOutput)>::install(table);
    Hook<15, decltype(&ID3D11Device::CreatePixelShader)>::install(table);
    Hook<16, decltype(&ID3D11Device::CreateHullShader)>::install(table);
    Hook<17, decltype(&ID3D11Device::CreateDomainShader)>::install(table);
    Hook<18, decltype(&ID3D11Device::CreateComputeShader)>::install(table);
    Hook<20, decltype(&ID3D11Device::CreateBlendState)>::install(table);
    Hook<21, decltype(&ID3D11Device::CreateDepthStencilState)>::install(table);
    Hook<22, decltype(&ID3D11Device::CreateRasterizerState)>::install(table);
    Hook<23, decltype(&ID3D11Device::CreateSamplerState)>::install(table);
    VirtualProtect(table + 11, 13 * sizeof(void *), old, &old);
}
} // namespace ui_create_trace

#include "engine/map_viewport_shadow.hpp"
#include "formats/map_animated_props.hpp"
#include <numbers>

#include "engine/map_viewport_source.hpp"

#include "modules/ReBuild/map_cubemap.hpp"

#include "formats/map_authoring_tools.hpp"

#include "modules/ReBuild/map_water_document.hpp"

#include "modules/ReBuild/map_water_edit_ui.hpp"

#include "modules/ReBuild/map_water_preview.hpp"

#include "modules/ReBuild/map_baked_preview_ui.hpp"

#include "formats/map_document.hpp"

#include "formats/map_annotations.hpp"

#include "modules/ReBuild/map_entity_io_partition.hpp"

#include "map_spawn_tower.hpp"

#include "foundation/rb_entity_schema_s3.hpp"

#include "rb_entity_class_groups.hpp"

#include "formats/map_project_io.hpp"

#include "modules/ReBuild/map_recovery.hpp"

#include "formats/map_compile_panel.hpp"

#include "modules/ReBuild/map_mod_package_panel.hpp"

#include "foundation/map_material_binding.hpp"

#include "modules/ReBuild/map_blender_bridge.hpp"

#include "modules/ReBuild/map_scene_cache.hpp"

#include "imgui.h"

#include "engine/preview_canvas_input.hpp"

#include "modules/ReBuild/map_panel_ui.hpp"

#include "imgui_internal.h"
#include "foundation/ui_tutorial.hpp"

#include <charconv>

#include <span>

#include <tuple>

#include <cfloat>

#include <map>

#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>

#include <array>

#include <cmath>

#include <cstdio>

#include <filesystem>

#include <fstream>

#include <memory>

#include <limits>

#include <set>

#include <numeric>

#include <optional>

#include <sstream>

#include <locale>

#include <unordered_set>

#include <random>

#include <utility>

#include <chrono>

#include <atomic>

#include <future>

#include <mutex>

#include <functional>

#include <deque>

#include <condition_variable>


#include <thread>

#include <stdexcept>

#include <map>

#include "engine/map_native_shader.hpp"

#include "modules/ReBuild/map_particle_viewport.hpp"

#include "engine/shader_compile_cache.hpp"

#include "engine/effect_thumbnails.hpp"

#include "engine/texture_streaming.hpp"

#include "map_parallel.hpp"
#include "foundation/map_parallel_sort.hpp"

namespace rsr
{

namespace map_editor_detail
{

using namespace map;
using Microsoft::WRL::ComPtr;
struct Vertex
{
    float x, y, z, r, g, b, selected, nx, ny, nz, u, v;
    std::array<float, 4> weights{1, 0, 0, 0};
};
static_assert(sizeof(Vertex) == 64);
// Vertices one viewport vertex buffer can hold on the active device (D3D11 resource-size rule: max(128 MiB, 25% of
// dedicated VRAM), ByteWidth a UINT). Starts at the rule's device-independent floor; the viewport refreshes it from its
// device. Largest single buffer the device guarantees (D3D11 resource size: max(A MB, min(B*VRAM, C MB))). World
// geometry is paged by it (world_page_corners), so it bounds one page, never the map.
inline std::atomic<std::uint64_t> viewport_buffer_bytes{std::uint64_t(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM) *
                                                 1024 * 1024};
constexpr std::size_t viewport_light_limit =
    environment_lights::shader_light_capacity;
std::size_t editor_cache_budget();
// Writes the keys the entity schema lists for placing this class (class_keys rows with a "value").
// Game install layout (foundation/profiles/install-roles.json "layout"): RPak folders and extensions, frontend VPKs, loading
// spinner assets.
struct GameInstallLayout
{
    std::vector<std::string> rpak_directories, rpak_extensions, shared_rpaks, frontend_vpks, loading_spinners;
};
const GameInstallLayout &game_install_layout();
bool clip_to_near(Vec3 &a, Vec3 &b, double za, double zb, double near_plane);
// Static-prop fade rules of the target engine (formats/profiles/formats/rbsp47.json "static_prop_fade").
struct StaticPropFadeProfile
{
    bool present{};
    std::uint32_t no_forced_fade_flag{};
    double no_fade_distance{}, default_min{}, default_scale{}, floor{}, no_fade_gather_scalar{1};
};
const StaticPropFadeProfile &static_prop_fade_profile();
void apply_placement_keys(Entity &e);
using ViewportLight = environment_lights::Light;
struct LightConstants
{
    std::array<std::array<float, 4>, viewport_light_limit> position_intensity{}, colors{}, axes{}, shapes{};
    std::array<std::uint32_t, 4> count{};
};
static_assert(sizeof(LightConstants) == 2064);
struct RenderChunk
{
    std::array<float, 4> low{}, high{}, lod_center_radius{};
    std::array<std::uint32_t, 4> draw{};
};
static_assert(sizeof(RenderChunk) == 64);
struct CullingStats
{
    std::size_t visible_chunks{}, total_chunks{}, submitted_triangles{}, total_triangles{};
    bool ready{};
};
struct Triangle
{
    Vec3 a, b, c;
    ObjectId id;
    std::size_t face_index{std::numeric_limits<std::size_t>::max()};
    bool trigger_volume{};
    bool mesh_face{};
    std::uint8_t reserved[6]{};
};
const std::string &terrain_draw_material(const TerrainMesh &terrain, std::size_t material_slot);
const std::string &terrain_triangle_material(const TerrainMesh &terrain, const TerrainTriangle &triangle);
std::vector<std::array<double, 2>> terrain_projection_sizes(const TerrainMesh &terrain);
// The layers a triangle draws with and the number of their material run.
TerrainTriangleLayers terrain_draw_layers(const TerrainMesh &terrain, const std::array<TerrainLayerWeights, 3> &corners);
std::size_t terrain_run_key(const TerrainTriangleLayers &pair, std::size_t layers);
std::size_t terrain_run_keys(const TerrainMesh &terrain);
struct FaceOutline
{
    ObjectId brush_id;
    std::size_t face_index;
    std::vector<Vec3> points;
};
struct PickNode
{
    Vec3 low{}, high{};
    std::uint32_t left{}, right{}, begin{}, count{};
};
// Picking tree over the instanced props' bounding spheres (pick_surface's prop pass), built off the UI thread from a
// snapshot of props [0, covered). Slots rewritten in place since the snapshot are listed in `loose` (with the mutation
// epoch) and tested linearly with the slots appended after it; a finished rebuild keeps only the entries newer than its
// snapshot. Rebuilt in the background once the linear part outweighs the tree (a ratio of its size, no fixed count).
struct PropPickTree
{
    std::vector<PickNode> nodes;
    std::vector<std::uint32_t> items;
    std::size_t covered{};
    std::uint64_t epoch{};
};
struct PropPickState
{
    struct Job
    {
        std::atomic<bool> done{false};
        std::shared_ptr<const PropPickTree> result;
    };
    std::shared_ptr<const PropPickTree> tree;
    std::shared_ptr<Job> job;
    std::uint64_t job_epoch{}, epoch{};
    std::vector<std::pair<std::uint32_t, std::uint64_t>> loose; // (prop slot, epoch of the rewrite)
};
struct TerrainRange
{
    std::size_t first{}, count{};
    bool selected{};
    ObjectId id{};
    std::size_t solid_first{};
    std::vector<std::uint32_t> source_vertices;
    std::size_t lod_source{}, lod_rendered{}; // triangles counted into State::terrain_lod_source/rendered
};
struct MaterialKey
{
    std::string name;
    std::uint64_t guid{};
    std::array<std::string, 3> layers;
    bool decal{};
    bool blend{}; // painted pair: `name` is the layer on top (its amount is the first vertex weight), layers[0] the base
    bool operator==(const MaterialKey &) const = default;
};
struct MaterialRange
{
    std::size_t first{}, count{};
    MaterialKey material;
    std::uint32_t lod_code{UINT_MAX};
};
struct ModelLodGroup
{
    Vec3 center;
    float radius{};
    unsigned maximum{};
};
struct SolidObjectRange
{
    std::size_t first{}, count{};
    ObjectId id{};
};
// Instanced static/dynamic prop: rows are the 3x4 local->world matrix
// (rotation*scale | origin). Model geometry is shared per distinct model.
struct PropInstance
{
    std::array<float, 12> rows{};
    std::array<float, 4> sphere{};
    std::array<float, 3> local_low{}, local_high{};
    float scale_squared{1}, fade_squared{0},
        gather_inv{0}; /* retail static-prop fade distance squared (0 = never) and gather weight (no-fade scalar /
                          bounds diagonal squared, 0 = never rejected) */
    ObjectId id{};
    std::uint32_t model{}, lighting{};
    bool selected{};
    mutable bool screen{};
    std::uint32_t portal_id{map::portal::none}; /* host of apex_screen RUI markers (_resource_prop_kind=rui_screen); set
                                                   by prop_probe_compute */
};
struct PropInstanceGpu
{
    std::array<float, 12> rows;
    std::array<float, 4> extra;
};
static_assert(sizeof(PropInstanceGpu) == 64);
// Prop culling grid of one prop set, precomputed by the background build (BuildJob) for Canvas::build_prop_grid.
struct PropGridData
{
    std::vector<std::uint32_t> items, start;
    std::vector<std::array<float, 6>> bounds;
    std::uint64_t serial{~std::uint64_t{0}};
    std::size_t count{};
    std::vector<char> selected;
    std::vector<float> fade;
    // Cell layout (for extend_prop_grid) and the prop count it was sized for.
    double lx{}, ly{}, sx{}, sy{};
    std::uint32_t nx{}, ny{};
    std::size_t layout_count{};
};
// About 64 props per cell (XY), at most 256x256 cells; out.serial is left to the caller.
inline void compute_prop_grid(const std::vector<PropInstance> &props, PropGridData &out)
{
    const std::size_t n = props.size();
    out.count = n;
    double lx = 1e300, ly = 1e300, hx = -1e300, hy = -1e300;
    for (const auto &prop : props)
    {
        lx = std::min(lx, double(prop.sphere[0]));
        ly = std::min(ly, double(prop.sphere[1]));
        hx = std::max(hx, double(prop.sphere[0]));
        hy = std::max(hy, double(prop.sphere[1]));
    }
    const double ex = n ? std::max(1., hx - lx) : 1., ey = n ? std::max(1., hy - ly) : 1.;
    const double cell = std::max(64., std::sqrt(ex * ey / std::max<double>(1., double(n) / 64.)));
    const auto nx = std::uint32_t(std::clamp(std::ceil(ex / cell), 1., 256.)),
               ny = std::uint32_t(std::clamp(std::ceil(ey / cell), 1., 256.));
    const double sx = nx / ex, sy = ny / ey;
    out.lx = lx;
    out.ly = ly;
    out.sx = sx;
    out.sy = sy;
    out.nx = nx;
    out.ny = ny;
    out.layout_count = n;
    auto cell_of = [&](const PropInstance &prop) {
        const auto x = std::uint32_t(std::clamp((double(prop.sphere[0]) - lx) * sx, 0., double(nx - 1))),
                   y = std::uint32_t(std::clamp((double(prop.sphere[1]) - ly) * sy, 0., double(ny - 1)));
        return y * nx + x;
    };
    const std::size_t cells = std::size_t(nx) * ny;
    out.start.assign(cells + 1, 0);
    out.bounds.assign(cells, {FLT_MAX, FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX, -FLT_MAX});
    std::vector<std::uint32_t> where(n);
    for (std::size_t i = 0; i < n; ++i)
    {
        const auto &prop = props[i];
        const auto c = cell_of(prop);
        where[i] = c;
        ++out.start[c + 1];
        auto &b = out.bounds[c];
        const float r = prop.sphere[3];
        for (int k = 0; k < 3; ++k)
        {
            b[k] = std::min(b[k], prop.sphere[k] - r);
            b[k + 3] = std::max(b[k + 3], prop.sphere[k] + r);
        }
    }
    for (std::size_t c = 0; c < cells; ++c)
        out.start[c + 1] += out.start[c];
    out.items.resize(n);
    {
        std::vector<std::uint32_t> cursor(out.start.begin(), out.start.end() - 1);
        for (std::size_t i = 0; i < n; ++i)
            out.items[cursor[where[i]]++] = std::uint32_t(i);
    }
}
struct PortalChunks
{
    std::vector<std::uint32_t> start, ids;
    bool hidden(std::size_t i, const map::portal::Mask &mask) const
    {
        if (i + 1 >= start.size() || start[i] == start[i + 1])
            return false;
        for (auto j = start[i]; j < start[i + 1]; ++j)
            if (!mask.hidden(ids[j]))
                return false;
        return true;
    }
};
#include "map_environment_lut.inl"

struct Geometry
{
    EnvironmentLuts corrections;
    PortalChunks pre_portals;
    std::shared_ptr<const map::portal::Data> portal_data;
    std::shared_ptr<const map::ApexSkyStream> apex_sky;
    std::string lightmap_path;
    std::uint64_t vertex_serial{};
    // Worker-precomputed render data (BuildJob); the canvas takes them on its first upload. Keyed on prop_serial /
    // vertex_serial.
    mutable PropGridData prop_grid;
    mutable std::vector<map::NativeTangent> solid_tangents;
    mutable std::uint64_t solid_tangents_serial{};
    mutable std::vector<std::uint64_t> vertex_block_hashes;
    mutable std::uint64_t
        vertex_block_hashes_serial{}; // block hashes: worker-computed per 3072-vertex upload block (solid+lines), kept
                                      // current by selection marks; nonzero: positions/normals/uvs of solid are fixed
                                      // for this serial (build()); 0 = unknown
    std::size_t model_triangles{}, model_instances{}, model_pending{}, model_budget_deferred{};
    std::unordered_set<ObjectId> deferred_models, lod_terrains;
    std::vector<ModelLodGroup> model_lods;
    std::vector<MoveSnapBounds> object_bounds;
    std::vector<SolidObjectRange> line_objects, solid_objects, hidden_solid;
    // Object id -> its positions in object_bounds, solid/line ranges, terrain ranges, lights and props, sorted by id
    // (geometry_id_index in map_editor_document.cpp: built on the build worker, rebuilt when the vectors it was taken
    // from changed). Edits and selection changes touch only the ids involved instead of walking every object.
    struct IdSlot
    {
        ObjectId id{};
        std::size_t index{};
        std::uint8_t kind{};
    };
    mutable std::vector<IdSlot> id_index;
    mutable std::array<std::size_t, 7> id_index_sizes{~std::size_t{}, ~std::size_t{}, ~std::size_t{}, ~std::size_t{},
                                                      ~std::size_t{}, ~std::size_t{}, ~std::size_t{}};
    mutable std::uint64_t id_index_serial{};
    // Expanded selection (selected ids plus the brushes of selected entities, sorted) whose flags this geometry
    // carries; trusted only while serial and sizes still match (selection_changed applies differences against it).
    std::vector<ObjectId> selection_applied;
    std::uint64_t selection_applied_serial{};
    std::array<std::size_t, 7> selection_applied_sizes{};
    bool selection_applied_valid{};
    mutable std::vector<RenderChunk> pre_chunks;
    mutable std::vector<MaterialKey> pre_chunk_materials;
    std::vector<std::pair<std::size_t, std::size_t>> pre_chunks_hidden;
    std::uint64_t pre_chunks_serial{};
    std::vector<MaterialRange> material_ranges;
    std::vector<std::string> asset_warnings;
    std::unordered_set<ObjectId> surface_ids;
    std::unordered_set<std::string> requested_materials;
    std::unordered_map<std::string, std::uint64_t> material_guids;
    std::vector<ViewportLight> lights;
    std::size_t omitted_lights{}, invalid_lights{};
    std::unordered_set<ObjectId> invalid_light_ids; // the entities counted in invalid_lights (kept by a splice)
    ImportLighting map_light;
    scene_cache::Array<PickNode> pick_nodes;
    scene_cache::Array<std::uint32_t> pick_indices;
    std::vector<FaceOutline> faces;
    // Lazy brush id -> first FaceOutline index (a brush's faces are contiguous; `faces` is written only by the build).
    // Built on the UI thread on first face lookup; face_first_count guards against a faces vector of another size.
    mutable std::unordered_map<ObjectId, std::uint32_t> face_first;
    mutable std::size_t face_first_count = SIZE_MAX;
    const FaceOutline *find_face(ObjectId brush, std::size_t face_index) const
    {
        if (face_first_count != faces.size())
        {
            face_first.clear();
            face_first.reserve(surface_ids.size());
            for (std::size_t i = faces.size(); i-- > 0;)
                face_first[faces[i].brush_id] = std::uint32_t(i);
            face_first_count = faces.size();
        }
        const auto it = face_first.find(brush);
        if (it == face_first.end())
            return nullptr;
        for (auto i = std::size_t(it->second); i < faces.size() && faces[i].brush_id == brush; ++i)
            if (faces[i].face_index == face_index)
                return &faces[i];
        return nullptr;
    }
    std::vector<TerrainRange> terrain_ranges;
    scene_cache::Array<Vertex> solid;
    std::vector<Vertex> lines;
    std::size_t scene_line_vertices{};
    // {first, count} of the point-marker vertices in solid and lines (one contiguous, Morton-ordered run each). Render
    // chunks wholly inside them are tagged (RenderChunk::lod_center_radius[3] < 0) so marker_distance is applied per
    // frame by the chunk cull instead of by rebuilding the scene when the camera moves.
    std::pair<std::size_t, std::size_t> marker_solid{}, marker_lines{};
    // Per-object splice (apply_incremental_edit, research/rebuild_splice_design.md). The build leaves zeroed spare
    // vertices at the end of solid ([solid.size() - solid_spare, solid.size())) and of the scene lines
    // ([scene_line_vertices - line_spare, scene_line_vertices)); no material range or chunk covers them. An edit of
    // brushes, terrains or markers rebuilds only the changed objects, collapses their old vertices in place and writes
    // the new ones into the spare (grown geometrically when exhausted). Marker runs written there are listed in the
    // spliced spans (ascending) so their chunks keep the per-frame marker distance; splice_chunks are the render chunks
    // of every spliced range since the build (the canvas appends the ones it has not taken).
    std::size_t solid_spare{}, line_spare{};
    // Splice garbage since the full build: collapsed (tombstoned) solid and scene-line vertices, and whether a spare
    // stream had to grow. update_build compacts (a background full build) once the garbage outgrows the slack the
    // spare rule (splice_spare) gives the live streams.
    std::size_t splice_dead{};
    bool splice_grown{};
    std::vector<std::pair<std::size_t, std::size_t>> marker_solid_spliced, marker_lines_spliced;
    std::vector<RenderChunk> splice_chunks;
    std::vector<MaterialKey> splice_chunk_materials;
    std::uint64_t splice_serial{};
    // Contiguous pick-triangle runs per object ({first, count, id}; Geometry id index kind IdTriangle).
    std::vector<SolidObjectRange> triangle_objects;
    // Relational overlays: lines drawn from several objects (node links, audio guides, zipline ropes and pairs), each
    // kind one line range built over the whole document. ids and names are what the kind read (participants, resolved
    // targets, the names it looked up): an edit that reaches them reruns only that kind into the line spare
    // (apply_incremental_edit); per-object overlays are ordinary per-entity line objects. failed: the last run found
    // the document invalid for it (any edit reruns it).
    struct RelationalOverlay
    {
        std::size_t first{}, count{};
        std::unordered_set<ObjectId> ids;
        std::unordered_set<std::string> names;
        bool failed{};
        // The failure has a document-wide cause (link gate, trigger staging), so any structural or linked edit can
        // change it; otherwise only the overlay's own entities (ids) can.
        bool failed_global{};
        // Zipline pairs: the document-wide link gate of inspect_zipline_pairs kept per entity (link_guid
        // definitions), so an edit of an entity that only carries links reruns the overlay only when it can change
        // the result.
        std::unordered_map<ObjectId, std::vector<std::uint64_t>> link_guids;
        std::unordered_map<std::uint64_t, std::uint32_t> link_definitions;
    };
    std::array<RelationalOverlay, 4> relational;
    std::unordered_set<ObjectId> correction_ids; // color_correction entities (Geometry::corrections, re-collected)
    PlacedEffects placed_effects;                // particle systems, sprites and beams (map_particle_viewport.hpp)
    // Editor ground grid snap step (0 hides it); rendered procedurally over the whole plane up to the far plane.
    float background_grid{};
    static constexpr double background_grid_height = -.125;
    scene_cache::Array<Triangle> triangles;
    Vec3 low{}, high{};
    bool selected = false;
    std::vector<PropInstance> props;
    mutable PropPickState prop_pick; // pick tree over props (prop_pick_touched marks in-place rewrites)
    std::vector<std::string> prop_model_names;
    std::vector<std::string> prop_model_keys; // per slot: its prop_model_index key (path, bodygroups, motion)
    std::vector<std::shared_ptr<const ModelPreview>> prop_models;
    std::vector<unsigned char> prop_model_screen;
    std::uint64_t prop_serial{}; /* transform-only edits keep prop_serial: prop_transform_serial advances from
                                    prop_transform_from, prop_moved lists the slots */
    std::uint64_t prop_transform_serial{}, prop_transform_from{};
    std::vector<std::uint32_t> prop_moved;
    std::uint64_t prop_append_from_serial{};
    std::size_t prop_append_from_count{}; /* last append_arrived_props step: serial/count it extended (Canvas grid
                                             extends incrementally) */
    std::uint64_t prop_append_base{};
    std::size_t prop_append_base_count{}; /* streamed appends since prop_serial==prop_append_base left props[0,count)
                                             untouched */
    std::unordered_set<ObjectId> filtered;
    struct MarkerLabel
    {
        Vec3 position;
        std::string text;
        ObjectId id{};
        std::optional<Vec3> color{}; // color of the entity type
    };
    std::vector<MarkerLabel> marker_labels; /* screen-space classname/targetname labels of drawn markers and triggers */
    // See-through faces of the volumes of a type with a fill (entity-previews.json type_colors), 3 corners a triangle.
    struct VolumeFill
    {
        ObjectId id{};
        Vec3 color;
        float opacity{};
        std::vector<Vec3> corners;
        bool selected{}; // follows the move preview, like the selected vertices
    };
    std::vector<VolumeFill> volume_fills;
    std::uint64_t volume_fill_serial{}; // new after every change of volume_fills
    void volume_fills_changed()
    {
        static std::atomic<std::uint64_t> serial{0};
        volume_fill_serial = ++serial;
    }
    bool props_hidden{};
    std::shared_ptr<const map::ApexLightProbeSet> probes;
    std::vector<map::ModelInstanceGpu> prop_lighting;
    std::vector<std::uint32_t> prop_lighting_group;
    std::unordered_map<std::uint64_t, std::uint32_t> prop_lighting_group_index;
    // Import and edit code retain class metadata. Both draw paths use the actual record index.
    // Class zero is the default.
    std::vector<std::uint32_t> prop_lighting_rep{0}, prop_lighting_rep_order{UINT32_MAX};
    std::uint32_t prop_lighting_class(std::uint32_t slot) const
    {
        const auto c = slot < prop_lighting_group.size() ? prop_lighting_group[slot] : 0u;
        return c < prop_lighting_rep.size() ? prop_lighting_rep[c] : 0u;
    }
    std::unordered_set<ObjectId> sky_props;
    std::vector<std::uint32_t> sky_prop_indices;
    std::uint64_t
        sky_props_serial{}; /* poll_build install fast path: 128-bit hashes of props / prop_lighting per kPropHashRange
                               items, computed on the build worker. Trusted only while valid and data, serials and
                               counts still match (counts may only grow: streamed appends keep the prefix); every
                               in-place prop mutation (selection, incremental transforms) clears valid. */
    struct PropHashes
    {
        bool valid{};
        const void *props_data{};
        const void *light_data{};
        std::size_t props{}, lights{};
        std::uint64_t serial{}, transform_serial{};
        std::vector<std::array<std::uint64_t, 2>> prop_ranges, light_ranges;
    } prop_hash;
    // Instanced-prop bookkeeping for incremental asset arrival (append_arrived_props): model name -> prop_models slot,
    // and model name -> document entity indices still waiting for that model (valid while the document state is
    // unchanged).
    std::unordered_map<std::string, std::uint32_t> prop_model_index;
    std::unordered_map<std::string, std::vector<std::uint32_t>> pending_props;
    struct PendingModel
    {
        std::string name;
        bool sky;
    };
    std::vector<PendingModel> pending_order;
    std::size_t pending_cursor{};
    std::uint64_t pending_revision{}, catalog_revision{};
    bool models_unavailable{}; // a marker stands in for a model; rebuild when the package catalog changes
};
constexpr std::size_t geometry_upload_block = 3072;
// Corners per world GPU page: the device's largest buffer over the widest per-corner element, on whole upload blocks.
inline std::size_t world_page_corners()
{
    const auto widest = std::max({sizeof(Vertex), sizeof(map::NativeTangent), sizeof(std::uint32_t)});
    return std::max<std::size_t>(1, std::size_t(viewport_buffer_bytes.load() / widest / geometry_upload_block)) *
           geometry_upload_block;
}
// Structural-sharing viewport history (U1). A retired geometry is kept as the 64 KiB blocks of its large arrays that
// differ from the geometry that replaced it, plus its own small members (the retired object itself, big arrays
// released: moved, never copied). Restoring patches the displayed geometry in place (O(change)) and leaves the
// reverse delta, so undo/redo walk the chain both ways. A delta applies only to its exact base build (key plus
// vertex/prop serials); selection marks, grid and block hashes are recomputed after a restore.
struct GeometryDelta
{
    using Key = SceneGeometryHistory<std::unique_ptr<Geometry>>::Key;
    struct Array
    {
        std::size_t size{};
        std::vector<std::pair<std::size_t, std::vector<std::byte>>> blocks;
    };
    Key key, base;
    std::uint64_t base_vertex_serial{}, base_prop_serial{};
    std::unique_ptr<Geometry> kept;
    std::vector<Array> arrays;
    std::size_t bytes{};
};
inline std::uint64_t geometry_block_hash(const Geometry &g, std::size_t first, std::size_t end)
{
    std::uint64_t h = 0x9e3779b97f4a7c15ull ^ (end - first);
    const auto solid = g.solid.size();
    auto mix = [&](const Vertex *v, std::size_t n) {
        const auto *bytes = reinterpret_cast<const unsigned char *>(v);
        for (std::size_t i = 0; i < n * sizeof(Vertex); i += 8)
        {
            std::uint64_t w;
            std::memcpy(&w, bytes + i, 8);
            h = (h ^ w) * 0xff51afd7ed558ccdull;
            h ^= h >> 29;
        }
    };
    if (first < solid)
    {
        const auto stop = std::min(end, solid);
        mix(g.solid.data() + first, stop - first);
        first = stop;
    }
    if (first < end)
        mix(g.lines.data() + (first - solid), end - first);
    return h | 1;
}
// Rehashes the upload blocks overlapping [first,first+n) of the precomputed table (no-op when the table is
// absent/stale).
inline void refresh_geometry_block_hashes(const Geometry &g, std::size_t first, std::size_t n)
{
    const auto count = g.solid.size() + g.lines.size();
    if (!n || g.vertex_block_hashes.size() != (count + geometry_upload_block - 1) / geometry_upload_block)
        return;
    for (std::size_t b = first / geometry_upload_block;
         b <= (first + n - 1) / geometry_upload_block && b < g.vertex_block_hashes.size(); ++b)
        g.vertex_block_hashes[b] =
            geometry_block_hash(g, b * geometry_upload_block, std::min(count, (b + 1) * geometry_upload_block));
}
inline std::uint64_t next_prop_serial()
{
    static std::atomic<std::uint64_t> serial{};
    return ++serial;
}
bool prop_probe_compute(const Geometry &g, const Entity &entity, Vec3 origin, const PropInstance &prop,
                        map::ModelInstanceGpu &r, std::uint64_t &key);
std::uint32_t prop_probe_register(Geometry &g, const map::ModelInstanceGpu &r, std::uint64_t key, std::uint32_t order);
std::uint32_t prop_probe_record(Geometry &g, const Entity &entity, Vec3 origin, const PropInstance &prop,
                                std::uint32_t order);
unsigned prop_preview_lod(const ModelPreview &model);
std::array<Vec3, 8> prop_corners(const PropInstance &p);
struct Camera
{
    Vec3 eye{384, -512, 384};
    double yaw = 2.2142974356, pitch = -.45;
    bool custom = false;
    Vec3 custom_forward{}, custom_right{}, custom_up{};
    float projection_scale = 1.7320508f, near_plane = 1;
    Vec3 forward() const
    {
        if (custom)
            return custom_forward;
        return {cos(pitch) * cos(yaw), cos(pitch) * sin(yaw), sin(pitch)};
    }
    Vec3 right() const
    {
        if (custom)
            return custom_right;
        return {sin(yaw), -cos(yaw), 0};
    }
    Vec3 up() const
    {
        if (custom)
            return custom_up;
        return cross(right(), forward());
    }
};
bool environment_sky_view(const SkyCameraDraft &draft, const Camera &world, Camera &sky, std::string &error);
void check(HRESULT hr, const char *operation);
struct ViewEffects
{
    bool prop_fade =
        !(rsr::env_setting("RSR_PROP_FADE") &&
          *rsr::env_setting("RSR_PROP_FADE") == '0'); /* retail static-prop fade distances, size reject and budget */
    float prop_budget = float(rsr::env_setting("RSR_PROP_BUDGET") ? std::atoi(rsr::env_setting("RSR_PROP_BUDGET"))
                                                                  : 8192); /* staticProp_budget, 0 = unlimited */
    bool culling = true, model_lod = rsr::env_setting("RSR_VIEW_LOD0") == nullptr, occlusion = true,
         live_reflections = false;
    float live_reflection_hz = 1;
    unsigned live_reflection_resolution = 128;
    float prop_min_pixels = 2, prop_distance = 0;
    float render_distance = 32768, lod_pixels = 256, lod_bias = 0, mip_bias = 0;
    unsigned anisotropy = 8, shadow_resolution = 1024, model_triangle_budget = 0;
    float shadow_update_hz = 30;
    bool bloom = true, reflections = true, antialias = true, surface_grid = false, studio_shadows = false;
    float shadow_extent = 2048;
    float bloom_strength = .08f, bloom_threshold = 1.1f, reflection_strength = .3f, roughness = .35f, grid_spacing = 16,
          render_scale = 1, fly_boost = 4,
          rotate_snap_degrees = 15 /* rotate gizmo step while the snap shortcut is held */;
    bool hide_props = false, point_lights = true;
    bool map_lighting = true, map_sun_shadows = true, vertex_tint = true, lightmaps = true,
         lighting_only = rsr::env_setting("RSR_VIEW_LIGHTING_ONLY") != nullptr,
         albedo_only = rsr::env_setting("RSR_VIEW_ALBEDO_ONLY") != nullptr,
         native_shaders = !(rsr::env_setting("RSR_NATIVE_SHADERS") && rsr::env_setting("RSR_NATIVE_SHADERS")[0] == '0'),
         probe_lighting = !(rsr::env_setting("RSR_PROBE_LIGHTING") && rsr::env_setting("RSR_PROBE_LIGHTING")[0] == '0'),
         vertex_displacement =
             !(rsr::env_setting("RSR_VERTEX_DISPLACEMENT") && rsr::env_setting("RSR_VERTEX_DISPLACEMENT")[0] == '0'),
         fog = !(rsr::env_setting("RSR_FOG") && rsr::env_setting("RSR_FOG")[0] == '0'),
         projected_sky = !(rsr::env_setting("RSR_PROJECTED_SKY") && rsr::env_setting("RSR_PROJECTED_SKY")[0] == '0');
    float lightmap_scale = 8;
    float map_exposure = 1;
    float marker_distance = 0;
    float marker_size = 16; /* edge length of a point marker without authored or schema mins/maxs */
    bool temporal_aa = false;
    float taa_sharpness = 1.f;
    bool selection_tint = true; // orange fill on selected surfaces; off while a brush needs to show the surface itself
    bool operator==(const ViewEffects &) const = default;
};
// The interactive viewport defaults to temporal AA; ad-hoc renders (tests, captures) keep the exact single-sample
// default.
inline ViewEffects remembered_view_effects = [] {
    ViewEffects effects;
    effects.temporal_aa = true;
    return effects;
}();
// Camera-forward depth interval the viewport last rendered (camera near plane .. render distance). Picking, the marquee
// and ray/plane drags use this same interval, so nothing beyond what is drawn can be hit.
struct ViewportClip
{
    double near_depth = Camera{}.near_plane, far_depth = ViewEffects{}.render_distance;
    double marker_distance = 0; // ViewEffects::marker_distance the viewport last drew with (0 = every marker)
};
inline ViewportClip viewport_clip;
struct GizmoTransform
{
    Vec3 pivot{}, rotation{}, scale{1, 1, 1};
    bool active{};
};
using map::parallel::parallel_items;
using map::parallel::parallel_ranges;
constexpr std::size_t kPropHashRange = 8192;
struct PropHashMix
{
    std::uint64_t a = 0x9e3779b97f4a7c15ull, b = 0xd6e8feb86659fd93ull;
    void word(std::uint64_t w)
    {
        a = (a ^ w) * 0xff51afd7ed558ccdull;
        a ^= a >> 29;
        b = (b + w) * 0xc4ceb9fe1a85ec53ull;
        b ^= b >> 31;
    }
    void bytes(const void *p, std::size_t n)
    {
        const auto *c = static_cast<const unsigned char *>(p);
        std::size_t i = 0;
        for (; i + 8 <= n; i += 8)
        {
            std::uint64_t w;
            std::memcpy(&w, c + i, 8);
            word(w);
        }
        if (i < n)
        {
            std::uint64_t w = 0;
            std::memcpy(&w, c + i, n - i);
            word(w ^ (std::uint64_t(n - i) << 56));
        }
    }
};
/* every field poll_build's exact same_instance compares (and the fade fields), field by field: padding never enters the
 * hash */
inline std::array<std::uint64_t, 2> prop_hash_props(const std::vector<PropInstance> &v, std::size_t first,
                                                    std::size_t end)
{
    PropHashMix m;
    m.word(end - first);
    for (auto i = first; i < end; ++i)
    {
        const auto &p = v[i];
        m.bytes(p.rows.data(), sizeof p.rows);
        m.bytes(p.sphere.data(), sizeof p.sphere);
        m.bytes(p.local_low.data(), sizeof p.local_low);
        m.bytes(p.local_high.data(), sizeof p.local_high);
        m.bytes(&p.scale_squared, sizeof p.scale_squared);
        m.bytes(&p.fade_squared, sizeof p.fade_squared);
        m.bytes(&p.gather_inv, sizeof p.gather_inv);
        m.bytes(&p.id, sizeof p.id);
        m.word((std::uint64_t(p.model) << 32) | p.lighting);
        m.word((p.selected ? 1u : 0u) | (p.screen ? 2u : 0u));
    }
    return {m.a, m.b};
}
inline std::array<std::uint64_t, 2> prop_hash_lights(const std::vector<map::ModelInstanceGpu> &v, std::size_t first,
                                                     std::size_t end)
{
    static_assert(std::is_trivially_copyable_v<map::ModelInstanceGpu>);
    PropHashMix m;
    m.word(end - first);
    if (end > first)
        m.bytes(v.data() + first, (end - first) * sizeof(map::ModelInstanceGpu));
    return {m.a, m.b};
}
/* Hashes the ranges not yet fully covered (all when invalid) and stamps the hashes current. */
inline void prop_hashes_extend(Geometry &g)
{
    auto &h = g.prop_hash;
    const auto run = [](auto &ranges, std::size_t covered, const auto &vec, auto &&fn) {
        const std::size_t count = vec.size(), total = (count + kPropHashRange - 1) / kPropHashRange,
                          from = std::min(covered / kPropHashRange, total);
        ranges.resize(total);
        parallel_ranges(total - from, 4, [&](std::size_t r0, std::size_t r1) {
            for (auto r = from + r0; r < from + r1; ++r)
                ranges[r] = fn(vec, r * kPropHashRange, std::min(count, (r + 1) * kPropHashRange));
        });
    };
    run(h.prop_ranges, h.valid ? h.props : 0, g.props, prop_hash_props);
    run(h.light_ranges, h.valid ? h.lights : 0, g.prop_lighting, prop_hash_lights);
    h.valid = true;
    h.props_data = g.props.data();
    h.light_data = g.prop_lighting.data();
    h.props = g.props.size();
    h.lights = g.prop_lighting.size();
    h.serial = g.prop_serial;
    h.transform_serial = g.prop_transform_serial;
}
/* The stamped hashes still describe a prefix of the arrays (only appends since): extend covers the new tail. */
inline bool prop_hashes_prefix_valid(const Geometry &g)
{
    const auto &h = g.prop_hash;
    return h.valid && h.props_data == g.props.data() && h.light_data == g.prop_lighting.data() &&
           h.serial == g.prop_serial && h.transform_serial == g.prop_transform_serial && h.props <= g.props.size() &&
           h.lights <= g.prop_lighting.size();
}
/* Streamed append (props[0,count) untouched, the arrays may reallocate): keep the hashed prefix if it was current under
 * the old serial. */
inline void prop_hashes_appended(Geometry &g, std::uint64_t old_serial)
{
    auto &h = g.prop_hash;
    if (h.valid && h.serial == old_serial && h.transform_serial == g.prop_transform_serial &&
        h.props <= g.props.size() && h.lights <= g.prop_lighting.size())
    {
        h.props_data = g.props.data();
        h.light_data = g.prop_lighting.data();
        h.serial = g.prop_serial;
    }
    else
        h.valid = false;
}
bool reuse_shared_prop_buffers(ID3D11Device *device, const std::shared_ptr<const ModelPreview> &model,
                                      bool need_tangents, ComPtr<ID3D11Buffer> &vertices, ComPtr<ID3D11Buffer> &indices,
                                      ComPtr<ID3D11Buffer> &tangents, std::shared_ptr<const void> &holder);
void publish_shared_prop_buffers(ID3D11Device *device, const std::shared_ptr<const ModelPreview> &model,
                                        const ComPtr<ID3D11Buffer> &vertices, const ComPtr<ID3D11Buffer> &indices,
                                        const ComPtr<ID3D11Buffer> &tangents, std::shared_ptr<const void> &holder);
// Frustum chunk layout + bounds/selected flags of a geometry (Canvas::upload_chunks). O(vertices): the background build
// precomputes it (Geometry::pre_chunks) so a marker/terrain-LOD rebuild install does not walk every vertex on the UI
// thread.
inline std::vector<std::pair<std::size_t, std::size_t>> hidden_signature(const Geometry &geometry)
{
    std::vector<std::pair<std::size_t, std::size_t>> r;
    r.reserve(geometry.hidden_solid.size());
    for (const auto &h : geometry.hidden_solid)
        r.emplace_back(h.first, h.count);
    return r;
}
// Chunk layout of the whole geometry, or (tail) only of material_ranges[material_from, end) and the scene lines
// [line_from, line_end), appended to chunks without a portal mapping (apply_incremental_edit's spliced ranges).
struct RenderChunkTail
{
    std::size_t material_from{}, line_from{}, line_end{};
};
inline void compute_render_chunks(const Geometry &geometry, std::vector<RenderChunk> &chunks,
                                  std::vector<MaterialKey> &chunk_materials, PortalChunks &mapping,
                                  const RenderChunkTail *tail = nullptr)
{
    // Chunks are laid out serially; their bounds and selected flags are computed in parallel afterwards.
    std::vector<const Vertex *> chunk_sources;
    const auto chunk_base = chunks.size();
    // Point-marker run containing [at, at + count) of a stream: the build's span or a spliced one.
    auto in_marker = [](const std::pair<std::size_t, std::size_t> &span,
                        const std::vector<std::pair<std::size_t, std::size_t>> &spliced, std::size_t at,
                        std::size_t count) {
        if (span.second && at >= span.first && at + count <= span.first + span.second)
            return true;
        auto it = std::upper_bound(spliced.begin(), spliced.end(), std::pair<std::size_t, std::size_t>{at, SIZE_MAX});
        if (it == spliced.begin())
            return false;
        --it;
        return it->second && at >= it->first && at + count <= it->first + it->second;
    };
    auto batch = [&](std::span<const Vertex> input, std::size_t base, std::size_t batch_size, std::uint32_t kind,
                     MaterialKey material = {}, std::uint32_t lod_code = UINT_MAX) {
        // A chunk never crosses a world page (solid corners or line vertices, each paged from its own stream start).
        const auto page = world_page_corners(), origin = kind ? geometry.solid.size() : std::size_t{0};
        for (std::size_t first = 0, count = 0; first < input.size(); first += count)
        {
            count = std::min({batch_size, input.size() - first, page - (base + first - origin) % page});
            RenderChunk chunk;
            chunk.low = {INFINITY, INFINITY, INFINITY, -1};
            chunk.high = {-INFINITY, -INFINITY, -INFINITY, 0};
            if (lod_code != UINT_MAX)
            {
                const auto &group = geometry.model_lods.at(lod_code / 8);
                chunk.low[3] = float(lod_code % 8);
                chunk.high[3] = float(group.maximum);
                chunk.lod_center_radius = {float(group.center.x), float(group.center.y), float(group.center.z),
                                           group.radius};
            }
            chunk.draw = {static_cast<std::uint32_t>(base + first), static_cast<std::uint32_t>(count), 0u, kind};
            if (lod_code == UINT_MAX)
            {
                // Point-marker chunk: the cull applies marker_distance to it every frame (see Geometry::marker_solid).
                const std::size_t at = base + first - origin;
                if (kind ? in_marker(geometry.marker_lines, geometry.marker_lines_spliced, at, count)
                         : in_marker(geometry.marker_solid, geometry.marker_solid_spliced, at, count))
                    chunk.lod_center_radius[3] = -1;
            }
            chunks.push_back(chunk);
            chunk_materials.push_back(material);
            chunk_sources.push_back(input.data() + first);
        }
    };
    auto chunk_bounds = [&] {
        parallel_ranges(chunks.size() - chunk_base, 256, [&](std::size_t c0, std::size_t c1) {
            for (std::size_t c = c0; c < c1; ++c)
            {
                auto &chunk = chunks[chunk_base + c];
                const Vertex *source = chunk_sources[c];
                bool selected = false;
                for (std::size_t index = 0; index < chunk.draw[1]; ++index)
                {
                    const auto &vertex = source[index];
                    const float point[] = {vertex.x, vertex.y, vertex.z};
                    for (std::size_t axis = 0; axis < 3; ++axis)
                    {
                        chunk.low[axis] = std::min(chunk.low[axis], point[axis]);
                        chunk.high[axis] = std::max(chunk.high[axis], point[axis]);
                    }
                    selected |= vertex.selected != 0;
                }
                chunk.draw[2] = selected ? 1u : 0u;
            }
        });
    };
    auto solid_batch = [&](std::size_t first, std::size_t count, MaterialKey key, std::uint32_t lod_code = UINT_MAX) {
        if (first > geometry.solid.size() || count > geometry.solid.size() - first)
            throw std::runtime_error("Map material range exceeds vertex stream");
        const auto end = first + count;
        auto cursor = first;
        const std::size_t batch_vertices = lod_code == UINT_MAX ? 1536 : 6144;
        for (const auto &hidden : geometry.hidden_solid)
        {
            if (hidden.first >= end)
                break;
            const auto stop = hidden.first + hidden.count;
            if (stop <= cursor)
                continue;
            if (hidden.first > cursor)
                batch(std::span<const Vertex>(geometry.solid).subspan(cursor, hidden.first - cursor), cursor,
                      batch_vertices, 0, key, lod_code);
            cursor = std::min(end, stop);
            if (cursor == end)
                break;
        }
        if (cursor < end)
            batch(std::span<const Vertex>(geometry.solid).subspan(cursor, end - cursor), cursor, batch_vertices, 0, key,
                  lod_code);
    };
    if (tail)
    {
        for (auto r = tail->material_from; r < geometry.material_ranges.size(); ++r)
            solid_batch(geometry.material_ranges[r].first, geometry.material_ranges[r].count,
                        geometry.material_ranges[r].material, geometry.material_ranges[r].lod_code);
        const auto end = std::min(tail->line_end, geometry.lines.size());
        if (tail->line_from < end)
            batch(std::span<const Vertex>(geometry.lines).subspan(tail->line_from, end - tail->line_from),
                  geometry.solid.size() + tail->line_from, 512, 1);
        chunk_bounds();
        return;
    }
    if (geometry.material_ranges.empty())
        solid_batch(0, geometry.solid.size() - std::min(geometry.solid_spare, geometry.solid.size()), {});
    for (const auto &range : geometry.material_ranges)
        solid_batch(range.first, range.count, range.material, range.lod_code);
    // Scene lines up to the splice spare; the spare and the background grid lines after it carry their own kind.
    auto scene_lines = std::min(geometry.scene_line_vertices, geometry.lines.size());
    batch(std::span<const Vertex>(geometry.lines).first(scene_lines - std::min(geometry.line_spare, scene_lines)),
          geometry.solid.size(), 512, 1);
    batch(std::span<const Vertex>(geometry.lines).subspan(scene_lines), geometry.solid.size() + scene_lines, 512, 2);
    chunk_bounds();
    mapping.start.clear();
    mapping.ids.clear();
    if (const auto &data = geometry.portal_data)
    {
        // A material batch may cover several meshes or part of one mesh.
        // Require unbroken coverage by bounds-verified retail ranges.
        mapping.start.push_back(0);
        std::size_t pos = 0;
        for (const auto &chunk : chunks)
        {
            if (chunk.draw[3])
                break;
            std::size_t cursor = chunk.draw[0], end = cursor + chunk.draw[1];
            while (cursor < end)
            {
                while (pos < geometry.solid_objects.size() &&
                       geometry.solid_objects[pos].first + geometry.solid_objects[pos].count <= cursor)
                    ++pos;
                if (pos == geometry.solid_objects.size())
                    break;
                const auto &range = geometry.solid_objects[pos];
                const auto id = data->lookup(range.id);
                if (range.first > cursor || id >= data->meshEnd)
                    break;
                mapping.ids.push_back(id);
                cursor = range.first + range.count;
            }
            if (cursor < end)
                mapping.ids.resize(mapping.start.back());
            mapping.start.push_back(std::uint32_t(mapping.ids.size()));
        }
    }
}
// Why effects of the map are not shown in the viewport (Canvas::effect_problems), for the Problems panel.
inline std::vector<std::string> viewport_effect_problems;
// What blend painting shows on the terrain itself (map_blend_paint.inl).
struct MapBlendOverlay
{
    struct Ghost
    {
        std::string material;
        float amount = 1; // share of this material where the brush is full
        float later = 0;  // shares of the materials drawn after it
    };
    struct Range
    {
        std::size_t first{}, count{}; // corners in Geometry::solid
        bool brush{};                 // the terrain under the brush
        std::array<std::size_t, 4> layers{0, 1, 2, 3}; // colour of each vertex weight (terrain_layer_order)
    };
    std::vector<Ghost> ghosts; // brush materials, drawn inside the brush
    std::vector<Range> ranges;
    bool amounts = false; // colour every range by its layer weights
    std::vector<std::array<float, 4>> colours; // 1 per layer
    std::array<float, 3> centre{}, normal{}, tangent{}, bitangent{};
    float radius = 1, hardness = 0;
    int falloff = 0; // TerrainFalloff
    bool square = false, projected = false;
};
class Canvas
{
    EnvironmentLutGpu correction_gpu;

  public:
    bool correction_failed() const;
    // `load`: Editor::load_generation() of the geometry about to render (State::geometry_history_load). When the first
    // geometry of another document arrives, drops what was sized for or loaded from the previous map (prop cull and
    // instance buffers grown to its prop count, its baked lightmaps); that render rebuilds from the new geometry.
    void bind_document(std::uint64_t load);
    void release_document_resources();

  private:
    std::uint64_t document_load = ~std::uint64_t{0};

  public:

  private:
  public:
    const char *profile_tag = "";
    bool linear_output_only =
        false; /* only linear_image() is consumed (projected-sky canvas): skip the LDR composite */
  private:
    ID3D11ShaderResourceView *hdr_resolved = nullptr; /* this frame's TAA output when it was not copied back into
                                                         hdr_texture (no editor lines drawn on top); else null */
    // RSR_STALL_TRACE also attributes UI-thread time between prof() marks ("stall: canvas <tag>:<section>").
    const char *stall_section = nullptr;
    std::chrono::steady_clock::time_point stall_section_start;
    ULONG64 stall_section_cycles = 0, stall_section_tsc = 0; /* thread cycles vs TSC: run share of a slow section */
    void prof(const char *label);
    GizmoTransform gizmo_transform;
    ComPtr<ID3D11Buffer> transform_constants;
    std::unique_ptr<MapViewportShadow> studio_shadow;
    std::uint64_t shadow_geometry_stamp{}, shadow_frame_serial{};
    std::string shadow_error;
    ComPtr<ID3D11Texture2D> hdr_texture, bloom_a, bloom_b, msaa_texture;
    ComPtr<ID3D11RenderTargetView> hdr_target, bloom_a_target, bloom_b_target, msaa_target;
    ComPtr<ID3D11ShaderResourceView> hdr_view, bloom_a_view, bloom_b_view;
    ComPtr<ID3D11VertexShader> post_vs;
    ComPtr<ID3D11PixelShader> bright_ps, blur_ps, composite_ps, sky_copy_ps, ground_grid_ps;
    ComPtr<ID3D11Buffer> ground_grid_constants;
    ComPtr<ID3D11Buffer> effects_buffer;
    ComPtr<ID3D11SamplerState> sample_state;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> color, depth;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11ShaderResourceView> image;
    ComPtr<ID3D11DepthStencilView> depth_view;
    ComPtr<ID3D11VertexShader> vs;
    std::unique_ptr<map::NativeVertexStages> native_stages;
    std::unique_ptr<map::NativeEngineState> native_engine;
    std::string native_status;
    bool native_drawing = false, native_instanced = false;
    std::array<ComPtr<ID3D11Buffer>, 14> native_saved_cb;
    std::array<ComPtr<ID3D11SamplerState>, 16> native_saved_samplers;
    std::array<ComPtr<ID3D11ShaderResourceView>, 48> native_saved_srv;
    map::NativePsSlots native_editor_material_slots = editor_material_ps_slots(), native_editor_reads;
    ComPtr<ID3D11PixelShader> ps, highlight_ps, volume_fill_ps;
    // Geometry::volume_fills as drawn.
    ComPtr<ID3D11Buffer> volume_fill_vertices;
    std::size_t volume_fill_capacity{}, volume_fill_count{};
    std::uint64_t volume_fill_seen{};
    void draw_volume_fills(const Geometry &geo);
    ComPtr<ID3D11BlendState> highlight_blend;
    // Blend painting overlay: cbuffer BlendOverlay (b13) of the map viewport shader.
    struct BlendOverlayConstants
    {
        float centre[4], normal[4], tangent[4], bitangent[4]; // w: radius, hardness, falloff, square
        float options[4];                                     // amount, later, projected
        float colours[4][4];
    };
    ComPtr<ID3D11PixelShader> blend_ghost_ps, blend_amounts_ps;
    ComPtr<ID3D11Buffer> blend_overlay_constants;
    std::optional<MapBlendOverlay> blend_overlay;
    map::MapWaterPreview water_preview;
    map::FogView fog_view; // fog the camera is in: the world's or that of a fog_volume
    ComPtr<ID3D11InputLayout> layout;
    // PS slots bind_material() writes between native binds: ModelMaterialBinding::bind_map (t0-3, t20, t21, t23, s0,
    // b4) and bind_map_layer / the layer fallbacks (t8-19, s3-5, b7-9), i.e. the viewport HLSL registers Material,
    // Layer1-3, albedo/normal/emission/glossMap, layer*Albedo..Gloss, albedo2Map, layerBlendMap, detailMap,
    // materialSampler, layer*Sampler. The native engine forgets exactly these on a native-to-native material switch
    // instead of invalidating everything.
    static map::NativePsSlots editor_material_ps_slots();
    // Adds every PS slot a compiled editor pixel shader reads (its reflection) to native_editor_reads; native_restore()
    // restores only those.
    void add_editor_ps_reads(ID3DBlob *blob);
    const std::vector<std::pair<std::size_t, std::size_t>> *partial_ranges = nullptr;
    std::size_t uploaded_vertex_count{};
    // Per-object splices (Geometry::splice_chunks): how many of the geometry's splice chunks the chunk tables hold, for
    // which geometry (vertex_serial) and splice step (splice_serial). A full upload takes them all.
    std::size_t splice_chunks_taken{};
    std::uint64_t splice_vertex_serial{}, splice_serial_seen{};
    std::uint64_t selection_stamp{};
    ComPtr<ID3D11Buffer> constants, lighting;
    ComPtr<ID3D11RasterizerState> raster, decal_raster, raster_ccw, decal_raster_ccw;
    // Culled twins of the 4 world states, in document winding (counterclockwise about the outward normal, as imported
    // BSP, brush and terrain triangles are generated): [base][0]=back culled, [base][1]=front culled (mirrored draws).
    std::array<std::array<ComPtr<ID3D11RasterizerState>, 2>, 4> raster_culled;
    std::array<ID3D11RasterizerState *, 4> raster_bases() const;
    // Maps any world state to its twin for the wanted cull mode; other states pass through.
    ID3D11RasterizerState *cull_twin(ID3D11RasterizerState *state, D3D11_CULL_MODE mode) const;
    D3D11_CULL_MODE cull_of(ID3D11RasterizerState *state) const;
    /* Instanced props keep the retail model winding that native_winding(false) selects for them (the non-ccw bases).
    [family][mirrored][0]=back culled, [1]=front culled, family 0 = raster, 1 = decal_raster; a mirrored instance
    flips FrontCounterClockwise, so the material's own cull side and SV_IsFrontFace stay correct for it. */
    std::array<std::array<std::array<ComPtr<ID3D11RasterizerState>, 2>, 2>, 2> prop_culled;
    // State for a prop draw from the current one: material cull mode, mirrored instance group. Unknown states pass
    // through.
    ID3D11RasterizerState *prop_cull_state(ID3D11RasterizerState *state, D3D11_CULL_MODE mode, bool mirrored) const;
    /* Ordinary cameras use right x up = -forward. A basis with right x up = +forward (cube map faces) mirrors the
    image, flipping every triangle's screen winding, so culled sides swap with it. */
    bool view_mirrored = false;
    void set_prop_cull(D3D11_CULL_MODE mode, bool mirrored);
    void set_cull(D3D11_CULL_MODE mode);
    // Faces cull as the chunk's material data says (back faces without data); a mirroring gizmo preview of a
    // selected chunk swaps the culled side so nothing vanishes.
    void world_cull(std::size_t index);
    // Capture readout: how the world chunks of one material resolved (binding, shader, textures, cull); null binding =
    // fallback.
  public:
    template <class W> void material_readout(W &w, std::string_view material) const
    {
        std::size_t count = 0;
        const ModelMaterialBinding *found = nullptr;
        bool any_unbound = false;
        for (std::size_t i = 0; i < chunks.size() && i < chunk_materials.size(); ++i)
            if (chunk_materials[i].name == material)
            {
                ++count;
                const auto *b = i < chunk_bindings.size() ? chunk_bindings[i] : nullptr;
                if (b && !found)
                    found = b;
                any_unbound |= !b;
            }
        w.Key("chunks");
        w.Uint64(count);
        w.Key("unbound_chunks");
        w.Bool(any_unbound);
        w.Key("binding");
        if (!found)
        {
            w.Null();
            return;
        }
        w.StartObject();
        w.Key("name");
        w.String(found->name.c_str());
        w.Key("shader");
        w.String(found->shader_family.c_str());
        w.Key("blocker");
        w.String(found->blocker.c_str());
        w.Key("textured");
        w.Bool(found->textured);
        w.Key("transparent");
        w.Bool(found->transparent);
        w.Key("depth_only");
        w.Bool(found->depth_only);
        w.Key("shadow_only");
        w.Bool(found->shadow_only);
        w.Key("cull");
        w.String(found->cull == D3D11_CULL_NONE ? "none" : found->cull == D3D11_CULL_FRONT ? "front" : "back");
        w.Key("textures");
        w.StartArray();
        for (auto guid : found->texture_guids)
        {
            char hex[24];
            std::snprintf(hex, sizeof hex, "0x%016llX", (unsigned long long)guid);
            w.String(hex);
        }
        w.EndArray();
        w.Key("warnings");
        w.StartArray();
        for (const auto &warning : found->warnings)
            w.String(warning.c_str());
        w.EndArray();
        w.EndObject();
    }

  private:
    ComPtr<ID3D11DepthStencilState> depth_state, grid_depth_state, transparent_depth_state;
    // Depth-prepass cut (ModelMaterialBinding::prepass): the cut draw writes depth only, then the colour PS draws at
    // equal depth without writing it.
    ComPtr<ID3D11DepthStencilState> depth_equal_state;
    ComPtr<ID3D11BlendState> depth_only_blend;
    ComPtr<ID3D11ShaderResourceView> scene_depth_view;
    std::unique_ptr<MapViewportOcclusion> occlusion;
    std::array<float, 24> occlusion_camera{};
    std::array<float, 4> occlusion_quality{};
    std::uint64_t occlusion_geometry{}, occlusion_material{};
    bool occlusion_ready{};
    std::string occlusion_error;
    std::vector<MapViewportShadowRange> shadow_ranges;
    std::uint64_t shadow_ranges_geometry{~std::uint64_t{0}}, shadow_ranges_material{~std::uint64_t{0}};
    // Opaque scene depth copy for native depthBuffer (t73): R32_FLOAT, single sample, written by a CS.
    ComPtr<ID3D11Texture2D> water_depth;
    ComPtr<ID3D11ShaderResourceView> water_depth_srv;
    ComPtr<ID3D11UnorderedAccessView> water_depth_uav;
    ComPtr<ID3D11ComputeShader> depth_copy_cs[2];
    unsigned water_depth_w = 0, water_depth_h = 0;
    bool depth_copy_failed = false;
    // Temporal AA (main viewport only, never captures/shadows): Halton(2,3) jitter is carried in right.w/up.w of the
    // camera constants (editorProject adds it to clip xy, so native VS/GS stages inherit it and z/w stay exact), and an
    // HDR resolve against a ping-pong history runs after all scene passes, before overlays and bloom. MSAA is bypassed
    // while it is active.
    ComPtr<ID3D11Texture2D> taa_history[2];
    ComPtr<ID3D11RenderTargetView> taa_history_target[2];
    ComPtr<ID3D11ShaderResourceView> taa_history_view[2];
    ComPtr<ID3D11PixelShader> taa_ps, overlay_ps;
    ComPtr<ID3D11Buffer> taa_constants;
    ComPtr<ID3D11DepthStencilState> overlay_depth_state;
    std::string taa_error;
    unsigned taa_w = 0, taa_h = 0, taa_index = 0, taa_static_frames = 0, taa_frame = 0;
    bool taa_valid = false, taa_failed = false, taa_last_active = false;
    std::array<float, 24> taa_last_camera{};
    std::array<float, 28> taa_last_gizmo{};
    Vec3 taa_last_eye{};
    ComPtr<ID3D11ComputeShader> cull_shader;
    ComPtr<ID3D11Buffer> cull_limits, counters;
    // GPU chunk tables: chunks [first,first+count) each, sized by the device's largest buffer, so any chunk count fits.
    struct ChunkTable
    {
        ComPtr<ID3D11Buffer> chunks, indirect;
        ComPtr<ID3D11ShaderResourceView> chunk_view;
        ComPtr<ID3D11UnorderedAccessView> indirect_view;
        std::size_t first{}, count{};
    };
    std::vector<ChunkTable> chunk_tables;
    std::size_t chunk_table_size{1};
    ID3D11Buffer *chunk_indirect(std::size_t index) const;
    UINT chunk_argument(std::size_t index) const;
    ComPtr<ID3D11UnorderedAccessView> counter_view;
    struct CounterRead
    {
        ComPtr<ID3D11Buffer> buffer;
        ComPtr<ID3D11Query> query;
        bool pending{};
        std::size_t chunks{}, triangles{};
        std::uint64_t serial{};
    };
    std::array<CounterRead, 2> counter_reads;
    std::vector<RenderChunk> chunks;
    std::vector<MaterialKey> chunk_materials;
    ComPtr<ID3D11Buffer> fallback_material;
    ComPtr<ID3D11ShaderResourceView> test_albedo;
    ComPtr<ID3D11Buffer> test_material;
    ComPtr<ID3D11SamplerState> test_sampler;
    CullingStats last_culling;
    std::uint64_t submitted_serial{}, read_serial{};
    std::vector<const ModelMaterialBinding *> chunk_bindings;
    std::vector<std::array<const ModelMaterialBinding *, 3>> chunk_layer_bindings;
    std::uint64_t binding_revision{~std::uint64_t{0}}, binding_serial{};
    std::vector<std::size_t> visible_solids, visible_lines, visible_grid;
    std::vector<float> visible_depth;
    std::vector<int> visible_depth_bins;
    std::vector<unsigned char>
        visible_native; /* per-chunk native flag, computed once per re-sort (not per comparison) */
    std::vector<unsigned char> visible_pass;
    std::vector<std::uint32_t> chunk_binding_groups;
    std::vector<signed char> chunk_water_kind;
    unsigned chunk_water_serial = 0; // per-chunk map_water_preview_kind_for_name cache (-1 = not yet computed)
    std::uint64_t visible_binding_epoch{};
    bool visible_native_grouping{};
    unsigned visible_water_serial{};
    std::array<float, 24> visible_camera{};
    std::array<float, 5> visible_quality{};
    std::array<unsigned, 2> visible_size{};
    std::uint64_t visible_geometry{}, visible_material{}, visible_sky{~std::uint64_t{0}};
    bool visibility_ready{}, visible_capture{};
    std::array<float, 24> cull_camera{};
    std::array<std::uint32_t, 36> cull_state{};
    std::uint64_t cull_geometry{}, cull_material{};
    bool cull_ready{}, cull_counters_dirty{};
    ComPtr<ID3D11SamplerState> quality_sampler;
    float sampler_bias = INFINITY;
    unsigned sampler_anisotropy{};
    // Prop instancing: one GPU vertex/index buffer per distinct model, drawn with
    // per-instance transforms grouped by model; culled per frame on the CPU.
    static constexpr unsigned kPropLods =
        8; /* studio model format MAX_NUM_LODS: VTX/VG headers hold at most 8 LOD levels per model */
    struct PropMesh
    {
        std::uint32_t first_index{}, index_count{};
        MaterialKey material;
        const ModelMaterialBinding *binding{};
        std::array<const ModelMaterialBinding *, 3> layers{};
        unsigned char pass{}, lod{};
        bool screen{};
    };
    struct PropModelGpu
    {
        std::shared_ptr<const ModelPreview> source;
        ComPtr<ID3D11Buffer> vertices, indices, tangents;
        std::shared_ptr<const void> shared_buffers;
        std::shared_ptr<map::animated::Rig> rig; // null: static model
        std::vector<PropMesh> meshes;
        unsigned lod_count{};
        bool lod_by_distance{};
        std::array<std::uint32_t, kPropLods + 1> lod_meshes{};
        std::array<float, kPropLods> lod_switch{};
        std::array<std::uint64_t, kPropLods> lod_triangles{};
        float margin{};
        bool missing{}, bound{}, host{};
        std::uint64_t catalog{~std::uint64_t{0}}, checked{};
    };
    struct VisibleProp
    {
        std::uint32_t prop, bucket;
        float distance;
    };
    std::vector<map::ModelInstanceGpu> prop_cb_records;
    std::vector<std::uint32_t> prop_cb_map;
    bool prop_cb_dirty = true;
    std::size_t prop_lighting_capacity{};
    std::uint64_t prop_triangles{}, prop_binding_catalog{~std::uint64_t{0}};
    std::unordered_map<std::string, PropModelGpu> prop_cache;
    std::vector<PropModelGpu *> prop_slots;
    std::uint64_t prop_material_epoch{}, prop_slots_serial{~std::uint64_t{0}}, prop_binding_revision{~std::uint64_t{0}};
    bool prop_sync_partial{};
    std::chrono::steady_clock::time_point prop_sync_time{}, last_render{};
    ComPtr<ID3D11VertexShader> instanced_vs;
    ComPtr<ID3D11InputLayout> instanced_layout;
    ComPtr<ID3D11Buffer> instance_buffer;
    std::size_t instance_capacity{};
    std::vector<std::uint32_t> prop_counts, prop_mirrored, prop_offsets, prop_cursor;
    std::vector<PropInstanceGpu> prop_upload;
    const std::vector<char> *prop_model_filter = nullptr;
    std::vector<char> prop_highlight_models;
    std::array<float, 24> prop_camera{};
    std::array<float, 15> prop_quality{};
    std::uint64_t prop_cull_serial{~std::uint64_t{0}}, prop_sky_serial{~std::uint64_t{0}};
    bool prop_dirty = true;
    bool prop_appended = false;
    bool prop_transform_pending = false;
    std::uint64_t prop_transform_seen{};
    std::vector<std::uint32_t> prop_upload_source;
    std::vector<std::size_t> prop_draw_order;
    Vec3 prop_sort_eye{};
    std::size_t prop_visible{};
    std::vector<std::uint32_t> prop_upload_slot;
    std::vector<float> prop_margin;
    ComPtr<ID3D11Buffer> prop_lighting_table;
    std::vector<map::ModelInstanceGpu> prop_cb_uploaded;
    std::vector<std::uint32_t> prop_lighting_class;
    ComPtr<ID3D11DeviceContext1> context1;
    std::uint64_t prop_lighting_serial{~std::uint64_t{0}};
    std::size_t prop_lighting_records{};
    std::array<float, 3> prop_lighting_sky{}, prop_lighting_built_sky{-1, -1, -1};
    bool prop_lighting_pass = false, prop_lighting_checked = false, prop_lighting_enabled = false;
    std::unordered_map<const NativeShaderInfo *, bool> prop_lighting_ps;
    std::size_t prop_lighting_draws{};
    // Copies the opaque scene depth (sample 0 when multisampled) into water_depth for the native
    // depthBuffer (t73). The live depth target is unbound from OM around the dispatch, then restored.
    ID3D11ShaderResourceView *copy_scene_depth(ID3D11RenderTargetView *rt, ID3D11DepthStencilView *dsv, unsigned w,
                                               unsigned h);
    static float halton(unsigned index, unsigned base);
    bool ensure_temporal_targets(unsigned w, unsigned h);
    // HDR temporal resolve, after every scene pass and before overlays/bloom. The full-scene depth (opaque; decal and
    // transparent passes never write depth) is copied by the existing CS; the closest depth of each 3x3 footprint is
    // reprojected with the previous unjittered camera, history is Catmull-Rom sampled and clipped to the current YCoCg
    // neighbourhood, and the blend runs in a reversible luminance-weighted space. Writes history and the HDR scene
    // target.
    bool temporal_resolve(unsigned w, unsigned h, ID3D11RenderTargetView *rt, ID3D11DepthStencilView *dsv,
                          const float (&p)[24], const std::array<float, 24> &previous, Vec3 eye_step,
                          const float (&jitter)[2], float cap, float min_weight, bool copy_back);
    // Uploads every bodymodel-0 LOD of each distinct model into one VB/IB; meshes are grouped by
    // compact LOD level (0..lod_count-1) so draw_props can pick a level per instance bucket.
    // Uniform XY grid over prop bounding spheres (cell size derived from the props' extent and count), so a re-cull
    // skips whole cells outside the view/draw distance. Rebuilt when the prop set changes; per-cell "has selected"
    // flags and per-prop sky flags are refreshed when the selection / sky membership changes.
    std::vector<std::uint32_t> grid_items, grid_start;
    std::vector<std::array<float, 6>> grid_bounds;
    std::vector<float> grid_fade; /* per cell: largest member fade distance squared, 0 = a member never fades */
    std::uint64_t grid_fade_serial{~std::uint64_t{0}};
    std::size_t grid_fade_count{};
    std::vector<char> grid_selected;
    std::uint64_t grid_serial{~std::uint64_t{0}};
    std::size_t grid_count{};
    PropGridData grid_layout;
    void build_prop_grid(const Geometry &geo, bool selection_dirty);
#include "map_prop_install.inl"
    // Apex screens: props tagged _resource_prop_kind=rui_screen show RUI (player banners) at runtime; their screen face
    // material is a runtime render target, so the editor draws that sub-mesh as a dark, faintly glowing panel instead.
    // The face is found from material data only: a binding that is unresolved/blocked, or translucent/additive/emissive
    // (the RUI target), while the frame keeps its ordinary opaque material.
    std::vector<unsigned char> prop_screen_models;
    ComPtr<ID3D11ShaderResourceView> screen_face_view;
    ComPtr<ID3D11Buffer> screen_face_material;
    // Panel look: albedo ~0.03 linear, cool blue-white glow ~0.06, faint scanlines and an edge vignette (64x64 RGBA8
    // tile).
    void create_screen_face(ID3D11Device *d);
    void mark_screen_faces(std::size_t m);
#include "map_prop_bind.inl"
    // Visible instances are bucketed by (model, LOD level): bucket = model*kPropLods+level. With probe lighting the
    // nearest instances (draw budget) get their own CBufModelInstance record; the rest are grouped by lighting
    // class. Only the records this cull references are gathered into a compact table (prop_cb_records).
    // Prop occlusion: CPU test of each instance sphere against the read-back depth hierarchy of this exact view
    // (map_viewport_occlusion). A prop/sky edit invalidates the hierarchy so it is rebuilt before it is trusted.
    rsr::OcclusionCpuView prop_occ_view;
    std::uint64_t prop_occ_gen{}, prop_occ_serial[2]{~0ull, ~0ull};
    std::array<float, 5> prop_occ_settings{-1.f, -1.f, -1.f, -1.f, -1.f};
    bool prop_occ_changed{}, prop_occ_pending{};
    Camera last_prop_view;
    /* A scene snapshot lasts across camera jobs. No worker holds Canvas, D3D,
    Geometry or material pointers. Portal-filtered ranges supplement the
    unfiltered baseline and are usable only while the mask accepts the view. */
    struct PortalCull
    {
        map::portal::Mask mask;
        std::vector<std::uint32_t> counts, mirrored, offsets;
        std::size_t rejected{};
        std::uint64_t margin_epoch{};
    };
    PortalCull portals;
    std::uint64_t margin_epoch{};
    bool portal_active{};
    PortalChunks portal_chunks;
    std::vector<std::size_t> portal_solids;
    static map::portal::View portal_view(const Camera &c, unsigned w, unsigned h);
    struct PropCullOut
    {
        PortalCull portals;
        std::vector<VisibleProp> list;
        std::vector<std::uint32_t> counts, mirrored, offsets, upload_slot;
        std::vector<PropInstanceGpu> upload;
        std::vector<std::uint32_t> source;
        std::vector<map::ModelInstanceGpu> cb;
        std::size_t visible{};
        std::uint64_t triangles{};
        std::array<std::chrono::steady_clock::time_point, 6> t{};
        bool async{};
        std::vector<std::size_t> active_models;
        std::vector<float> demand;
    };

    struct CullModel
    {
        unsigned lod_count;
        bool lod_by_distance;
        std::array<float, kPropLods> lod_switch;
        std::array<std::uint64_t, kPropLods> lod_triangles;
    };
    struct CullScene
    {
        std::vector<PropInstance> props;
        std::vector<std::optional<CullModel>> slots;
        std::vector<float> margins, fade;
        std::vector<char> selected;
        std::vector<std::uint32_t> items, start;
        std::vector<std::array<float, 6>> bounds;
        std::shared_ptr<const map::portal::Data> portal_data;
        std::size_t lights{};
        std::uint64_t epoch{};
    };
    struct Coverage
    {
        Camera camera;
        double travel{}, rotation{};
        bool universal{}, occluded{};
        bool covers(const Camera &c) const
        {
            if (universal)
                return true;
            if (c.projection_scale != camera.projection_scale || c.custom != camera.custom ||
                length(c.eye - camera.eye) > travel)
                return false;
            /* Frobenius norm bounds the change of every unit plane normal,
      including diagonal turns, roll and the forward pixel-depth axis. */
            auto sq = [](Vec3 v) {
                return dot(v, v);
            };
            return sq(c.forward() - camera.forward()) + sq(c.up() - camera.up()) + sq(c.right() - camera.right()) <=
                   rotation * rotation;
        }
    };
    struct CullResult
    {
        Coverage area;
        PropCullOut data;
        std::uint64_t generation{};
    };
    std::shared_ptr<const CullScene> cull_scene;
    std::shared_ptr<const CullScene> retired_scene; // the previous scene, recycled by the next rebuild once unshared
    std::uint64_t cull_generation{};
    std::future<CullResult> prop_job;
    CullResult spare, guard, all_props;
    /* Pack by model once at installation. Even a teleport while a worker is
    stalled needs no UI traversal of cells or instances. LOD zero and full
    texture demand cover any viewpoint until a new bounded list arrives. */
    void pack_all_props(bool hide, bool probes);
    // Re-pack only the given scene slots when the full pack's buckets still hold (same model, mirroring, sky flag and
    // hide inclusion, same model slots and options); false when the full pack is needed. all_props_at maps a scene
    // slot to its packed position (validated against all_props.data.source per slot).
    bool patch_all_props(const CullScene &previous, const std::vector<std::uint32_t> &changed, bool hide, bool probes);
    std::vector<std::uint32_t> all_props_at;
    std::vector<PropModelGpu *> packed_slots;
    bool packed_hide{}, packed_probes{}, all_props_fresh{}, front_is_pack{};
    Coverage front_area;
    bool prop_async_last{}, have_front{};
    std::vector<std::size_t> active_models;
    std::vector<float> prop_demand;
    void commit_prop_cull(CullResult &result);
    void prop_occlusion_hook(const Geometry &geo, const float (&p)[24], const ViewEffects &effects);
    // Texture streaming demand (rsr::tex_stream): wanted top-mip width per visible material. Full texture widths are
    // unknown here, so a conservative texel density is assumed: min(1 texel/world unit, kRef/object size) with kRef the
    // device's largest 2D texture width, i.e. wanted = pixels-per-unit at the object's nearest point * max(kRef, object
    // size), doubled (+1 mip margin). The streamer clamps to the real width, so near/large objects always get full
    // resolution. Recomputed every 4th frame from the visible chunk/prop lists; the cached list is re-issued every
    // frame.
    std::vector<std::pair<const ModelMaterialBinding *, std::uint32_t>> stream_wanted;
    std::unordered_map<const ModelMaterialBinding *, std::uint32_t> stream_max;
    std::vector<std::pair<std::uint32_t, std::size_t>> stream_group;
    unsigned stream_frame{};
    std::uint64_t stream_stamp{~std::uint64_t{0}};
    std::array<double, 6> stream_view{};
    unsigned stream_pass_frame{};
    std::uint64_t prop_list_serial{};
    void stream_demand(const Camera &cam, unsigned h);

  private:
    /* Transform-only edit (same prop set, a few moved slots): grow the moved props' grid cells to their new spheres
    (membership stays, culling stays conservative), rewrite their rows in the drawn instance list now, and re-cull
    (async when possible) for visibility/LOD/lighting. Anything not chained to the last seen state re-culls fully. */
    void apply_prop_transforms(const Geometry &geo);

  public:
    void cull_props(const Geometry &geo, const Camera &cam, unsigned w, unsigned h, const float (&p)[24],
                    const ViewEffects &effects);

    // CBufModelInstance as reflected by every S3 model PS (size 208): only these names/offsets may
    // appear for the per-instance record layout to apply.
    bool probe_lit(const NativeShaderInfo &info);
    // Per-instance probe lighting lives in persistent immutable constant-buffer pages of 4,096 geo.prop_lighting
    // records (created on first use by draw_props), so camera motion uploads nothing; record 0 (default / sky lighting)
    // has its own 256-byte buffer updated only when the sky colour changes. Pages are dropped when their records may
    // have changed.
    /* records per page = 1<<shift (12: 1 MiB pages; RSR_PROP_PAGE_SHIFT=12..16 for A/B) */ const unsigned
        kPropPageShift = [] {
            const char *v = rsr::env_setting("RSR_PROP_PAGE_SHIFT");
            const unsigned s = v ? unsigned(std::strtoul(v, nullptr, 10)) : 12u;
            return s >= 12 && s <= 16 ? s : 12u;
        }();
    std::vector<ComPtr<ID3D11Buffer>> prop_pages;
    ComPtr<ID3D11Buffer> prop_sky_cb;
    const Geometry *prop_pages_src = nullptr;
    bool prop_cb_partial = false;
    std::uint64_t prop_pages_serial = ~std::uint64_t{0}, prop_pages_tserial = ~std::uint64_t{0};
    std::size_t prop_pages_records{};
    void sync_prop_lighting(const Geometry &geo, const ViewEffects &effects);
    // Constant buffer holding global lighting record `slot` (page-relative offset 16*(slot&4095) constants); null = use
    // the sky record. Pages are immutable and created on first reference.
    ID3D11Buffer *prop_lighting_page(std::uint32_t slot);
    // The resident prefix survives camera changes, append-only builds and buffer growth.
    // Slot zero belongs to the sky. A full rebuild invalidates the prefix in sync_prop_lighting.
    static_assert(sizeof(map::ModelInstanceGpu) == rsr::kIndexedRecordStride);
    ComPtr<ID3D11Buffer> prop_records;
    ComPtr<ID3D11ShaderResourceView> prop_records_srv;
    std::size_t prop_records_capacity{}, prop_records_uploaded{};
    map::ModelInstanceGpu prop_sky_record{};
    bool prop_indexed_bind = false, native_indexed_live = false;
    std::size_t prop_indexed_draws{};
    static bool prop_indexed_enabled();
    bool prop_records_reserve(std::size_t n);
    bool prop_records_ready();
    /* Retail CSM for the game shaders (MapSunCascades, map_viewport_shadow.hpp): planned in setup-native (constants for
     this frame's eye), redrawn cascades rendered in the shadow pass. Casters: solid world chunks plus every loaded prop
     model instance overlapping the cascade's light-space square (same fade / LOD-by-distance rules as the camera cull),
     depth_shadow-only materials included (retail draws them only into shadow maps); translucent/decal meshes skipped.
   */
    std::unique_ptr<MapSunCascades> sun_cascades;
    std::vector<SunCascade> sun_todo;
    // Moving models (map_animated_props.hpp): the visible ones are posed before the first pass of a frame.
    map::animated::Player prop_player;
    std::vector<std::uint32_t> moving_props; // instances of slots with a rig, for moving_serial
    std::uint64_t moving_serial{~std::uint64_t{0}};
    std::vector<SunCascadeRequest::Mover> sun_movers;
    void play_props(const Geometry &geo);
    std::vector<MapViewportShadowRange> sun_ranges;
    std::uint64_t sun_ranges_geometry{~std::uint64_t{0}}, sun_ranges_material{~std::uint64_t{0}};
    ComPtr<ID3D11Buffer> sun_instances;
    std::size_t sun_instances_capacity{};
    std::string sun_error;
    // Bounding sphere of the scene's objects (pick bounds cover world, terrain and props), refreshed when the caster
    // stamp changes.
    std::uint64_t sun_sphere_stamp{~std::uint64_t{0}};
    Vec3 sun_sphere_center{};
    double sun_sphere_radius{};
    void sun_caster_sphere(const Geometry &geo, std::uint64_t stamp);
    std::uint64_t sun_caster_stamp(const Geometry &geo) const;
    void render_sun_cascades(const Geometry &geo, const Camera &cam, const ViewEffects &effects);
    // translucent=false draws opaque prop meshes; true draws decal/transparent/additive ones.
    bool prop_native_split = false;
    // Set by the main opaque draw_props call: draw ModelMaterialBinding::prepass cuts (selection overlays skip it).
    bool prop_prepass_cut = false;
    /* true between draw_props' instanced-layout bind and its restore: the only place instanced_layout is bound */
    bool props_layout = false;
    /* draw_props: global lighting slot currently bound as the PS b3 window (-1 = unknown / ordinary), and the shader
    whose ordinary b3 still has to be restored after probe windows */
    std::int64_t b3_live = -1;
    const NativeShaderInfo *b3_info = nullptr;
    /* Exact per-bucket probe draw runs (adjacent equal slots), built once per committed
    cull and shared by every mesh of the bucket: [first,second) into prop_runs, begin/end relative to the bucket. */
    struct PropRun
    {
        std::uint32_t slot, begin, end;
    };
    std::vector<PropRun> prop_runs;
    std::vector<std::uint64_t> prop_run_stamp;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> prop_run_range;
    std::uint64_t prop_runs_serial = ~std::uint64_t{0};
    std::pair<std::uint32_t, std::uint32_t> prop_probe_runs(std::size_t bucket, std::size_t first, std::uint32_t count);
    std::vector<std::pair<double, std::size_t>> prop_sort_keys;
    template <class Bind> void draw_props(bool translucent, Bind &&bind_material)
    {
        static const bool skip_props = [] {
            const char *v = rsr::env_setting("RSR_PROFILE_SKIP");
            return v && std::strstr(v, "props");
        }();
        if (!prop_visible || !instance_buffer || skip_props)
            return;
        ID3D11RasterizerState *rs_entry = nullptr;
        context->RSGetState(&rs_entry);
        b3_live = -1;
        b3_info = nullptr;
        const bool records_ready = prop_lighting_pass && native_engine && prop_records_ready();
        if (records_ready)
        {
            auto *v = prop_records_srv.Get();
            context->PSSetShaderResources(rsr::kIndexedRecordSlot, 1, &v);
        }
        context->IASetInputLayout(instanced_layout.Get());
        props_layout = true;
        context->VSSetShader(instanced_vs.Get(), nullptr, 0);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        UINT strides[3] = {sizeof(Vertex), sizeof(PropInstanceGpu), sizeof(map::NativePropTangent)},
             offsets[3] = {0, 0, 0};
        unsigned pass = translucent ? 255u : 0u;
        /* Retail sorts translucent renderables back to front. Translucent prop models are drawn farthest first, keyed
     by the nearest visible instance's bounds centre; before this, model load order decided how additive and blended
     layers stacked (e.g. a haze shell vs. storm cloud layers), which also varied between runs. */
        const auto &draw_order = translucent ? prop_draw_order : active_models;
        if (translucent)
        {
            auto &keyed = prop_sort_keys;
            keyed.clear();
            for (const auto m : active_models)
            {
                const auto *g = prop_slots[m];
                if (!g)
                    continue;
                bool has = false;
                for (const auto &mesh : g->meshes)
                    if (mesh.pass != 0)
                    {
                        has = true;
                        break;
                    }
                if (!has)
                    continue;
                double c[3] = {0, 0, 0};
                if (g->source)
                    for (int k = 0; k < 3; ++k)
                        c[k] = (double(g->source->bounds_min[k]) + double(g->source->bounds_max[k])) * .5;
                double nearest = -1;
                for (unsigned level = 0; level < g->lod_count; ++level)
                {
                    const auto bucket = m * kPropLods + level;
                    const auto count = bucket < prop_counts.size() ? prop_counts[bucket] : 0u;
                    if (!count)
                        continue;
                    const std::size_t first = prop_offsets[bucket];
                    for (std::size_t i = first; i < first + count && i < prop_upload.size(); ++i)
                    {
                        const auto &r = prop_upload[i].rows;
                        const double x = r[0] * c[0] + r[1] * c[1] + r[2] * c[2] + r[3] - prop_sort_eye.x,
                                     y = r[4] * c[0] + r[5] * c[1] + r[6] * c[2] + r[7] - prop_sort_eye.y,
                                     z = r[8] * c[0] + r[9] * c[1] + r[10] * c[2] + r[11] - prop_sort_eye.z;
                        const double d = x * x + y * y + z * z;
                        if (nearest < 0 || d < nearest)
                            nearest = d;
                    }
                }
                if (nearest >= 0)
                    keyed.emplace_back(nearest, m);
            }
            std::stable_sort(keyed.begin(), keyed.end(),
                             [](const auto &a, const auto &b) { return a.first > b.first; });
            prop_draw_order.clear();
            for (const auto &k : keyed)
                prop_draw_order.push_back(k.second);
        }
        // Opaque props: native (game-shader) meshes first, then editor-shader meshes, so native_restore() runs once.
        const int split_passes = !translucent && prop_native_split ? 2 : 1;
        for (int split = 0; split < split_passes; ++split)
            for (const std::size_t model : draw_order)
            {
                if (prop_model_filter && (model >= prop_model_filter->size() || !(*prop_model_filter)[model]))
                    continue;
                auto *gpu = prop_slots[model];
                if (!gpu)
                    continue;
                bool bound = false;
                for (unsigned level = 0; level < gpu->lod_count; ++level)
                {
                    const auto bucket = model * kPropLods + level;
                    const auto count =
                        bucket < prop_counts.size() ? (portal_active ? portals.counts : prop_counts)[bucket] : 0u;
                    if (!count)
                        continue; /* models appended after this list was culled have no buckets yet */
                    const auto first = (portal_active ? portals.offsets : prop_offsets)[bucket];
                    /* the bucket's mirrored instances follow its normal ones: each draw splits there, culling the
       material's side (back without data) with the winding of its group */
                    const auto &mirrored_list = portal_active ? portals.mirrored : prop_mirrored;
                    const std::uint32_t normal =
                        count - (bucket < mirrored_list.size() ? std::min(count, mirrored_list[bucket]) : 0u);
                    auto split_draw = [&](const auto &m, std::uint32_t at, std::uint32_t n) {
                        const auto mode = m.binding ? m.binding->cull : D3D11_CULL_BACK;
                        for (std::uint32_t side = 0; side < 2; ++side)
                        {
                            const auto lo = std::max(at, side ? normal : 0u),
                                       hi = std::min(at + n, side ? count : normal);
                            if (lo < hi)
                            {
                                set_prop_cull(mode, side != 0);
                                context->DrawIndexedInstanced(m.index_count, hi - lo, m.first_index, 0, first + lo);
                            }
                        }
                    };
                    for (auto mi = gpu->lod_meshes[level]; mi < gpu->lod_meshes[level + 1]; ++mi)
                    {
                        const auto &mesh = gpu->meshes[mi];
                        if ((mesh.pass != 0) != translucent)
                            continue;
                        if (mesh.binding && mesh.binding->shadow_only)
                            continue; /* retail submits depth_shadow only to shadow maps */
                        if (static const char *hide = rsr::env_setting("RSR_MATERIAL_HIDE");
                            hide && mesh.binding && *mesh.binding)
                        {
                            char g[24];
                            std::snprintf(g, sizeof(g), "%016llx", static_cast<unsigned long long>(mesh.binding->guid));
                            if (std::strstr(hide, g))
                                continue;
                        } /* debug A/B: RSR_MATERIAL_HIDE=<hex guids> skips those materials */
                        if (split_passes > 1 &&
                            (!mesh.screen && mesh.binding && *mesh.binding && mesh.binding->native &&
                             !map::map_water_preview_kind(mesh.binding)) != (split == 0))
                            continue;
                        if (!bound)
                        {
                            bound = true;
                            ID3D11Buffer *buffers[3] = {gpu->vertices.Get(), instance_buffer.Get(),
                                                        gpu->tangents.Get()};
                            context->IASetVertexBuffers(0, 3, buffers, strides, offsets);
                            context->IASetIndexBuffer(gpu->indices.Get(), DXGI_FORMAT_R32_UINT, 0);
                        }
                        if (mesh.screen)
                        {
                            if constexpr (std::is_same_v<decltype(bind_material(mesh.binding, &mesh.layers)), bool>)
                            {
                                if (!bind_material(nullptr, nullptr))
                                    continue;
                            }
                            else
                                bind_material(nullptr, nullptr);
                            if (screen_face_view && screen_face_material)
                            {
                                ID3D11ShaderResourceView *views[4] = {screen_face_view.Get(), nullptr,
                                                                      screen_face_view.Get(), nullptr};
                                context->PSSetShaderResources(0, 4, views);
                                auto *cb = screen_face_material.Get();
                                context->PSSetConstantBuffers(4, 1, &cb);
                            }
                            split_draw(mesh, 0, count);
                            if (screen_face_view && screen_face_material)
                            {
                                ID3D11ShaderResourceView *none[4] = {};
                                context->PSSetShaderResources(0, 4, none);
                                auto *cb = fallback_material.Get();
                                context->PSSetConstantBuffers(4, 1, &cb);
                            }
                            b3_live = -1;
                            b3_info = nullptr;
                            continue;
                        }
                        auto f3pt = f3_now();
                        if (translucent && mesh.pass != pass)
                        {
                            pass = mesh.pass;
                            context->OMSetDepthStencilState(transparent_depth_state.Get(), 0);
                            context->RSSetState(pass == 1 ? decal_raster.Get() : raster.Get());
                        }
                        /* Retail alpha test in the depth prepass (ModelMaterialBinding::prepass): lay depth with the
        cut material's game PS (colour writes off), then the colour PS below draws at equal depth. Only game-shader
        opaque draws of such materials take the extra pass; the editor shader clips them in one draw (alpha_tested). */
                        struct DepthRestore
                        {
                            ID3D11DeviceContext *context = nullptr;
                            ID3D11DepthStencilState *state = nullptr;
                            UINT ref = 0;
                            ~DepthRestore()
                            {
                                if (!context)
                                    return;
                                context->OMSetDepthStencilState(state, ref);
                                if (state)
                                    state->Release();
                            }
                        } depth_restore;
                        if (prop_prepass_cut && !translucent && prop_native_split && depth_equal_state &&
                            depth_only_blend && !mesh.screen && mesh.binding && *mesh.binding &&
                            mesh.binding->native && mesh.binding->prepass && *mesh.binding->prepass &&
                            !map::map_water_preview_kind(mesh.binding))
                        {
                            bool cut_ok = true;
                            if constexpr (std::is_same_v<decltype(bind_material(mesh.binding, &mesh.layers)), bool>)
                                cut_ok = bind_material(mesh.binding->prepass.get(), nullptr);
                            else
                                bind_material(mesh.binding->prepass.get(), nullptr);
                            if (cut_ok)
                            {
                                depth_restore.context = context.Get();
                                context->OMGetDepthStencilState(&depth_restore.state, &depth_restore.ref);
                                context->OMSetBlendState(depth_only_blend.Get(), nullptr, 0xffffffff);
                                split_draw(mesh, 0, count);
                                context->OMSetDepthStencilState(depth_equal_state.Get(), 0);
                            }
                            b3_live = -1; /* the cut bind may have rebound PS b3 */
                        }
                        /* probe-lit meshes own PS b3 (per-instance windows): the engine bind leaves it alone, so the
        ordinary b3 is only restored before a consumer that needs it (non-probe mesh, or after the last prop draw) */
                        bool want_probe = prop_lighting_pass && native_engine && mesh.binding && mesh.binding->native &&
                                          probe_lit(*mesh.binding->native);
                        if (!native_drawing)
                        {
                            b3_live = -1;
                            b3_info = nullptr;
                        }
                        auto bind_mesh = [&] {
                            bool ok = true;
                            if constexpr (std::is_same_v<decltype(bind_material(mesh.binding, &mesh.layers)), bool>)
                                ok = bind_material(mesh.binding, &mesh.layers);
                            else
                                bind_material(mesh.binding, &mesh.layers);
                            return ok;
                        };
                        /* probe-indexed PS variant: every instance of the bucket in one draw (record index in instance
        extra.y); while its stages compile, or without a variant, the probe-run windows below */
                        bool bound_ok = true, indexed = false;
                        if (want_probe && records_ready && mesh.binding->native_indexed)
                        {
                            prop_indexed_bind = true;
                            bound_ok = bind_mesh();
                            prop_indexed_bind = false;
                            indexed = bound_ok && native_drawing && native_indexed_live;
                            if (indexed)
                                want_probe = false;
                        }
                        if (!indexed)
                        {
                            if (want_probe)
                                native_engine->set_external_constant_buffer(3, true);
                            bound_ok = bind_mesh();
                            if (want_probe)
                                native_engine->set_external_constant_buffer(3, false);
                        }
                        if (!native_drawing)
                        {
                            b3_live = -1;
                            b3_info = nullptr;
                        }
                        if (!bound_ok)
                            continue;
                        g_f3p[0] += std::chrono::duration<double, std::milli>(f3_now() - f3pt).count();
                        ++g_f3c[0];
                        f3pt = f3_now();
                        if (want_probe && native_drawing)
                        {
                            auto window = [&](std::uint32_t slot) {
                                if (slot >= prop_lighting_records)
                                    slot = 0;
                                if (std::int64_t(slot) == b3_live)
                                    return;
                                ID3D11Buffer *cb = prop_lighting_page(slot);
                                UINT constant = cb ? 16 * (slot & ((1u << kPropPageShift) - 1)) : 0, constants = 16;
                                if (!cb)
                                    cb = prop_sky_cb.Get();
                                context1->PSSetConstantBuffers1(3, 1, &cb, &constant, &constants);
                                b3_live = slot;
                            };
                            const auto [begin, end] = prop_probe_runs(bucket, first, count);
                            for (auto r = begin; r < end; ++r)
                            {
                                const auto &run = prop_runs[r];
                                window(run.slot);
                                split_draw(mesh, run.begin, run.end - run.begin);
                            }
                            g_f3c[2] += end - begin;
                            g_f3p[2] += std::chrono::duration<double, std::milli>(f3_now() - f3pt).count();
                            f3pt = f3_now();
                            prop_lighting_draws += end - begin;
                            b3_info = &*mesh.binding->native;
                            g_f3p[3] += std::chrono::duration<double, std::milli>(f3_now() - f3pt).count();
                        }
                        else
                        {
                            if (b3_info)
                            {
                                if (native_drawing && mesh.binding && mesh.binding->native)
                                    native_engine->restore_constant_buffer(context.Get(), *mesh.binding->native, 3);
                                b3_live = -1;
                                b3_info = nullptr;
                            }
                            split_draw(mesh, 0, count);
                            ++g_f3c[3];
                            if (indexed)
                                ++prop_indexed_draws;
                            g_f3p[4] += std::chrono::duration<double, std::milli>(f3_now() - f3pt).count();
                        }
                    }
                }
            }
        if (b3_info)
        {
            if (native_drawing && native_engine)
                native_engine->restore_constant_buffer(context.Get(), *b3_info, 3);
            b3_info = nullptr;
        }
        b3_live = -1;
        if (records_ready)
        {
            ID3D11ShaderResourceView *empty = nullptr;
            context->PSSetShaderResources(rsr::kIndexedRecordSlot, 1, &empty);
        }
        props_layout = false;
        context->IASetInputLayout(layout.Get());
        context->VSSetShader(vs.Get(), nullptr, 0);
        bind_world_streams();
        if (translucent)
        {
            context->OMSetDepthStencilState(depth_state.Get(), 0);
            context->RSSetState(raster.Get());
        }
        else
            context->RSSetState(rs_entry);
        if (rs_entry)
            rs_entry->Release();
    }
    Vec3 light_eye{1e30, 1e30, 1e30};
    bool light_enabled = true;
    std::size_t light_active{};
    std::vector<std::uint32_t> light_order;

  public:
    void set_partial_upload(const std::vector<std::pair<std::size_t, std::size_t>> *ranges);
    /* set per frame by the viewport: this upload's geometry kept the previous prop set (poll_build adopted its
     * serials), so the upload alone needs no synchronous prop re-cull */
    void set_props_unchanged(bool unchanged);

  private:
    bool props_unchanged = false;

  public:
    bool props_pending() const;
    bool native_pending() const;
    bool shaders_pending() const;
    // Drawn by the next view render, once.
    void set_blend_overlay(MapBlendOverlay overlay);
    void set_gizmo_transform(const GizmoTransform &transform);
    std::size_t active_point_lights() const;
    std::size_t visible_props() const;
    std::uint64_t visible_prop_triangles() const;

  private:
    bool visible_chunk(const RenderChunk &chunk, const Camera &cam, unsigned height, Vec3 forward, Vec3 right, Vec3 up,
                       Vec3 drag, const ViewEffects &effects) const;
    // CPU draw lists use a widened frustum (GPU culling stays exact), so they are
    // only rebuilt after a noticeable camera move instead of every frame.
    static bool camera_moved(const std::array<float, 24> &old, const float (&p)[24]);
    /* Re-elect the ocean source only when bindings or water detection change. */
    std::uint64_t binding_epoch = 0, ocean_epoch = ~std::uint64_t{0};
    unsigned ocean_detection = 0;
    const ModelMaterialBinding *ocean_source = nullptr;
    struct ChunkTarget
    {
        std::size_t chunk;
        unsigned layer;
    };
    using MaterialIdentity = std::pair<std::uint64_t, std::string>;
    std::map<MaterialIdentity, std::vector<ChunkTarget>> unresolved_materials;
    // Painted pairs (base, top) still waiting for the game blend material, and the chunks that draw with one.
    std::map<std::pair<std::string, std::string>, std::vector<std::size_t>> unresolved_blends;
    std::vector<unsigned char> chunk_blend_ready;
    // A painted pair without its game blend material: only the editor shader can mix the layers' own materials.
    bool chunk_unblended(std::size_t i) const
    {
        return i < chunk_materials.size() && chunk_materials[i].blend &&
               !(i < chunk_blend_ready.size() && chunk_blend_ready[i]);
    }
    std::uint64_t binding_catalog{};
    void update_bindings();
    unsigned width = 0, height = 0, msaa_samples = 1;
    bool antialias_requested = true;
    void poll_counters();
    bool stage_counters(std::size_t triangle_count);
#include "map_world_streams.inl"
    std::size_t last_upload_blocks{};
    bool chunks_unchanged{};
    // (Re)uploads the chunk tables' chunk data; arguments also recreates their indirect argument buffers.
    std::unique_ptr<map::MapParticleViewport> placed_effects;
    // Read-only view of `depth`; with MSAA a single-sample copy of it with all 3 views.
    ComPtr<ID3D11DepthStencilView> effect_depth_read, effect_depth_write;
    ComPtr<ID3D11Texture2D> effect_depth;
    ComPtr<ID3D11ShaderResourceView> effect_depth_srv;
    map::ParticleViewFrame effect_view(unsigned w, unsigned h, const Camera &cam, const float (&p)[24], float far_plane);
    void step_placed_effects(const map::ParticleViewFrame &view, const Geometry &geo, Vec3 drag);
    void draw_placed_effects(map::ParticleViewFrame view, const Geometry &geo, const ViewEffects &effects,
                             ID3D11ShaderResourceView *cube, ID3D11RenderTargetView *rt);
    void upload_chunk_tables(std::size_t solid, bool arguments);
    void upload_chunks(const Geometry &geometry);

  public:
    void set_test_material(ID3D11ShaderResourceView *texture = nullptr, ID3D11Buffer *parameters = nullptr,
                           ID3D11SamplerState *sampler = nullptr);
    const std::string &studio_shadow_error() const;
    const MapViewportShadowStatus *studio_shadow_status() const;
    ID3D11ShaderResourceView *current_image() const;
    ID3D11ShaderResourceView *linear_image() const;
    // Placed effects that cannot be shown, with the reason; null when the map has none.
    const std::vector<std::string> *effect_problems() const;
    unsigned antialias_samples() const;
    bool temporal_active() const;
    const std::string &temporal_error() const;
    const CullingStats &culling_stats();
    explicit Canvas(ID3D11Device *d);
    ID3D11ShaderResourceView *render(unsigned w, unsigned h, const Camera &cam, const Geometry &geo, Vec3 preview = {},
                                     bool upload = true, const ViewEffects &effects = {},
                                     ID3D11ShaderResourceView *cube = nullptr, unsigned mip_levels = 1,
                                     const MapCubemapFace *capture = nullptr,
                                     ID3D11ShaderResourceView *sky_background = nullptr);
};
enum class AuthoringMode
{
    None,
    TerrainPaint,
    Decal,
    Vegetation,
    Particles,
    Water
};
struct OutlineRow
{
    ObjectId id{};
    std::string label;
    unsigned char kind{};
    bool expandable{};
    ObjectId owner{}; // the entity (or terrain) the row belongs to: rows of a group are ordered by it
    std::size_t count{};
}; // kind 0 entity,1 brush,2 terrain,3 group header (label=classname, count=entities); empty label: formatted on
   // display from the document entity `owner`
// One outliner group (classname, or Terrain/Decal): its rows in owner order, kept current per edit from the journal.
struct OutlineGroup
{
    std::string name;
    std::vector<OutlineRow> rows;
    std::size_t count{}; // entity and terrain rows (brush rows excluded)
};
struct TerrainLodCacheEntry
{
    Vec3 center{};
    double radius{};
    bool distant{}, attempted{};
    TerrainPreviewLod plan;
    std::string error;
};
// Auto 3D sky of one prop set (compute_auto_sky); signature 0 = none.
struct AutoSkyResult
{
    bool computed{}, active{}, camera_valid{};
    Vec3 origin{};
    std::unordered_set<ObjectId> ids;
    std::vector<std::uint32_t> indices;
    SkyCameraDraft camera{};
    Geometry geometry;
    std::uint64_t signature{};
};
AutoSkyResult compute_auto_sky(const Document &document, const Geometry &g);
struct BuildJob;
struct BuildJobDeleter
{
    void operator()(BuildJob *) const;
};
struct SaveJob; // map_editor_save_job.inl
struct SaveJobDeleter
{
    void operator()(SaveJob *) const;
};
namespace brush_presets
{

constexpr int page = 6;
enum Kind
{
    Block,
    Wall,
    Platform,
    Column,
    Door,
    Window,
    Steps,
    Room,
    Building,
    Wedge,
    Custom
};
constexpr const char *names[] = {"Block",        "Wall",   "Platform", "Column",   "Doorway",
                                 "Window frame", "Stairs", "Room",     "Building", "Wedge",  "Custom brushes"};
// One stacked section of a non-enterable building shell, listed bottom to top.
// Model tiers stack an existing game model, spaced by its own bounds height.
// Brush tiers stack solid floor blocks with a separator band (no interiors).
struct Tier
{
    bool model = true;
    std::string asset;           // model path from the loaded catalog
    int repeat = 1, yaw = 0;     // stacked copies; model yaw in degrees
    int inset = 0, height = 192; // brush tiers: setback from the footprint edge, floor pitch
    bool operator==(const Tier &) const = default;
};
struct BuildingOptions
{
    std::vector<Tier> tiers;
    int band = 16, ledge = 8, roof = 0; // separator slab height, its outward overhang, roof cap thickness
    std::string facade, band_material, roof_material;
    bool operator==(const BuildingOptions &) const = default;
};
struct Options
{
    Kind kind = Block;
    int width = 128, depth = 128, height = 128, thickness = 16, steps = 12;
    int count = 1, axis = 2, pitch = 0;
    bool roof = true;
    bool ramp = true; // Steps: invisible clip ramp over the flight
    BuildingOptions building;
};
const char *tier_role(size_t i, size_t n);
Options defaults(Kind kind);
std::string serialize_building(const Options &o);
bool parse_building(std::string_view text, Options &result, std::string &error);
// Data the generator needs from loaded assets; the editor answers from the asset catalog.
struct Resolved
{
    enum State
    {
        Ready,
        Pending,
        Unusable
    } state = Unusable;
    std::string why;
    Vec3 low{}, high{}; // model: bind-pose bounds; material: high.x/high.y = texture mapping size
};
struct Assets
{
    std::function<Resolved(const std::string &)> model, material;
};
// Texture fitting for a generated box, applied after the box reaches its final position.
struct Fit
{
    enum Mode
    {
        None,
        Facade,
        Uniform
    } mode = None;
    double width = 0, height = 0, unit = 0; // material mapping size; world units per texture height (uniform)
    Vec3 low{}, high{};
};
struct Prop
{
    std::string model;
    Vec3 position{}, low{}, high{};
    int yaw = 0;
};
struct Geometry
{
    std::vector<Brush> brushes;
    std::vector<Fit> fits; // empty, or parallel to brushes
    std::vector<Prop> props;
    std::vector<std::array<Vec3, 2>> edges;
    Vec3 low{}, high{};
};
struct Panel
{
    Options options;
    Geometry preview;
    std::vector<Brush> custom;
    Vec3 origin{};
    bool dirty = true, visible = true, pending = false;
    bool editing = false; // a generator shape is open below the Presets browser
    bool arm = false;     // start its placement hologram as soon as it generates
    int frame = -10, game_frame = -10;
    bool browse_maps = true;
    std::string material, error;
};
void fit_uv(Brush &b, const Fit &f);
bool capture(Panel &p, std::vector<Brush> source, bool stack, std::string &error);
bool generate(Panel &p, const std::string &material, const Assets *assets = nullptr);
void payload(const Panel &p, std::string_view classname, std::vector<Brush> &brushes, std::vector<Entity> &entities);
void refit(const std::vector<Fit> &fits, std::vector<Brush> &world, const std::function<Vec3(Vec3)> &to_world);
bool insert(Editor &editor, const Panel &p, std::string &error, std::string_view classname = {});
// Saved presets of any content live in the quick preset library (map_editor_quick_presets.hpp), one object each:
//   kind "group":    {"document": <project document (map_project_io)>}, brushes and entities local to their base
//                    centre (footprint centre, lowest point at z = 0). A legacy .rbrush file is such a document.
//   kind "building": {"building": <.rbuilding text>}, a building parameter set.
//   kind "shape":    {"shape": <template name>}, a generator template the Presets browser lists itself.
constexpr const char *group_kind = "group", *building_kind = "building", *shape_kind = "shape";
std::string raw_text(const char *key, std::string_view text);
std::string raw_member_text(const std::string &raw, const char *key);
bool group_from_project(std::string_view project, std::string &raw, std::string &error);
bool group_raw(std::vector<Brush> brushes, std::vector<Entity> entities, std::string &raw, std::string &error);
bool group_payload(const std::string &raw, std::vector<Brush> &brushes, std::vector<Entity> &entities,
                   std::string &error);
void test_templates();
} // namespace brush_presets

#include "map_editor_edit_ops_types.inl"

struct State
{
    brush_presets::Panel presets;
    spawn_markers::Draft spawn_marker;
    bool world_cache_pending{};
    bool terrain_preview_lod = true;
    double terrain_lod_distance = 2048;
    TerrainPreviewLodOptions terrain_lod_options;
    std::uint64_t terrain_lod_revision{~std::uint64_t{0}}, terrain_lod_settings{}, terrain_lod_cached_settings{},
        terrain_lod_view_generation{};
    std::map<ObjectId, TerrainLodCacheEntry> terrain_lod_cache;
    std::size_t terrain_lod_cache_bytes{}, terrain_lod_source{}, terrain_lod_rendered{}, terrain_lod_layers{};
    MapCoverCandidatePanelState cover_candidates;
    MapBakedScenePanelState baked_scene;
    std::unique_ptr<MapCubemapService> cubemap;
    MapCubemapOptions cubemap_options;
    ViewEffects effects = remembered_view_effects;
    std::string cubemap_path = "reflection.dds";
    std::uint64_t uploaded_geometry_generation{~std::uint64_t{0}}, geometry_generation{},
        asset_preview_revision{~std::uint64_t{}}, auto_sky_prop_serial{~std::uint64_t{0}};
    bool asset_marker_rebuild{}, asset_append_more{};
    bool demo_capture{}, live_reflections{}, show_shortcuts{};
    bool show_cheat_sheet{}, cheat_turn{}; // the Cheat Sheet, and a page of it asked for
    std::string cheat_page, cheat_find;
    float live_reflection_hz = 1;
    unsigned live_reflection_resolution = 128;
    double last_reflection_time = -100;
    Vec3 last_reflection_eye{};
    std::uint64_t last_reflection_geometry{}, last_reflection_material{};
    MapGizmoMode gizmo_mode = MapGizmoMode::Move;
    GizmoTransform gizmo_preview;
    double gizmo_start_angle{}, gizmo_total_angle{}, gizmo_last_angle{};
    bool gizmo_transform_drag{};
    bool light_guides = true, light_guides_selected_only = true, reflection_capture_guide = false;
    float light_guide_threshold = .05f;
    MapWaterEditPanelState water_edit;
    MapBakedPreviewPanelState baked_preview;
    CompileBounds water_bounds{{-128, -128, 0}, {128, 128, 64}};
    std::string water_material;
    AuthoringMode authoring{AuthoringMode::None};
    TerrainPaintOptions terrain_paint;
    DecalOptions decal{.surface_offset = 0};
    double decal_scale{1};
    VegetationScatterOptions vegetation;
    ParticlePlacementOptions particle;
    std::vector<TerrainPoint> authoring_stroke;
    Vec3 authoring_normal{0, 0, 1};
    bool authoring_drag{};
    std::uint64_t stroke_revision{};
    ObjectId paint_layer{};
    bool live_paint_transaction{};
    TerrainPaintOptions live_paint_options;
    TerrainPaintStats live_paint_stats;
    std::vector<FaceRef> live_paint_faces; // brush faces this stroke turned into terrain
    std::vector<FaceRef> fresh_terrain_faces; // the same, across strokes, until the view shows them as terrain
    std::size_t live_paint_processed{};
    double live_paint_time = -1e30;
    std::string effect_filter, model_filter, manual_model;
    std::uint64_t catalog_document_revision{~std::uint64_t{}}, catalog_assets_revision{~std::uint64_t{}};
    std::vector<std::string> effect_catalog, model_catalog;
    std::vector<std::size_t> effect_matches, model_matches;
    std::string effect_match_filter, model_match_filter;
    bool effect_matches_dirty = true, model_matches_dirty = true;
    Editor editor;
    mutable std::uint64_t selection_cache_revision{~std::uint64_t{0}};
    mutable std::unordered_set<ObjectId> selection_cache;
    std::uint64_t rendered_revision = ~std::uint64_t{};
    bool prop_scatter_preview_pending{}; // preview requested; runs once the (background) build has installed
    Camera camera;
    std::unique_ptr<Canvas> canvas, sky_canvas;
    std::unique_ptr<Geometry> geometry_owner = std::make_unique<Geometry>();
    Geometry sky_geometry;
    Geometry auto_sky_geometry;
    SkyCameraDraft auto_sky_camera;
    bool auto_sky_probe_valid{};
    Vec3 auto_sky_probe_origin{};
    AutoSkyResult auto_sky_pending;
    rsr::map::Task<AutoSkyResult> auto_sky_job;
    std::uint64_t auto_sky_job_serial{};
    std::uint64_t auto_sky_failed_serial{}; // prop set whose sky job threw: not relaunched until the prop set changes
    Vec3 auto_sky_job_origin{};
    std::uint64_t auto_sky_pending_serial{}, auto_sky_signature{};
    std::uint64_t props_same_generation{
        ~std::uint64_t{0}}; /* geometry_generation whose install kept the previous prop set */
    std::uint64_t auto_sky_generation{~std::uint64_t{0}};
    bool auto_sky_wanted = false, auto_sky_active = false, auto_sky_upload = false;
    int sky_canvas_source = 0;
    Geometry &geometry() { return *geometry_owner; }
    const Geometry &geometry() const { return *geometry_owner; }
    SceneGeometryHistory<std::unique_ptr<Geometry>> geometry_history;
    std::list<GeometryDelta> geometry_deltas;
    std::size_t geometry_delta_bytes{};
    std::map<std::uint64_t, std::uint64_t> geometry_aliases;
    std::optional<SceneGeometryHistory<std::unique_ptr<Geometry>>::Key> geometry_key;
    // Editor::load_generation() the geometry history belongs to: a document load ends every state it can restore.
    std::uint64_t geometry_history_load{};
    std::uint64_t sky_geometry_generation{~std::uint64_t{0}}, sky_preview_serial{~std::uint64_t{0}};
    bool sky_preview_active{}, rebuild = true;
    std::filesystem::path pending_vpk;
    // Retail map VPK extraction off the UI thread: (extracted BSP, error). Jobs run one at a time; a result is
    // discarded when another map open was requested after it started (open_requests changed).
    rsr::map::Task<std::pair<std::filesystem::path, std::string>> vpk_job;
    std::uint64_t open_requests{}, vpk_job_request{}, vpk_job_revision{};
    bool show_retail_maps{};
    std::vector<map::RetailMapVpk> retail_maps;
    std::string retail_maps_error;
    // Game-folder VPK scan for the retail map list, run off the UI thread (it parses every map directory VPK).
    rsr::map::Task<std::pair<std::vector<map::RetailMapVpk>, std::string>> retail_maps_job;
    bool unsaved_import = false, apex_s3_import = false;
    std::filesystem::path path, pending_open_path, import_source;
    bool started = false;
    std::optional<StartingMap> pending_start; // chosen to start on, waiting for the question about unsaved changes
    std::string start_problem;                // why the remembered starting map is not open; empty when it is
    std::uint64_t start_request{};            // open_requests of a starting map still being unpacked
    bool offer_reference_map = false, show_start_menu = false, start_file_missing = false;
    std::string status = "New map", material = "common/caulk", filter, scene_filter;
    std::unique_ptr<MapRecoveryService> recovery;
    std::vector<RecoveryEntry> recovery_entries;
    std::optional<RecoveryEntry> pending_recovery;
    std::string recovery_message;
    bool show_recovery_popup{}, recovery_clock_started{};
    int recovery_selection = -1;
    std::uint64_t recovery_observed{}, recovery_saved = ~std::uint64_t{};
    double recovery_edited{}, recovery_requested{};

    float scene_fraction = .48f, ortho_scale = .5f;
    ImVec2 ortho_center{};
    int ortho_axis = 0, scene_open = 0, right_tab = -1, active_right_tab = 0;
    bool show_terrain_tools = true, show_unsaved_popup = false, show_bridge_popup = false,
         auto_focus = false;
    int inspector_tab = 0;
    std::uint64_t material_revision = ~std::uint64_t{};
    std::vector<std::string> material_names;
    /* prop id -> Geometry::props slot, rebuilt when the props array changes identity or size (ids validated per lookup)
     */
    std::vector<std::uint32_t> prop_index;
    const void *prop_index_geometry = nullptr;
    const void *prop_index_data = nullptr;
    std::size_t prop_index_size = 0;
    bool prop_index_ok = false;
    std::string material_plan_source, material_plan_error;
    WorldMaterialBindingPlan material_plan;
    // Placed models are static props unless the user picks another class (remembered across sessions,
    // model_picker::remember_place_class); gameplay presets keep the classes their data names.
    bool place_static_props = true;
    // Models pane: the class placed models get (empty: static or dynamic prop by place_static_props) and the keys
    // the user set for it. Keys the user did not set are never written.
    std::string place_class;
    Entity place_settings;
    bool show_primitives{}, show_displacements{}, terrain_surface_normal{}, fill_centered{};
    double fill_footprint{}; // 0 = from model bounds
    // Placement hologram (map_editor_placement.inl). The last placed payload stays live: a regenerating panel
    // (primitives) keeps editing it while it stays selected and nothing else changed.
    struct PlaceHologram
    {
        enum Source
        {
            Fixed,
            Primitive,
            BrushPreset,
            Authoring
        }; // Authoring: an authoring tool's own hologram; Esc also leaves the tool
        std::vector<Brush> brushes;
        std::vector<Entity> entities;
        std::vector<TerrainMesh> terrains; // local: base centre at the origin
        std::array<Vec3, 3> basis{Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}};
        int axis = 2, source = Fixed;
        std::string typed;
        Vec3 at{};
        bool ready{};
        std::vector<Brush> shown;
        std::vector<Entity> shown_entities;
        std::vector<TerrainMesh> shown_terrains;
        std::uint64_t shown_serial{}; // new value whenever shown* change (place_refresh)
        bool entity_keys{};           // 1 entity picked by its class: the Place pane edits its keys before the click
        std::uint64_t armed_serial{}; // new value for each begin_placement, so a pane knows its own hologram
        std::vector<std::array<Vec3, 2>> edges; // turned and rested on z=0
        Vec3 rest{};                            // lift that rests the turned payload on z=0
        bool keeps_height{};                    // built on z=0: parts above it stay above the surface
        std::size_t
            models_loaded{}; // payload models whose mesh was loaded at the last refresh (their bounds join the rest)
        // Drag to size: the payload stretched across the dragged footprint (x, y) about its footprint centre.
        Vec3 stretch{1, 1, 1}, centre{}, anchor{}, footprint{};
        bool sizing{}, dragged{};
        // Pull height after a base drag: the payload's own height, the cursor at the start, screen pixels per unit up.
        bool lifting{};
        double lift_base{};
        ImVec2 lift_mouse{}, lift_per_unit{};
        // Optional last step on the placed world brushes and entities (same order as the payload); to_world maps a
        // payload point to the world.
        std::function<void(std::vector<Brush> &, std::vector<Entity> &, const std::function<Vec3(Vec3)> &to_world)>
            finish;
        bool empty() const { return brushes.empty() && entities.empty() && terrains.empty(); }
    } place;
    std::string surface_typed; // degrees typed for a surface tool that turns (decals)
    std::vector<ObjectId> place_live;
    std::uint64_t place_live_revision{};
    Vec3 place_live_at{};
    std::array<Vec3, 3> place_live_basis{Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}};
    Vec3 place_live_stretch{1, 1, 1};
    BrushPrimitiveUiState primitives;
    FaceSurfaceOptions displacement_options;
    std::string displacement_status;
    MapPropScatterState prop_scatter;
    bool material_paint_mode{}, material_stroke{};
    ObjectId material_stroke_id{}, material_settings_id{};
    double material_brush_time = -1e30;
    TerrainMaterialPaintOptions material_brush;
    MapMaterialAuditState material_audit;
    TerrainStitchOptions terrain_stitch;
    bool marquee_active = false, marquee_add = false, marquee_started = false;
    double marquee_started_at{};
    ImVec2 marquee_start{};
    std::uint64_t marquee_revision{};
    std::vector<ObjectId> marquee_selection;
    std::vector<MarqueeCandidate> marquee_candidates;
    ImVec2 viewport_origin{}, viewport_size{};
    bool move_tool = true, move_grid = true, move_objects = true, move_started = false, move_toggle_on_click = false;
    ObjectId move_clicked{};
    // Repeat clicks on 1 spot step through every object under the cursor. The record of the last such click holds
    // while the cursor, view, document and selection are unchanged.
    struct ClickCycle
    {
        bool armed = false, mesh = false;
        ImVec2 mouse{};
        Vec3 eye{}, forward{};
        std::uint64_t load{}, revision{}, selection{};
        ObjectId id{};
        std::size_t face_index{};
    } click_cycle;
    ObjectId move_cycle_next{}; // selected when the pressed object is released without a drag
    Camera gesture_camera;
    ImVec2 gesture_origin{}, gesture_size{};
    int move_plane = 5;
    Vec3 move_anchor{}, move_normal{};
    MoveSnapBounds move_bounds;
    std::vector<MoveSnapBounds> move_targets;
    rsr::map::SharedTask<MoveBoundsTree> move_targets_tree; // over move_targets, built on a worker at drag start
    std::unordered_set<ObjectId> move_excluded;
    std::vector<ObjectId> move_selection;
    std::uint64_t move_revision{};
    Vec3 move_contact{};
    bool move_contact_valid{};
    // Collide (default): moves and placement stop at contact with any object. Off allows overlap. Editor only.
    bool move_solid = true, move_blocked = false;
    MoveCollider move_collider;
    // Worker build of the move-collision universe (refresh_move_universe), for this load, revision and sources key.
    rsr::map::Task<std::shared_ptr<MoveCollider::Universe>> move_universe_job;
    std::uint64_t move_universe_job_load{}, move_universe_job_revision{}, move_universe_job_key{};
    // Placement hologram: a payload of move_collider's kept universe, begun for this payload serial and universe stamp.
    std::uint64_t place_collider_serial{}, place_collider_stamp{};
    Vec3 place_valid_at{};
    bool place_valid{};
    // Where the cursor put the hologram before Collide moved it; place_moved: Collide moved it (shown with a line).
    Vec3 place_wanted{};
    bool place_moved{};
    // Why the hologram is not where the cursor points (shown in the status bar while it holds; empty when it is).
    std::string place_reason;
    bool trigger_preview_positioned = false;
    std::uint64_t trigger_template_generation{};
    bool trigger_preview = true;
    int trigger_drag_axis = -1;
    unsigned viewport_click_route =
        0; /* last left-click routing through the viewport (bits: item rect, item window, item hovered, loading block,
              disabled, content hoverable, final hovered, handle hit, select path) */
    ImVec2 trigger_drag_mouse{}, trigger_drag_direction{};
    double trigger_drag_extent{};
    Vec3 trigger_drag_min{}, trigger_drag_max{};
    bool trigger_drag_dirty{};
    MapTriggerDesignerState trigger_designer;
    std::optional<TriggerDraft> checked_trigger_draft;
    bool trigger_can_place{};
    std::string trigger_placement_error;
    GameplaySurfacePanelState gameplay_surface;
    bool face_mode{};
    std::optional<FaceRef> selected_face;
    std::uint64_t face_revision{};
    UVProjection face_uv;
    double face_offset = 16;
    std::string face_status;
    MapNpcPanelState npc_panel;
    MapAudioPanelState audio_panel;
    int authoring_page{};
    MapZiplinePanelState zipline_panel;
    MapSkyboxPanelState skybox_panel;
    GeometryTransformPanelState transform_panel;
    HydraulicErosionOptions hydraulic;
    HydraulicErosionStats hydraulic_stats;
    BrushClipOptions brush_clip;
    TerrainBrushMode terrain_brush_mode{TerrainBrushMode::RaiseLower};
    bool terrain_stroke = false;
    ObjectId terrain_stroke_id{};
    double terrain_brush_time = -1e30;
    float terrain_hardness = .3f, terrain_talus = 30, terrain_flatten_height{};
    bool terrain_sample_height = true;
    TerrainBrushOptions live_sculpt_options;
    std::uint64_t terrain_stroke_revision{};
    bool terrain_projected_xy = true, terrain_preserve_boundary = false;
    TerrainFalloff terrain_falloff{TerrainFalloff::Smooth};
    // Footprint shape of every terrain brush (sculpt, Paint layer, Terrain paint); toolbar Shape pill.
    TerrainBrushShape terrain_brush_shape{TerrainBrushShape::Circle};
    float terrain_noise_scale = 128, terrain_terrace_step = 32, terrain_terrace_offset{};
    int terrain_noise_octaves = 3;
    std::uint64_t terrain_noise_seed = 1;
    bool terrain_pick_height{}, terrain_anchor_valid{};
    Vec3 terrain_anchor{};
    std::size_t terrain_stroke_stamps{};
    std::uint64_t model_budget_generation{};
    double last_grid_wheel = -1e30;
    float grid = 16, speed = 320, sculpt_radius = 128, sculpt_strength = 64;
    int terrain_cells = 32;
    float terrain_spacing = 32;
    float terrain_thickness = 64; // Thicken: underside depth in units
    bool sculpt_mode = false, paint_mode = false;
    bool show_grid = true, show_import_sky_planes = false, wire = false, flying = false;
    Vec3 drag{};
    int drag_axis = -1;
    ImVec2 drag_start{}, drag_direction{};
    float drag_pixels = 1;
    int pending = 0;
    float cube = 128;
    double asset_rebuild_time = -1e30, last_build_seconds = 0;
    // Selection-only GPU updates: partial_generation==geometry_generation while every change since the last upload was
    // a selection change; selection_dirty lists the combined (solid, then lines) vertex ranges whose flag changed.
    std::uint64_t partial_generation{~std::uint64_t{0}};
    std::vector<std::pair<std::size_t, std::size_t>> selection_dirty;
    std::uint64_t outline_revision{~std::uint64_t{0}}, outline_generation{},
        outline_built_generation{~std::uint64_t{0}};
    std::string outline_filter;
    // Outliner model (map_editor_outliner.inl): groups in creation order (slots never move), the name order for display,
    // and the group slot of every listed entity/terrain id, so an edit re-rows only the objects the journal names.
    std::vector<OutlineGroup> outline_groups;
    std::vector<std::uint32_t> outline_group_order;
    std::unordered_map<std::string, std::uint32_t> outline_group_slot;
    std::unordered_map<ObjectId, std::uint32_t> outline_member;
    std::vector<ObjectId> outline_touched; // entities expanded or collapsed since the last frame
    std::unordered_set<ObjectId> outline_collapsed;
    std::unordered_set<std::string> outline_groups_open;
    bool hide_point_markers{rsr::env_setting("RSR_HIDE_MARKERS") != nullptr} /* debug A/B */, show_marker_labels{true},
        hide_decals{}, hide_triggers{};
    std::string hidden_prefixes;
    std::uint64_t visibility_generation{}, marker_generation{};
    Vec3 marker_eye{};
    std::size_t terrain_lod_cache_limit = editor_cache_budget();
    std::uint64_t transformable_selection{~std::uint64_t{0}},
        transformable_revision{~std::uint64_t{0}};
    bool transformable_cache{};
    // Scale gizmo drag from the centre handle: all axes, or the axis locked with the modal axis keys (-1 none).
    bool gizmo_scale_all{};
    int gizmo_scale_lock = -1;
    entity_io::Panel io_panel;
    SkyboxWorkflow skybox_wf; // Skybox panel: detected 3D-skybox content, isolate/place state, presets
    std::string io_class;
    std::string goto_filter, goto_cached_filter;
    std::uint64_t goto_revision{~std::uint64_t{0}};
    std::vector<ObjectId> goto_matches;
    EditOps edit_ops;
    NoteSelection note_selection; // map_editor_multi_select.inl
    std::uint64_t note_anchor{};
    RangeAnchor range_anchor;
    bool view_pending{}; // the project was opened before the saved views were read
    std::unordered_set<ObjectId> hidden_objects; // Blender-style editing; objects hidden with H (view only, not saved)
    // Background viewport build (see launch_build). Keep last: destroyed (cancelled and joined) before the editor.
    bool focus_pending{};
    ObjectId focus_entity{}; // focus requested while a background build was in flight (see update_build)
    unsigned build_cancels{};
    bool build_async_failed{};
    /* (installed base, revision) apply_incremental_edit last refused: not retried every frame */
    std::uint64_t incremental_refused_base{~std::uint64_t{0}}, incremental_refused{~std::uint64_t{0}};
    bool compact_pending{}; /* splice garbage outgrew its slack: update_build runs a background full build when idle */
    bool incremental_installed{}; /* set by apply_incremental_edit: the viewport then skips the forced full upload */
    std::unique_ptr<BuildJob, BuildJobDeleter> build_job;
    std::unique_ptr<SaveJob, SaveJobDeleter> save_job; // background save (map_editor_save_job.inl)
    bool save_failed = false; // the last finished save did not write its file
    int after_save_action = 0;                          // perform() action deferred until that save succeeds
};
inline std::unique_ptr<State> state;
void initialize_viewport_preferences();
inline std::optional<ui::MetricsScope> editor_metrics;
inline std::vector<ImGuiStyle> editor_styles;
inline ImFont *editor_font{};
inline ImGuiContext *editor_font_context{};
// Context-local appearance is saved by the host's existing ImGui INI service.
// Register before its first NewFrame so startup preferences are loaded normally.
struct EditorTextPreferences
{
    int percent = 100;
    bool recovery_enabled = true;
    int recovery_seconds = 60;
};
inline std::map<ImGuiContext *, EditorTextPreferences> editor_text_preferences;
EditorTextPreferences &text_preferences();
void text_settings();
bool is_recovered_import(const Document &d);
bool import_vertex_tint(const Document &d);
const Entity *find_entity(State &s, ObjectId id);
bool selected(const State &s, ObjectId id);
Vertex vertex(Vec3 p, Vec3 color, float selected = 0, Vec3 normal = {}, std::array<double, 2> uv = {});
void line(Geometry &g, Vec3 a, Vec3 b, Vec3 c, float selected = 0);
void build_pick_index(Geometry &geometry);
void material_range(Geometry &g, std::size_t first, MaterialKey key, std::uint32_t lod_code = UINT_MAX);
std::array<double, 2> material_dimensions(std::string_view name);
template <class S> void refresh_background_grid(S &s, bool stamp = true)
{
    auto &g = s.geometry(); // S: State or BuildJob
    const std::vector<Vertex> old_grid(
        g.lines.begin() + std::ptrdiff_t(std::min(g.scene_line_vertices, g.lines.size())), g.lines.end());
    g.lines.resize(g.scene_line_vertices);
    struct GridHashGuard
    {
        Geometry &g;
        const std::vector<Vertex> &old;
        ~GridHashGuard()
        {
            const auto n =
                g.lines.size() - std::min(g.scene_line_vertices,
                                          g.lines.size()); // changed grid lines: precomputed block hashes are stale
            if (n != old.size() ||
                (n && std::memcmp(old.data(), g.lines.data() + g.scene_line_vertices, n * sizeof(Vertex))))
                g.vertex_block_hashes_serial = 0;
        }
    } grid_hash_guard{g, old_grid};
    // The grid is a procedural renderer pass over the whole plane (see groundgrid); geometry only carries its step.
    g.background_grid = s.show_grid ? std::max(s.grid, 0.f) : 0.f;
    if (stamp)
        ++s.geometry_generation;
}
std::size_t retained_geometry_bytes(const Geometry &g);
std::uint64_t visibility_key(const State &s);
inline auto scene_history_key(const State &s)
{
    std::uint64_t settings = visibility_key(s) * 0xff51afd7ed558ccdull + s.terrain_lod_view_generation * 65537 +
                             s.terrain_lod_settings * 131 + std::uint64_t(s.wire) +
                             (std::uint64_t(s.show_import_sky_planes) << 1) +
                             (std::uint64_t(s.terrain_preview_lod) << 2) + (std::uint64_t(s.sculpt_mode) << 3) +
                             (std::uint64_t(s.authoring != AuthoringMode::None || s.material_paint_mode) << 4) +
                             (std::uint64_t(s.terrain_stroke || s.live_paint_transaction) << 5);
    settings ^= std::uint64_t(s.effects.model_triangle_budget) * 0x9e3779b97f4a7c15ull;
    settings ^= s.model_budget_generation * 0xbf58476d1ce4e5b9ull;
    auto identity = s.editor.document_state_id();
    if (auto alias = s.geometry_aliases.find(identity); alias != s.geometry_aliases.end())
        identity = alias->second;
    return SceneGeometryHistory<std::unique_ptr<Geometry>>::Key{identity, settings, map_assets_geometry_revision()};
}
void selection_changed(State &);
void finish_material_stroke(State &);
void material_paint_panel(State &);
const std::string &entity_value(const Entity &e, std::string_view key);// CBaseAnimating body (m_nBody).
// The engine reads count/base at studio part +4/+8.
// Retain the quotient above the known groups when replacing a single digit.
constexpr unsigned prop_digit(int body, int base, unsigned count)
{
    return base > 0 && count ? unsigned(body / base) % count : 0;
}
constexpr int prop_replace_digit(int body, int base, unsigned count, unsigned choice)
{
    if (body < 0 || base <= 0 || choice >= count)
        return -1;
    auto value = body + (std::int64_t(choice) - prop_digit(body, base, count)) * base;
    return value >= 0 && value <= 0x7fffffff ? int(value) : -1;
}
static_assert(prop_replace_digit(29, 2, 3, 1) == 27);
static_assert(prop_replace_digit(0, 0, 2, 1) == -1);
static_assert(prop_replace_digit(1, 0x7fffffff, 2, 1) == -1);
int prop_body_value(const Entity &e);
unsigned prop_model_digit(const PreviewBodypart &part, int body);
struct PropTransform
{
    Vec3 origin{}, angles{};
    double scale = 1, fade = 0; /* fade: authored per-prop fade distance (sprp +0x24 / fademaxdist), 0 = inherit */
};
const char *parse_prop_transform(const Entity &entity, PropTransform &t);
// Point-entity marker style, derived only from entity keys and the S3 entity schema.
// Precedence per attribute: authored key, then the schema's declared default, then a value derived from the classname.
struct ClassMarkerDefaults
{
    std::optional<Vec3> color, mins, maxs, angles;
    std::optional<Vec3> type_color; // of the entity type the class belongs to; the same for all its classes
    double fill{};                  // opacity of the faces of a volume of that type
    bool oriented{};
    Vec3 derived_color{};
};
struct MarkerStyle
{
    Vec3 color{}, mins{}, maxs{};
    bool oriented{};
    Vec3 angles{};
    bool region{}; /* extent authored on the entity (mins/maxs): a volume, drawn as an outline */
    double fill{}; /* opacity of the faces of such a volume */
    bool typed{};  /* color is that of the entity type */
};
using MarkerDefaultsCache = std::unordered_map<std::string, ClassMarkerDefaults>;
MarkerStyle marker_style(MarkerDefaultsCache &cache, const Entity &e, const std::string &cls, double size);
// build() = build_reuse (displayed geometry current / history restore) or build_retire + build_lod_reset +
// build_scene (the scene build proper). build_scene is templated on its state so the viewport can run it on a
// worker against a BuildJob snapshot of the settings while the old geometry keeps rendering (see launch_build).
using GeometryKey = SceneGeometryHistory<std::unique_ptr<Geometry>>::Key;
template <class T>
constexpr std::size_t geometry_delta_block = std::max<std::size_t>(1, (std::size_t(1) << 16) / sizeof(T));
// Cancellation of an asynchronous build: set only while the UI thread waits for the worker (Editor before-write
// hook), so a synchronous build never observes it. Checked between entities/pieces; throws BuildCancelled.
inline std::atomic<bool> build_cancel_requested{false};
struct BuildCancelled
{
};
inline void build_checkpoint()
{
    if (build_cancel_requested.load(std::memory_order_relaxed))
        throw BuildCancelled{};
}
#include "map_editor_scene_cache.inl"

void cancel_build_job(State &s);
void build(State &s);
// Asynchronous viewport build. The worker reads Editor::reader_snapshot() (synced with only the objects edited since
// the previous build), so edits neither wait for nor cancel it. Everything else build_scene reads is copied into the
// job; the old geometry keeps rendering until poll_build installs the result (latest wins: a newer request waits for
// the running job, then builds the current revision).
struct BuildJob
{
    bool world_cache_pending{};
    struct EditorView
    {
        std::shared_ptr<const Document> snapshot; // Editor::reader_snapshot() at launch, never written while held
        std::uint64_t revision_{};
        std::uint64_t load_generation_{}; // Editor::load_generation() at launch: the document this build belongs to
        bool original_import_{};
        const Document &document() const { return *snapshot; }
        bool original_import() const { return original_import_; }
        std::uint64_t revision() const { return revision_; }
    } editor;
    std::vector<ObjectId> selection_list;
    std::unordered_set<ObjectId> selection;
    std::uint64_t selection_revision{};
    std::unordered_set<ObjectId> hidden_objects;
    bool wire{}, hide_triggers{}, hide_point_markers{}, hide_decals{}, show_import_sky_planes{}, terrain_preview_lod{},
        sculpt_mode{}, terrain_stroke{}, live_paint_transaction{}, material_paint_mode{}, authoring_drag{}, show_grid{};
    AuthoringMode authoring{AuthoringMode::None};
    int drag_axis = -1;
    float grid = 16;
    double terrain_lod_distance = 2048;
    std::string hidden_prefixes;
    ViewEffects effects;
    Camera camera;
    Vec3 marker_eye{};
    std::map<ObjectId, TerrainLodCacheEntry> terrain_lod_cache;
    std::size_t terrain_lod_cache_bytes{}, terrain_lod_cache_limit{}, terrain_lod_source{}, terrain_lod_rendered{},
        terrain_lod_layers{};
    TerrainPreviewLodOptions terrain_lod_options;
    std::unique_ptr<Geometry> owner;
    // Per-object splice build (apply_incremental_edit): the displayed geometry whose light probes are reused; the
    // build then draws only the objects of its (partial) document, without map-wide overlays, lighting or spare.
    const Geometry *splice_base{};
    // Relational overlay kinds (bit k: Geometry::relational[k]) a splice build reruns over the full document, after its
    // objects (their lines then sit at the end of its line stream, kind order).
    const Document *splice_document{};
    unsigned splice_relational{};
    bool splice_recovered_import{}, splice_vertex_tint{}; // the full document's import flags (they read its terrains)
    std::uint64_t geometry_generation{};
    Geometry &geometry() { return *owner; }
    Canvas::PropInstall install;
    AutoSkyResult sky; // computed after build_scene when the projected sky is on
    GeometryKey key;
    rsr::map::Worker worker;
    std::atomic<bool> done{false};
    bool cancelled{}, failed{};
    std::string error;
    double seconds{};
};
bool selected(const BuildJob &s, ObjectId id);
void cancel_build_job(State &s);
bool build_in_flight(const State &s);
// Per-frame build driver: installs a finished background build, then serves a pending request (synchronously for
// small scenes, on a worker once a build has taken longer than a frame budget; RSR_EDITOR_SYNC_BUILD=1 disables).
void focus(State &s);
// Incremental viewport update (U1) for edits, undo and redo that only change prop transforms (origin/angles/
// modelscale of instanced model entities): the touched instances are recomputed in place with the build's own
// per-entity functions (rows/bounds, probe record + lighting class, snap bounds, prop grid) instead of rerunning
// the scene build; history keeps only the document Step. Anything else (brushes, other keys, markers, sky props,
// insert/remove, unlinked revisions) falls back to the full build. RSR_INCREMENTAL_EDIT=0 disables it.
bool auto_sky_member(const PropInstance &prop, Vec3 o);
void update_build(State &s);
// Splices the journal since the installed geometry into it (props, brushes, terrains, markers); false: full build.
bool apply_incremental_edit(State &s);
void rebuild_and_focus(State &s, bool want_focus, ObjectId entity = {});
// Asset arrivals between document edits: instead of a full build() (world geometry, pick index and GPU upload),
// append the instances of models that just loaded, re-request world materials once the catalog is indexed, and
// keep everything else, within a per-frame time budget.
// Done/More: appended (More: time budget used up, call again next frame); Full: a full build() is required. A failed
// model whose marker would be visible sets State::asset_marker_rebuild (one full build once loading is idle).
enum class AppendResult
{
    Done,
    More,
    Full
};
AppendResult append_arrived_props(State &s, double budget_seconds = .025);
bool project(const Camera &c, Vec3 p, ImVec2 origin, ImVec2 size, ImVec2 &result);
struct PickResult
{
    ObjectId id{};
    std::size_t face_index{std::numeric_limits<std::size_t>::max()};
    Vec3 position{}, normal{};
    bool mesh{}; // mesh: face_index is a mesh triangle
    bool brush_face() const { return id && !mesh && face_index != std::numeric_limits<std::size_t>::max(); }
    bool mesh_face() const { return id && mesh && face_index != std::numeric_limits<std::size_t>::max(); }
};
// Front-to-back hits reduced to the first hit of each object (by_face: of each face).
void distinct_picks(std::vector<PickResult> &hits, bool by_face);
// The hit matching the last clicked target, or hits.size() when it is not under the cursor.
std::size_t find_pick(const std::vector<PickResult> &hits, const State::ClickCycle &last, bool by_face);
bool click_repeats(const State &s, ImVec2 mouse);
void remember_click(State &s, ImVec2 mouse, const PickResult &target);
// Prop pick tree (PropPickState): the current tree, polling and starting background rebuilds; and the hook every
// in-place rewrite of a prop slot calls (appends and tombstones need none).
const PropPickTree *prop_pick_tree(const Geometry &g);
void prop_pick_touched(const Geometry &g, std::size_t slot);
PickResult pick_surface(const Geometry &geometry, Vec3 eye, Vec3 ray, Vec3 forward, std::size_t *tested = nullptr,
                        bool ignore_trigger_volumes = true, const std::unordered_set<ObjectId> *excluded = nullptr,
                        std::vector<PickResult> *all = nullptr); // all: receives every hit, front to back
void paint_hover(const State &s, const PickResult &hit, ImDrawList *draw, ImVec2 origin, ImVec2 size);
std::string filename(const std::filesystem::path &p);// Background map save (included by map_editor.cpp in place of the former synchronous save()).
// Serialization, the temp-file write and the atomic replace run on a worker, so saving a large map (project files
// reach hundreds of MB) never stalls the UI. The worker reads the live document by const reference; the editor's
// before-write hook (save_before_write via build_before_write) waits only until serialization has finished, so an
// edit made while the file is being written proceeds at once and stays unsaved. poll_save applies the result on the
// UI thread. Output bytes are identical to the synchronous path (same serializers, same temp + MoveFileExW replace).
struct SaveJob
{
    std::filesystem::path path;
    std::uint64_t revision{}, saved_before{};
    bool native{};
    rsr::map::Worker worker;
    std::mutex mutex;
    std::condition_variable serialized_cv;
    bool serialized{}; // guarded by mutex: the worker no longer reads the document
    std::atomic<bool> done{false};
    bool ok{};
    std::string error;
};
std::string filename(const std::filesystem::path &p);
bool save(State &s, bool choose);
void perform(State &s, int action);
void poll_save(State &s);
void perform(State &s, int action);
void request(State &s, int action);
void choose_start(State &s, StartingMap choice); // opens it, after the question about unsaved changes, and remembers it
void open_starting_map(State &s);     // first frame of an untouched editor (map_editor_start.inl)
void start_map_dropdown(State &s);    // "Start on" in the bar above the view
void reference_map_offer(State &s);   // one-time offer at the first start
void selection_changed(State &s);
void changed(State &s);
bool step_grid(State &s, float direction);
bool grid_wheel(State &s, double now, float wheel);
void focus(State &s);
bool scene_bounds(const State &s, Vec3 &low, Vec3 &high);
void frame_bounds(State &s, Vec3 low, Vec3 high);
float view_distance_max(const State &s);
void frame_all(State &s);
void apex_import_setup(State &s, bool keep_camera);// Panel ids, property tabs and the per-session layout state (ui1 WP0; owned by WP0 or the integrator).
// Included inside map_editor.cpp's anonymous namespace before the first panel request (activate_authoring).
// focus_prop_tab and focus_panel replace the former s.right_tab=N requests; they also keep the legacy
// three-column layout (used when docking is off: headless tests, map-editor-render) in step through s.right_tab.
using map_layout::Arrangement;
using map_layout::MapPanel;
using map_layout::PropTab;
using map_layout::Slot;
bool shared_tools(const map_layout::Preset &p);
struct LayoutRuntime
{
    std::array<Arrangement, map_layout::panel_count> arrangement{}; // per panel, from the preset plus user toggles
    std::array<bool, map_layout::panel_count> pinned{};             // stays docked while the workspace floats
    std::array<map_layout::CardRect, map_layout::panel_count> cards{};
    std::array<bool, map_layout::panel_count> open_last{}; // submitted last frame (for Save current)
    std::array<bool, int(Slot::Count)> built_slot{}, slot_hidden{};
    std::optional<map_layout::Preset> arranged; // the live docks when an on-demand panel last closed
    PropTab prop_tab = PropTab::Material, tool_tab = PropTab::Authoring;
    bool terrain_toolbar = false, symmetry = false, card = false, together = false, place_active = false,
         expanded = false, layers = false, clip = false;
    std::vector<Vec3> marks;
    int auxiliary_tool = 0, filter = 0, shelf_type = 0;
    char scene_query[256]{}, content_filter[256]{};
    float overlay_top = 0, overlay_left = 0; // viewport header height; tool rail right edge from the viewport origin
    float row_height = 0, row_drag_height = 0;
    bool row_expanded = false;

    int place_category = 0;
    // Place list entry whose tool settings are open under it; -2 shows them at the top of the list.
    int place_open = -1;
    bool tool_request = false;
    // A tool rail click: the Place category and card to open; the pane takes it over when it next draws.
    struct PlaceRequest
    {
        const char *category = nullptr, *tool = nullptr;
    } place_request;
    const char *place_category_name = "";       // the open category, written by the Place pane
    const struct RailTool *rail_pick = nullptr; // last clicked tool rail row
    bool scatter_request = false;               // scroll to the Vegetation tool's Fill area once
    bool options_open = false, options_new = false; // the Options window of the viewport header
    char place_filter[96]{}, property_filter[96]{};
    MapPanel drawer = MapPanel::Content;
    int content_tab = 0;    // 0 Assets, 1 Materials, 2 Models
    int focus_request = -1; // MapPanel to bring forward once
    int workspace_focus = -1; // Workspace whose subject panel is shown again after its preset is applied
    int content_request = -1;
    bool hide_all = false, applied = false, cards_dirty = true, rebuild_dock = false, open_rename = false,
         triggers_drawn = false;
    ImGuiID dock_id = 0;
    ImRect cards_view{};
    std::string applied_preset;
    ImRect viewport_rect{};
    char name[96]{}; // rename and save-as buffer
    std::vector<std::string> log;
};
inline LayoutRuntime layout_rt;
int legacy_right_tab(PropTab t);
PropTab prop_tab_from_legacy(int tab);
void focus_panel(State &, MapPanel panel);
bool authoring_tab(PropTab t);
void show_prop_tab(State &s, PropTab t);
void focus_prop_tab(State &s, PropTab t);
PropTab workspace_subject(map_layout::Workspace w);
void switch_workspace(State &s, map_layout::Workspace w);
void tutorial_dock_arrangement();                 // map_editor_tutorial.inl
void tutorial_dock_plan(map_layout::Preset &plan); // map_editor_tutorial.inl
void activate_authoring(State &s, AuthoringMode mode);
void add_brush(State &s);
void finish_authoring_stroke(State &s);
void finish_terrain_stroke(State &s);
void activate_authoring(State &s, AuthoringMode mode);
const char *authoring_name(AuthoringMode mode);
void poll_recovery(State &s);
void retail_map_dialog(State &s);
void poll_vpk_open(State &s);
void recovery_dialog(State &s);
void paint_mode(State &s, bool active);
void add_terrain(State &s);// Vector artwork from rebuild_final.html in its original 24-unit coordinate system.
enum class StudioIcon
{
    New,
    Open,
    Save,
    Undo,
    Redo,
    Search,
    Left,
    Down,
    Bottom,
    Right,
    Full,
    Compile,
    Play,
    Geometry,
    Entity,
    Prop,
    Light,
    Gameplay,
    Nav,
    Sky,
    Decal,
    Pin,
    Box,
    Zipline,
    World,
    Snap,
    Grid,
    Objects,
    Overlay,
    Axis,
    Xray,
    Wire,
    Solid,
    Textured,
    Lit,
    Select,
    Move,
    Rotate,
    Scale,
    Face,
    Paint,
    Clip,
    Vertex,
    Extrude,
    Inset,
    Bevel,
    Measure,
    Angle,
    Annotate,
    Filter,
    Sculpt,
    Up,
    Smooth,
    Flatten,
    Erode,
    Noise,
    Terrace,
    BuildUp,
    Layer,
    Layout,
    Comment,
    BlendPaint,
    Vegetation,
    Scatter,
    Water,
    Generators,
    Spawn,
    Trigger,
    Particles,
    Sound,
    Npc,
    Path,
    Presets,
    Problems,
    Log,
    None
};
using SI = StudioIcon;
void studio_icon_on(ImDrawList *d, SI icon, ImVec2 center, float size, ImU32 color, const ImU32 *axes = nullptr);
void studio_icon(SI icon, ImVec2 center, float size, ImU32 color, const ImU32 *axes = nullptr);

template <class Number> float studio_px(Number n)
{
    return float(n) * ui::met().scale;
}
enum class StudioStyle
{
    Flat,
    Tab,
    Segment,
    Chip,
    Card,
    Tool,
    Primary,
    Action, // build/compile class commands: orange, distinct from neutral and from the solid Primary
    Field,
    Rail
};
using SS = StudioStyle;
// 1 row of the tool rail (map_editor_tool_rail.inl).
struct RailTool
{
    const char *group; // null: fixed at the bottom
    const char *label;
    SI icon;
    const char *tip;
    const char *category; // Place category it opens, null when the tool is not a Place category
    const char *tool;     // Place card it arms, null shows the category's list
    bool main;            // the row that stands for its whole category
    bool (*armed)(const State &) = nullptr;
    void (*open)(State &) = nullptr;
    MapPanel panel = MapPanel::Viewport; // a panel row (Log, Problems) instead of a tool
};
bool tool_rail_shown();                          // the labelled rail stands in for the Place pane's icon rail
const RailTool *tool_rail_armed(const State &s); // row of the tool in use, null when none
float studio_width(const char *label, SI icon = SI::None);
void studio_text(ImVec2 p, float width, float height, const char *text, ImU32 color);
bool studio_tip_adds(std::string_view tip, std::string_view label);
// Coloured glyph of a tool strip button: color tints the whole glyph (0 keeps the style's text colour), axes
// colours its axis parts (studio_icon). A coloured button keeps its glyph colours when selected: the selected
// state is a tinted fill with an accent outline instead of the solid accent fill.
struct StudioGlyph
{
    ImU32 color = 0;
    const ImU32 *axes = nullptr;
};
bool studio_button(const char *id, const char *label, SI icon = SI::None, SS style = SS::Flat, bool active = false,
                   float width = 0, const char *tip = nullptr, float height = 0, bool variant = false,
                   const StudioGlyph *glyph = nullptr);
void studio_item_tip(std::string_view text, const char *action = nullptr);
float studio_action_width(const char *label, SI icon);
bool studio_action_button(const char *id, const char *label, SI icon, SS style, const char *tip, float row_y);
void studio_next(float width, float gap = 2);
void studio_pin(MapPanel panel, bool floating);
void studio_material_preview(ID3D11Device *device, const std::string &path, ImVec2 p, float side);// Toolbar (WP3 owns). Moved verbatim from map_editor.cpp (WP0); included at the original spot inside its namespace.
// The legacy toolbar wraps. Studio keeps the two viewport rows together.
// One table for every terrain brush surface (toolbar, tool strip, menu). The action id is stable for saved
// key bindings; the label is what the user reads.
struct TerrainBrushEntry
{
    const char *action, *label;
    TerrainBrushMode mode;
    const char *tip;
};
constexpr TerrainBrushEntry terrain_brushes[] = {
    {"terrain_tool.sculpt", "Raise / lower", TerrainBrushMode::RaiseLower,
     "Raise the ground under the brush. Hold invert to lower it."},
    {"terrain_tool.build", "Build up", TerrainBrushMode::Build,
     "Push the surface outward, the opposite of erode. Cliffs, walls and overhangs grow out too. Hold invert to "
     "carve in."},
    {"terrain_tool.smooth", "Smooth", TerrainBrushMode::Smooth, "Even out bumps under the brush."},
    {"terrain_tool.flatten", "Flatten", TerrainBrushMode::Flatten, "Level the ground to one height."},
    {"terrain_tool.erode", "Erode", TerrainBrushMode::Erode, "Wear steep slopes down, moving soil downhill."},
    {"terrain_tool.noise", "Noise", TerrainBrushMode::Noise, "Add random bumps."},
    {"terrain_tool.terrace", "Terrace", TerrainBrushMode::Terrace, "Cut the ground into steps."}};
void draw_layout_bar(State &);
void toolbar(State &s);
void set_element_mode(State &s, ElementMode mode); // map_editor_edit_ops.inl
void toggle_overlays(State &s);                     // map_editor_edit_ops.inl
void tool_body(State &s, ID3D11Device *device);     // map_editor_right.inl
void surface_panel(State &s);                       // map_editor_right.inl
void view_panel(State &s, ID3D11Device *device);
void draw_viewport_header(State &s, ID3D11Device *device);
bool contains_text(const std::string &text, const std::string &filter);
void pane_header(const char *label);
// shown: the ids of the list in display order, so the range modifier can select from the last pick to this one.
void scene_select(State &s, ObjectId id, std::span<const ObjectId> shown = {});
void scene_tree(State &s);
void inspector_note(const char *line, const char *detail = nullptr);
bool inspector_label(const char *key, bool own_tooltip = false);
void inspector_tip(const char *detail);
namespace s3_editor
{

bool matches(std::string_view text, const char *filter);
bool busy(const State &s);
// Puts a class on the cursor, or turns the selected brushes into it (bind).
void place(State &s, std::string name, bool bind);
} // namespace s3_editor

void place_class_by_name(State &s); // a class by its typed name
void place_map_scripts(State &s); // the map's own scripts in the Scripts category
void open_cheat_sheet(State &s, std::string page = {}); // at a page id of cheat-sheet.json
void draw_cheat_sheet(State &s);
bool draw_entity_io(State &s, const Entity &e);
// Surface materials of the selection, read from the brush faces in the document
// (the material lives on Face::material, never in entity properties). Selection
// semantics match Editor::assign_material: a selected entity covers all of its
// brushes, a selected brush covers its own faces.
struct SelectionFaceMaterial
{
    FaceRef face;
    std::string material;
    UVProjection uv;
    GameplayContents contents{};
};
double &uv_component(UVProjection &uv, int c);
struct FaceSetSummary
{
    std::string material;
    bool material_mixed{};
    std::array<double, 5> uv{};
    std::array<bool, 5> uv_mixed{};
    GameplayContents contents{};
    bool contents_mixed{};
};
FaceSetSummary summarize_faces(std::span<const SelectionFaceMaterial> faces);
struct SelectionMaterialCache
{
    std::uint64_t revision = ~std::uint64_t(0);
    std::vector<ObjectId> selection;
    std::vector<SelectionFaceMaterial> faces;
    std::vector<std::pair<std::string, std::size_t>> unique;
    std::size_t brushes{};
    FaceSetSummary summary;
};
const SelectionMaterialCache &selection_materials(State &s);
void material_edit_committed(State &s, std::uint64_t before);
void selection_material_section(State &s);
namespace brush_resize
{

inline void inspector_fields(State &s);
} // namespace brush_resize

// Move by an amount, snap, delete, clip, rotate and scale the selection, and its bounds.
void geometry_tools(State &s);
void goto_entity_panel(State &s);
bool entity_partition(State &s, const Entity &e); // true when the map changed
namespace color_grade_ui
{
void close_drag(State &s); // ends a drag whose control is gone
}
namespace property_ui // map_editor_property_sheet.inl
{
// What the last frame showed, for the UI self-test.
struct Drawn
{
    int frame{};
    ObjectId entity{};
    std::vector<std::size_t> rows; // index in Entity::properties of every property that has its place in the panel
    bool add{};                    // Add property was drawn, outside every fold
};
Drawn &drawn();
// Everything about the selection. filter: text of the search field. True when it changed the map.
bool panel(State &s, ID3D11Device *device, const char *filter);
// Whether the selection has a property that the search field finds.
bool matches(State &s, const char *filter);
} // namespace property_ui
ImVec2 ortho_axes(Vec3 p, int axis);
ImVec2 ortho_project(Vec3 p, int axis, ImVec2 center, float scale, ImVec2 origin, ImVec2 size);
bool triangle_contains(ImVec2 p, ImVec2 a, ImVec2 b, ImVec2 c);
double ortho_depth(const Triangle &t, int axis, ImVec2 p, ImVec2 a, ImVec2 b, ImVec2 c);
void left_column(State &s);
void orthographic_panel(State &s);
bool environment_details(State &s, const Entity &e);
void bind_prop_brushes(State &s);
void draw_spawn_markers(State &s, ID3D11Device *device);
namespace preset_pool
{

struct Source
{
    std::string map;
    fs::path path;
    bool shared = false;
};
struct AssetRef
{
    size_t source;
    std::string name;
    uint64_t guid;
    bool model;
};
struct Library
{
    fs::path root;
    std::vector<Source> sources;
    std::vector<AssetRef> rows;
    std::vector<std::string> errors;
    size_t maps{};
};
struct Progress
{
    std::atomic<size_t> done{}, total{};
    std::atomic<bool> stop{};
};
Library discover(const fs::path &input, bool automatic);
Library index(fs::path input, bool automatic, Progress &progress);
constexpr int page = 7;
struct Browser
{
    Library library;
    Progress progress;
    rsr::map::Task<Library> job;
    bool started = false, manual = false, models = true, dirty = true;
    int source = -1, selected = -1, count = 1, axis = 2, boundFrame = -10;
    Vec3 span{}, increment{};
    float pitch = 0;
    std::string filter, message;
    std::vector<int> matches;
    uint64_t checked_revision = ~uint64_t{};
    MapAssetSelection asset;
    std::string blocker;
    bool found = false;
    ~Browser()
    {
        progress.stop = true;
        if (job.valid())
            job.wait();
    }
    fs::path game; // the chosen game when the library was last asked for
    void follow_game()
    {
        if (const auto now = watched_game_folder(); !job.valid() && (!started || game != now))
            start(now, false);
    }
    void start(fs::path root, bool picked)
    {
        if (job.valid())
            return;
        started = true;
        game = watched_game_folder();
        manual = picked;
        message.clear();
        progress.stop = false;
        progress.done = 0;
        progress.total = 0;
        job = rsr::map::map_async([this, root, picked] { return index(root, !picked, progress); });
    }
    void finish()
    {
        if (!job.valid() || job.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        try
        {
            auto result = job.get();
            if (progress.stop)
            {
                message = "Scan cancelled.";
                return;
            }
            if (!result.maps || result.rows.empty())
            {
                message = result.errors.empty() ? "No readable map packages. Choose the game's install folder."
                                                : result.errors.front();
                return;
            }
            library = std::move(result);
            dirty = true;
            source = selected = -1;
            asset = {};
            if (manual)
            {
                universal_save_game_install(path_text(library.root, false));
                game = watched_game_folder();
            }
        }
        catch (const std::exception &e)
        {
            message = e.what();
        }
    }
    void refresh()
    {
        if (!dirty)
            return;
        matches.clear();
        selected = -1;
        asset = {};
        dirty = false;
        for (size_t i = 0; i < library.rows.size(); ++i)
        {
            auto &row = library.rows[i];
            if (row.model != models || (source >= 0 && row.source != size_t(source)))
                continue;
            if (!filter.empty() && !ImStristr(row.name.c_str(), nullptr, filter.c_str(), nullptr))
                continue;
            matches.push_back(int(i));
        }
    }
    void resolve()
    {
        auto revision = map_assets_catalog_revision();
        if (checked_revision == revision)
            return;
        checked_revision = revision;
        asset = {};
        blocker.clear();
        found = false;
        auto &row = library.rows[selected];
        auto wanted = lower(path_text(library.sources[row.source].path.lexically_normal()));
        for (auto &entry : map_assets_catalog())
        {
            if (entry.guid != row.guid || entry.name != row.name ||
                entry.kind != (models ? MapAssetKind::Model : MapAssetKind::Material))
                continue;
            if (lower(path_text(path_utf8(entry.package).lexically_normal())) != wanted)
                continue;
            found = true;
            resolve_map_preset_asset(entry, asset, blocker);
            break;
        }
    }
};
} // namespace preset_pool

// surface: the point under the cursor before grid snapping (optional).
bool cursor_point(const State &s, ImVec2 origin, ImVec2 size, Vec3 &at, Vec3 *surface = nullptr);
// Developer notes selected with the objects (map_editor_multi_select.inl): the free ones follow a move, turn or scale
// as part of the same undo step. place maps a note's position; edit changes the objects.
std::vector<std::uint64_t> moving_notes(const State &s);
bool edit_with_notes(State &s, const std::vector<std::uint64_t> &notes, const std::function<bool()> &edit,
                     const std::function<Vec3(Vec3)> &place, std::string &error);
// Feeds this frame's keys into a typed value (map_typed_value.hpp), Backspace included. True when it changed.
inline bool type_number_keys(std::string &text)
{
    const auto &io = ImGui::GetIO();
    if (io.WantTextInput)
        return false;
    const auto before = text;
    for (const ImWchar c : io.InputQueueCharacters)
        type_number(text, c);
    if (!text.empty() && ImGui::IsKeyPressed(ImGuiKey_Backspace))
        text.pop_back();
    return text != before;
}
namespace redo_box
{

constexpr double unbounded = std::numeric_limits<double>::infinity();
struct Field
{
    enum class Kind
    {
        Number,
        Choice,
        Toggle
    };
    Kind kind = Kind::Number;
    std::string label, unit;
    // lo / hi: only the operator's own bounds (a scale must stay positive); unbounded otherwise.
    double value = 0, speed = 1, lo = -unbounded, hi = unbounded;
    std::vector<std::string> choices;
    int choice = 0;
    bool on = false;
};
inline Field number(std::string label, double value, std::string unit = {}, double speed = 1,
                    double lo = -unbounded, double hi = unbounded)
{
    Field f;
    f.label = std::move(label);
    f.unit = std::move(unit);
    f.value = value;
    f.speed = speed;
    f.lo = lo;
    f.hi = hi;
    return f;
}
inline Field choice(std::string label, std::vector<std::string> choices, int index)
{
    Field f;
    f.kind = Field::Kind::Choice;
    f.label = std::move(label);
    f.choices = std::move(choices);
    f.choice = std::clamp(index, 0, std::max(0, int(f.choices.size()) - 1));
    return f;
}
// Runs the action again on the starting document with these fields. Returns false with an error when refused, false
// with an empty error when the values change nothing.
using Rerun = std::function<bool(State &, const std::vector<Field> &, std::string &error)>;
struct Token
{
    std::uint64_t revision{};
    std::vector<ObjectId> selection;
    bool valid{};
};
struct Op
{
    const State *owner{};
    std::string name, error;
    std::vector<Field> fields, good; // good: the values the document currently shows
    Rerun rerun;
    Token before;
    bool applied = true; // false: the current values change nothing, the document is the starting one
    std::uint64_t after{}, selection_after{};
    bool selection_known{}; // the action may still select what it made in the frame it finished
};
inline std::optional<Op> &current()
{
    static std::optional<Op> op;
    return op;
}
// Open or collapsed, kept from one action to the next like Blender's panel. Collapsed until opened.
inline bool &expanded()
{
    static bool open = false;
    return open;
}
// Set while a Rerun executes: the wrapped actions it calls must not offer a new box.
inline bool &rerunning()
{
    static bool busy = false;
    return busy;
}
inline Token begin(const State &s)
{
    return {s.editor.revision(), s.editor.selection(), true};
}
inline void close()
{
    current().reset();
}
inline void offer(State &s, const Token &before, std::string name, std::vector<Field> fields, Rerun rerun)
{
    if (rerunning() || !before.valid || !rerun || s.editor.revision() == before.revision)
        return;
    Op op;
    op.owner = &s;
    op.name = std::move(name);
    op.good = fields;
    op.fields = std::move(fields);
    op.rerun = std::move(rerun);
    op.before = before;
    op.after = s.editor.revision();
    current() = std::move(op);
}
// Steps the document back to a revision it had (undo restores each step's starting revision).
inline bool undo_to(State &s, std::uint64_t revision)
{
    while (s.editor.revision() > revision && s.editor.undo())
    {
    }
    return s.editor.revision() == revision;
}
// Restores the starting selection and runs the action with these values; false with the reason when refused.
inline bool run_from_start(State &s, Op &op, const std::vector<Field> &fields, std::string &error)
{
    if (!op.before.selection.empty() || !s.editor.selection().empty())
    {
        s.editor.clear_selection();
        if (!op.before.selection.empty())
            s.editor.select_many(op.before.selection, error);
    }
    error.clear();
    rerunning() = true;
    bool ok = false;
    try
    {
        ok = op.rerun(s, fields, error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        ok = false;
    }
    rerunning() = false;
    return ok;
}
// Undo the action, restore its starting selection and run it again with the edited fields. A refused run leaves no
// partial edit: the document returns to the start and the last values that worked run again.
inline void apply(State &s, Op &op)
{
    std::string error;
    if (op.applied && !undo_to(s, op.before.revision))
    {
        s.status = "The last action can no longer be adjusted.";
        close();
        changed(s);
        return;
    }
    const bool ok = run_from_start(s, op, op.fields, error);
    if (ok && s.editor.revision() != op.before.revision)
    {
        op.applied = true;
        op.good = op.fields;
        op.error.clear();
    }
    else if (error.empty() && s.editor.revision() == op.before.revision)
    {
        // These values change nothing: the document stays at the start, the next edit runs from there.
        op.applied = false;
        op.good = op.fields;
        op.error.clear();
    }
    else
    {
        // Refused: drop anything the refused run edited and put back the last result that worked.
        if (error.empty())
            error = "These values were refused.";
        const bool untouched = s.editor.revision() == op.before.revision;
        if (!untouched && !undo_to(s, op.before.revision))
        {
            s.status = "The last action can no longer be adjusted: " + error;
            close();
            changed(s);
            return;
        }
        if (op.applied && !(untouched && s.editor.redo() && s.editor.revision() != op.before.revision))
        {
            std::string again;
            if (!run_from_start(s, op, op.good, again) || s.editor.revision() == op.before.revision)
            {
                undo_to(s, op.before.revision);
                s.status = "The last action can no longer be adjusted: " + (again.empty() ? error : again);
                close();
                changed(s);
                return;
            }
        }
        op.fields = op.good;
        op.error = error;
    }
    changed(s);
    op.after = s.editor.revision();
    op.selection_after = s.editor.selection_revision();
    op.selection_known = true;
}
inline std::string format_of(const Field &f)
{
    // Whole-unit steps show whole numbers; finer steps show the decimals they move.
    int decimals = 0;
    for (double step = f.speed; decimals < 6 && step > 0 && step < 1 - 1e-9; step *= 10)
        ++decimals;
    std::string unit = f.unit.empty() ? std::string() : (f.unit == "\xC2\xB0" ? f.unit : " " + f.unit);
    for (std::size_t at = 0; (at = unit.find('%', at)) != std::string::npos; at += 2)
        unit.insert(at, "%");
    return "%." + std::to_string(decimals) + "f" + unit;
}
// Draws the box over the viewport rectangle. It is its own window, so the viewport never sees clicks over it.
inline void draw(State &s, ImVec2 origin, ImVec2 size)
{
    auto &slot = current();
    if (!slot)
        return;
    auto &op = *slot;
    if (op.owner != &s || s.editor.revision() != op.after)
    {
        close();
        return;
    }
    if (!op.selection_known)
    {
        op.selection_after = s.editor.selection_revision();
        op.selection_known = true;
    }
    else if (s.editor.selection_revision() != op.selection_after)
    {
        close();
        return;
    }
    // Hidden while a drag or modal edit is running; the next finished action replaces it.
    if (s.drag_axis >= 0 || s.edit_ops.modal != ModalOp::None || s.flying)
        return;
    const auto &m = rsr::ui::met();
    const auto &t = rsr::ui::tok();
    // Same left edge and lowest line as the viewport's warning stack, above the status and hint lines.
    const bool floating = map_layout::floating() && !layout_rt.hide_all;
    const float left = origin.x + studio_px(floating ? 364 : 56);
    const float bottom = origin.y + size.y - studio_px(floating ? 194 : 38) - 2 * m.control_h;
    ImGui::SetNextWindowPos({left, bottom}, ImGuiCond_Always, {0, 1});
    ImGui::SetNextWindowBgAlpha(.92f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_s, m.space_xs});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, m.radius_m);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {m.space_s, m.space_xs});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, t.popup);
    ImGui::PushStyleColor(ImGuiCol_Border, t.line);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
                                       ImGuiWindowFlags_AlwaysAutoResize |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                       ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoDocking;
    if (ImGui::Begin("##rb-adjust-last", nullptr, flags))
    {
        // Header bar: chevron and the action name; a click opens or collapses the rows.
        const float field_w = 8 * m.control_h;
        float label_w = 0;
        for (const auto &f : op.fields)
            if (f.kind != Field::Kind::Toggle)
                label_w = std::max(label_w, ImGui::CalcTextSize(f.label.c_str()).x);
        const float row_w = std::max(label_w + m.space_s + field_w, ImGui::CalcTextSize(op.name.c_str()).x +
                                                                      ImGui::GetFontSize() + m.space_s);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##header", {row_w, ImGui::GetFrameHeight()}))
            expanded() = !expanded();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(expanded() ? "Collapse" : "Adjust the last action");
        auto *d = ImGui::GetWindowDrawList();
        const float icon = ImGui::GetFontSize();
        const float mid = at.y + ImGui::GetFrameHeight() * .5f;
        rsr::ui::draw_icon(d, expanded() ? rsr::ui::Icon::ChevronDown : rsr::ui::Icon::ChevronRight,
                           {at.x + icon * .5f, mid}, icon * .75f, ImGui::IsItemHovered() ? t.text : t.dim);
        d->AddText({at.x + icon + m.space_xs, mid - ImGui::GetFontSize() * .5f}, t.text, op.name.c_str());
        if (expanded())
        {
            bool edited = false;
            for (std::size_t i = 0; i < op.fields.size(); ++i)
            {
                auto &f = op.fields[i];
                ImGui::PushID(int(i));
                if (f.kind == Field::Kind::Toggle)
                {
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + label_w + m.space_s);
                    edited |= ImGui::Checkbox(f.label.c_str(), &f.on);
                }
                else
                {
                    // Label right-aligned against the field, Blender style.
                    const float text_w = ImGui::CalcTextSize(f.label.c_str()).x;
                    const float x0 = ImGui::GetCursorPosX();
                    ImGui::AlignTextToFramePadding();
                    ImGui::SetCursorPosX(x0 + label_w - text_w);
                    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.dim), "%s", f.label.c_str());
                    ImGui::SameLine(x0 + label_w + m.space_s);
                    ImGui::SetNextItemWidth(field_w);
                    if (f.kind == Field::Kind::Number)
                    {
                        const auto format = format_of(f);
                        // Bounds only where the operator has them; an unbounded field passes none.
                        const bool bounded = std::isfinite(f.lo) || std::isfinite(f.hi);
                        const double lo = std::isfinite(f.lo) ? f.lo : -DBL_MAX, hi = std::isfinite(f.hi) ? f.hi : DBL_MAX;
                        edited |= ImGui::DragScalar("##v", ImGuiDataType_Double, &f.value, float(f.speed),
                                                    bounded ? &lo : nullptr, bounded ? &hi : nullptr, format.c_str(),
                                                    bounded ? ImGuiSliderFlags_AlwaysClamp : 0);
                    }
                    else if (ImGui::BeginCombo("##c", f.choices.empty() ? "" : f.choices[f.choice].c_str()))
                    {
                        for (int c = 0; c < int(f.choices.size()); ++c)
                            if (ImGui::Selectable(f.choices[c].c_str(), c == f.choice) && c != f.choice)
                            {
                                f.choice = c;
                                edited = true;
                            }
                        ImGui::EndCombo();
                    }
                }
                ImGui::PopID();
            }
            if (!op.error.empty())
            {
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + row_w);
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.warn), "%s", op.error.c_str());
                ImGui::PopTextWrapPos();
            }
            // Live: one re-run per frame with the values as they are now.
            if (edited)
                apply(s, op);
        }
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
}

// ------------------------------------------------------------------ shared operators with a box
// Move by a world offset: the one path for every move that ends in translate_selection.
inline bool move(State &s, Vec3 delta, const char *name = "Move")
{
    const auto token = begin(s);
    const auto notes = moving_notes(s);
    const auto run = [notes](State &st, Vec3 d, std::string &why) {
        return edit_with_notes(
            st, notes, [&] { return st.editor.translate_selection(d); }, [&](Vec3 p) { return p + d; }, why);
    };
    if (std::string why; !run(s, delta, why))
        return false;
    const double step = s.grid > 0 ? s.grid : 1;
    offer(s, token, name,
          {number("Move X", delta.x, "u", step / 8), number("Y", delta.y, "u", step / 8),
           number("Z", delta.z, "u", step / 8)},
          [run](State &st, const std::vector<Field> &f, std::string &error) {
              const Vec3 d{f[0].value, f[1].value, f[2].value};
              if (length(d) <= 1e-10)
                  return false;
              if (run(st, d, error))
                  return true;
              error = "Move refused: the result would be invalid at engine precision.";
              return false;
          });
    return true;
}
// Rotation and scale about a pivot (transform_selected_geometry). The box shows what the action did: a turn about one
// world axis as Angle and Axis, any other turn as its X, Y and Z angles, a scale as its 3 factors; the pivot always.
inline bool transform(State &s, const GeometryTransformOptions &options, GeometryTransformStats &stats,
                      std::string &error)
{
    const auto token = begin(s);
    const auto notes = moving_notes(s);
    const auto run = [notes](State &st, const GeometryTransformOptions &o, GeometryTransformStats &done,
                             std::string &why) {
        return edit_with_notes(
            st, notes, [&] { return transform_selected_geometry(st.editor, o, done, why); },
            [&](Vec3 p) { return transform_point(o, p); }, why);
    };
    if (!run(s, options, stats, error))
        return false;
    const Vec3 r = options.rotation_degrees, k = options.scale;
    const bool turned = length(r) > 1e-9, scaled = length(k - Vec3{1, 1, 1}) > 1e-12;
    const int turned_axes = (std::abs(r.x) > 1e-9) + (std::abs(r.y) > 1e-9) + (std::abs(r.z) > 1e-9);
    const double step = s.grid > 0 ? s.grid : 1;
    std::vector<Field> fields;
    // Which rows the box shows, so the re-run reads them back in the same order.
    enum Layout
    {
        AngleAxis,
        Euler,
        None
    };
    const Layout layout = !turned ? None : turned_axes == 1 ? AngleAxis : Euler;
    if (layout == AngleAxis)
    {
        const int axis = std::abs(r.x) > 1e-9 ? 0 : std::abs(r.y) > 1e-9 ? 1 : 2;
        fields.push_back(number("Angle", axis == 0 ? r.x : axis == 1 ? r.y : r.z, "\xC2\xB0", 1));
        fields.push_back(choice("Axis", {"X", "Y", "Z"}, axis));
    }
    else if (layout == Euler)
    {
        fields.push_back(number("Rotate X", r.x, "\xC2\xB0", 1));
        fields.push_back(number("Y", r.y, "\xC2\xB0", 1));
        fields.push_back(number("Z", r.z, "\xC2\xB0", 1));
    }
    if (scaled || !turned)
    {
        fields.push_back(number("Scale X", k.x, {}, .01, geometry_min_scale, geometry_max_scale));
        fields.push_back(number("Y", k.y, {}, .01, geometry_min_scale, geometry_max_scale));
        fields.push_back(number("Z", k.z, {}, .01, geometry_min_scale, geometry_max_scale));
    }
    fields.push_back(number("Pivot X", options.pivot.x, "u", step / 8));
    fields.push_back(number("Y", options.pivot.y, "u", step / 8));
    fields.push_back(number("Z", options.pivot.z, "u", step / 8));
    const bool has_scale = scaled || !turned;
    const char *name = turned && has_scale ? "Transform" : turned ? "Rotate" : "Scale";
    offer(s, token, name, std::move(fields),
          [layout, has_scale, run](State &st, const std::vector<Field> &f, std::string &err) {
              GeometryTransformOptions o;
              std::size_t i = 0;
              if (layout == AngleAxis)
              {
                  const double angle = f[0].value;
                  const int axis = f[1].choice;
                  o.rotation_degrees = {axis == 0 ? angle : 0, axis == 1 ? angle : 0, axis == 2 ? angle : 0};
                  i = 2;
              }
              else if (layout == Euler)
              {
                  o.rotation_degrees = {f[0].value, f[1].value, f[2].value};
                  i = 3;
              }
              if (has_scale)
              {
                  o.scale = {f[i].value, f[i + 1].value, f[i + 2].value};
                  i += 3;
              }
              o.pivot = {f[i].value, f[i + 1].value, f[i + 2].value};
              GeometryTransformStats stats;
              return run(st, o, stats, err);
          });
    return true;
}
// ------------------------------------------------------------------ more operators (map_editor_redo_ops.inl)
// act: runs an action through its own Rerun with these fields and offers the box, so the first run and every
// adjustment share one code path. False with the reason when refused.
bool act(State &s, std::string name, std::vector<Field> fields, Rerun run, std::string &error);
bool snap(State &s, double grid);
bool clip(State &s, const BrushClipOptions &options, std::string &error);
bool primitive(State &s, const BrushPrimitiveOptions &options, std::vector<ObjectId> &created, std::string &error);
bool particle(State &s, Vec3 position, ObjectId &id, std::string &error);
bool vegetation(State &s, std::span<const TerrainPoint> stroke, VegetationScatterResult &result, std::string &error);
// Strokes: begin before the stroke's first edit, route each dab through sculpt_dab / material_dab, end when it is
// released. The box replays the recorded dabs with the edited brush values as one undo step.
void stroke_begin(State &s);
bool sculpt_dab(State &s, ObjectId target, const TerrainBrushOptions &options, std::string &error);
bool material_dab(State &s, ObjectId target, const TerrainMaterialPaintOptions &options, std::string &error);
void stroke_end(State &s);
void paint_stroke_end(State &s, std::span<const TerrainPoint> stroke, const TerrainPaintOptions &options,
                      std::vector<FaceRef> faces = {});
// --ui-capture ReBuild with RUT_CAPTURE_ACTION: runs, adjusts and undoes an action and reports what happened.
bool capture_action(State &s, const std::string &action, std::string &report);
} // namespace redo_box

#include "map_editor_pinned_split.inl" // settings pinned above a pick list that scrolls on its own
// Standard placement hologram, shared by every Place entry, preset, model and primitive: a payload of brushes and
// entities in local space (base centre at the origin, lowest point at z=0) follows the cursor. R / Shift+R turn it a
// quarter turn, X / Y / Z choose the turn axis, typed degrees + Enter turn it by that amount, a click places it and
// placement continues until Esc. Keys: engine/keybindings.cpp "rebuild.place.*".
using PlaceHologram = State::PlaceHologram;
namespace tool_kit
{

template <class PackageOf>
std::shared_ptr<const ModelPreview> model_for_preview(const std::string &name, PackageOf &&package_of);
} // namespace tool_kit

namespace placement
{

bool read3(const std::string &text, Vec3 &v);
std::string text3(Vec3 v);
// Model a class shows, from the installed game's NPC settings: every model they name for it (rsr::map::npc_models: the
// settings named by aisettings, the class's own, every settings built on the class), else those of the NPCs whose class
// is named by a word of this class once the namespace every NPC class shares is dropped (a spawn point for a kind of
// NPC shows that NPC). The first one an installed package holds wins (the game's default may name a model the install
// does not ship); the first named when none is held. Empty when the game names none. Shared by the placement hologram
// and the NPC tool tiles; recomputed when the game data or the installed asset index changes.
inline const std::string &class_model(std::string_view classname, std::string_view aisettings = {})
{
    static std::shared_ptr<const rsr::map::NpcGameData> seen;
    static std::shared_ptr<const rsr::AssetLocator> seen_index;
    static std::unordered_map<std::string, std::string> cached;
    static const std::string none;
    const auto data = rsr::map::npc_game_data();
    const auto index = rsr::installed_asset_index();
    if (data != seen || index != seen_index)
    {
        seen = data;
        seen_index = index;
        cached.clear();
    }
    if (!data || classname.empty())
        return none;
    std::string key(classname);
    if (!aisettings.empty())
        key.append(1, '\n').append(aisettings);
    auto [it, fresh] = cached.try_emplace(std::move(key));
    if (!fresh)
        return it->second;
    auto names = rsr::map::npc_models(classname, aisettings);
    if (names.empty())
        for (std::size_t at = 0; at <= classname.size();)
        {
            const auto end = std::min(classname.find('_', at), classname.size());
            const auto word = classname.substr(at, end - at);
            at = end + 1;
            if (word.empty())
                continue;
            // The NPC named exactly by the word first, then every settings built on that NPC class.
            std::vector<std::string> own, built;
            for (const auto &s : data->settings)
                if (!s.model.empty() && rsr::map::npc_class_word(*data, s.classname) == word)
                    (s.name == s.classname ? own : built).push_back(s.model);
            for (auto *list : {&own, &built})
                for (auto &m : *list)
                    if (std::find(names.begin(), names.end(), m) == names.end())
                        names.push_back(std::move(m));
            if (!names.empty())
                break;
        }
    if (names.empty())
        return it->second;
    it->second = names.front();
    if (index)
        for (const auto &m : names)
            if (!index->find_name(m).candidates.empty())
            {
                it->second = m;
                break;
            }
    return it->second;
}
std::shared_ptr<const ModelPreview> entity_model(const Entity &e);
double model_scale(const Entity &e);
std::array<Vec3, 3> angle_axes(Vec3 a);
// Model space to world for an entity: origin + forward*x + left*y + up*z, scaled by modelscale.
struct ModelFrame
{
    Vec3 origin{};
    std::array<Vec3, 3> axes{};
    double scale = 1;
    Vec3 operator()(PreviewVec3 p) const { return origin + (axes[0] * p[0] + axes[1] * p[1] + axes[2] * p[2]) * scale; }
};
ModelFrame model_frame(const Entity &e);
} // namespace placement

// Map clipboard and menu actions shared with the viewport's context menu (map_editor_menu.inl).
enum class ClipboardAction
{
    Copy,
    Cut,
    Paste,
    Duplicate
};
void clipboard_action(State &s, ClipboardAction action);
bool clipboard_filled();
void merge_overlapping_terrain(State &s);
void place_player_start(State &s);
void place_point_light(State &s);
void displacement_from_face(State &s);
// Lays terrain with the face's own material over a brush face, so the terrain brushes work on it.
bool lay_terrain_on_face(State &s, FaceRef face, double cell_size, std::string &error);
// map_editor_place.inl
void place_page(State &s, int page);
void place_traversal(State &s); // jump pads and doors
void end_placement(State &s);   // map_editor_placement.inl
bool placing(const State &s);
bool owns_turn_keys(const State &s);
void begin_placement(State &s, std::vector<Brush> brushes, std::vector<Entity> entities,
                     int source = PlaceHologram::Fixed, std::vector<TerrainMesh> terrains = {});
void update_placement(State &s, std::vector<Brush> brushes, std::vector<Entity> entities,
                      std::vector<TerrainMesh> terrains = {});
double turn_keys(int *axis, std::string &typed, bool hovered);
void turn_hint(ImDrawList *draw, ImVec2 origin, ImVec2 size, const int *axis, const std::string &typed);
void arm_entity_placement(State &s, Entity e);
// The keys of an entity that is still on the cursor, on top of the Place pane. Draws nothing for other holograms.
void placement_entity_keys(State &s, ID3D11Device *device);
// Name, rotation (when turns) and class keys of an entity that is not in the map yet. True when one changed.
std::string place_number(double v);
bool next_entity_rows(State &s, Entity &entity, ID3D11Device *device, bool turns);
bool begin_staged_placement(State &s, const std::function<bool(Editor &, std::string &)> &place, std::string &message,
                            std::vector<std::string> point_keys);
bool refresh_staged_placement(State &s, const std::function<bool(Editor &, std::string &)> &place,
                              std::string &message);
// Drag and drop from any list into the viewport. The drag arms the entry the same way a click does (its hologram or
// surface tool follows the cursor); the drop places it under the cursor. A drop outside the viewport, or Esc, cancels
// and gives back the tool that was active before the drag.
constexpr const char *place_payload_type = "RB_PLACE";
struct PlaceDrag
{
    ImGuiID source = 0;
    bool armed = false;
    bool decal = false;
    AuthoringMode prior{};
    int prior_page = 0;
};
PlaceDrag &place_drag();
void place_drag_source(State &s, const char *label, const std::function<void()> &arm);
bool place_drag_hover(const State &s);
bool place_drag_drop(State &s, ImVec2 origin, ImVec2 size);
void place_drag_cancel(State &s);
// detached: the sources keep their own copy of the viewport bounds (for a worker; the geometry may be replaced).
MoveSources move_sources(const State &, bool detached = false);
// Everything move_sources reads besides the document (render settings, loaded assets, marker size).
std::uint64_t move_sources_key(const State &);
// Per frame: installs a finished move-collision universe, releases one of another document, and starts a worker
// build when the kept one cannot follow the editor's revision (structural edits, load) and no scene build runs.
void refresh_move_universe(State &);
namespace tool_kit
{

inline ImVec2 axis_pixels_per_unit(const Camera &camera, Vec3 at, Vec3 axis, ImVec2 origin, ImVec2 size);
inline double axis_drag_units(ImVec2 start, ImVec2 per_unit);
inline ImGuiMouseCursor axis_cursor(ImVec2 per_unit);
inline void size_readout(ImDrawList *draw, Vec3 extent);
} // namespace tool_kit

void placement_input(State &s, bool &hovered, ImVec2 origin, ImVec2 size);
bool model_hologram(const State &s, const std::shared_ptr<const ModelPreview> &model,
                    const placement::ModelFrame &frame, ImU32 color, ImDrawList *draw, ImVec2 origin, ImVec2 size);
void placement_draw(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size);
void add_terrain(State &s);
void particle_placement(State &s);
namespace preset_pool
{

bool loading_status(const char *what);
// Every map and shared package of the installed game.
std::vector<std::filesystem::path> library_packages();
bool library_indexing(std::size_t &done, std::size_t &total);
} // namespace preset_pool
namespace blend_paint // map_blend_paint.inl
{
// Tile, name, Change (opens the picker drawer in the viewport) and Pick from map for a material of that role. owner
// names the edited value: the drawer closes when its field is no longer shown. True when the user picked another one.
bool material_field(const std::string &owner, const char *label, std::string &material, rsr::map::MapMaterialRole role);
} // namespace blend_paint

namespace tool_kit
{

namespace kit = rsr::ui;

// ------------------------------------------------------------------ text and rows
inline void tip(const char *text)
{
    // BeginTooltip appends to a tooltip the item already opened this frame (a picker tile's large preview).
    if (text && *text && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort))
    {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(text);
        ImGui::EndTooltip();
    }
}
// The single usage line under a panel title.
inline void hint(const char *text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}
// Prominent yellow loading line with a progress bar. total == 0 means the stage has no known size.
inline void loading_banner(const char *stage, std::size_t done, std::size_t total)
{
    const ImVec4 yellow{1.f, 0.83f, 0.16f, 1.f};
    const float fraction = total ? std::min(1.f, float(done) / float(total)) : 0.f;
    ImGui::PushStyleColor(ImGuiCol_Text, yellow);
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.25f);
    if (total)
        ImGui::TextWrapped("%s %d%% (%zu of %zu)", stage, int(fraction * 100.f), done, total);
    else
        ImGui::TextWrapped("%s", stage);
    ImGui::PopFont();
    ImGui::PopStyleColor();
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, yellow);
    ImGui::ProgressBar(total ? fraction : -float(ImGui::GetTime()), {-FLT_MIN, ImGui::GetFrameHeight() * 0.5f}, "");
    ImGui::PopStyleColor();
}
// Label in the shared label column, value fills the row.
inline bool value(const char *label, const char *id, double &v, double speed, double lo, double hi,
                  const char *format = "%.0f", const char *tooltip = nullptr)
{
    kit::prop_label(label);
    const bool changed =
        ImGui::DragScalar(id, ImGuiDataType_Double, &v, float(speed), &lo, &hi, format, ImGuiSliderFlags_AlwaysClamp);
    tip(tooltip);
    return changed;
}
inline bool count(const char *label, const char *id, std::uint32_t &v, float speed, std::uint32_t lo, std::uint32_t hi,
                  const char *tooltip = nullptr)
{
    kit::prop_label(label);
    const bool changed =
        ImGui::DragScalar(id, ImGuiDataType_U32, &v, speed, &lo, &hi, "%u", ImGuiSliderFlags_AlwaysClamp);
    tip(tooltip);
    return changed;
}
// Min/max pair as 1 range control on 1 row; keeps lo <= hi.
inline bool range(const char *label, const char *id, double &lo, double &hi, double speed, double minimum,
                  double maximum, const char *format = "%.2f", const char *tooltip = nullptr)
{
    kit::prop_label(label);
    float a = float(lo), b = float(hi);
    const std::string max_format = std::string("to ") + format;
    const bool changed = ImGui::DragFloatRange2(id, &a, &b, float(speed), float(minimum), float(maximum), format,
                                                max_format.c_str(), ImGuiSliderFlags_AlwaysClamp);
    tip(tooltip);
    if (changed)
    {
        lo = std::min<double>(a, b);
        hi = std::max<double>(a, b);
    }
    return changed;
}
// 2-4 related values on 1 row. format carries the short label, e.g. "W %.0f".
struct Field
{
    const char *format;
    double *v;
    double speed, lo, hi;
    const char *tooltip = nullptr;
};
inline bool values(const char *label, const char *id, std::initializer_list<Field> fields)
{
    kit::prop_label(label);
    ImGui::PushID(id);
    const float spacing = ImGui::GetStyle().ItemInnerSpacing.x,
                width = (ImGui::GetContentRegionAvail().x - spacing * float(fields.size() - 1)) / float(fields.size());
    bool changed = false;
    int index = 0;
    for (const auto &f : fields)
    {
        if (index)
            ImGui::SameLine(0, spacing);
        ImGui::PushID(index++);
        ImGui::SetNextItemWidth(width);
        changed |= ImGui::DragScalar("##v", ImGuiDataType_Double, f.v, float(f.speed), &f.lo, &f.hi, f.format,
                                     ImGuiSliderFlags_AlwaysClamp);
        tip(f.tooltip);
        ImGui::PopID();
    }
    ImGui::PopID();
    return changed;
}
inline bool toggle(const char *label, bool &v, const char *tooltip = nullptr)
{
    const bool changed = ImGui::Checkbox(label, &v);
    tip(tooltip);
    return changed;
}
// A foldable group of further settings. Open until the user folds it: every setting is in sight.
inline bool advanced(const char *id, const char *label = "More settings")
{
    ImGui::PushID(id);
    const bool open = kit::section_header(label, -1, true);
    ImGui::PopID();
    return open;
}
// Hook for the shared quick-preset library (src/map_editor_quick_presets.*). Each tool names its
// parameter set; the library draws its preset strip here once it exists.
inline void presets(const char *tool)
{
    (void)tool;
}
// Square tile edge for pickers: the shared, persisted preview size (map_picker_tile_size, follows the UI scale), widened
// so the tiles fill the available width with no dead space on the right.
inline float tile_edge()
{
    return rsr::map::map_picker_tiles(ImGui::GetContentRegionAvail().x).edge;
}
inline int tile_columns(float edge)
{
    return rsr::map::map_picker_tile_columns(edge);
}
// The shared "Picture size" control every picker grid shows above its tiles.
inline bool tile_size_control()
{
    return rsr::map::map_picker_tile_size_control();
}
inline std::string leaf(std::string_view path)
{
    auto slash = path.find_last_of("/\\");
    auto name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    auto dot = name.rfind('.');
    return std::string(dot == std::string_view::npos ? name : name.substr(0, dot));
}
inline bool contains_ci(std::string_view text, std::string_view needle)
{
    if (needle.empty())
        return true;
    return std::search(text.begin(), text.end(), needle.begin(), needle.end(), [](char a, char b) {
               return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
           }) != text.end();
}
// Image tiles reserve 2 caption lines so names wrap under a full-size image; longer names wrap further (ui kit).
constexpr int tile_caption_lines = rsr::map::map_picker_caption_lines;
inline float tile_height(float edge, int caption_lines = tile_caption_lines)
{
    return rsr::map::map_picker_tile_height(edge, caption_lines);
}
// Image tile with caption under it and the selection frame. Returns true when clicked. failed: the image cannot be
// made (red frame, warning icon; the caller's tooltip says why).
inline bool image_tile(const char *id, ImTextureRef texture, bool has_texture, const char *caption, bool selected,
                       float edge, kit::Icon fallback = kit::Icon::Image, bool slash = false,
                       int caption_lines = tile_caption_lines, bool failed = false,
                       const std::function<ImTextureRef(float)> &large = {})
{
    return rsr::map::map_picker_image_tile(id, texture, has_texture, caption, selected, edge, fallback, slash,
                                           caption_lines, failed, large);
}
inline bool search(const char *id, std::string &text, const char *placeholder)
{
    ImGui::SetNextItemWidth(-FLT_MIN);
    return ImGui::InputTextWithHint(id, placeholder, &text);
}

// ------------------------------------------------------------------ material picker
// Roles come from the background material role index (format and shader data, never names);
// nothing is loaded here, results grow as the index classifies.
using MaterialRole = rsr::map::MapMaterialRole;
inline const rsr::map::MapMaterialRoleView &scan_materials(MaterialRole role)
{
    static rsr::map::MapMaterialRoleView views[rsr::map::kMapMaterialRoles];
    auto &view = views[int(role)];
    rsr::map::map_material_roles(role, view);
    return view;
}
// Tile image of a material; call only for visible tiles. The loaded catalog's binding is queued ahead of background
// work; a material no loaded package holds is decoded the same way from the installed package that has it (provider,
// else the installed-game material library, matched by any name form).
inline ID3D11ShaderResourceView *material_preview(const std::string &name, const std::filesystem::path &provider = {})
{
    if (name.empty())
        return nullptr;
    {
        std::lock_guard lock(map_assets_mutex());
        if (const auto *binding = map_assets_get_material(name))
            return binding->picture_view();
        if (provider.empty() && map_assets_request_material_visible(name))
            return nullptr;
    }
    std::filesystem::path package = provider;
    std::string asset = name;
    if (package.empty() && !rsr::map::map_library_material(name, package, asset))
    {
        rsr::map::map_library_scan(preset_pool::library_packages()); // no-op while the list is unchanged
        return nullptr;
    }
    std::lock_guard lock(map_assets_mutex());
    if (const auto *binding = map_assets_get_material_from(package, asset))
        return binding->picture_view();
    map_assets_request_material_from(package, asset);
    return nullptr;
}
// Picker tile image of a material: the shared lit render through its own game shader (map_material_thumbnail) at the
// tile's edge; the albedo texture shows while that renders. missing: neither the loaded catalog nor the finished
// installed-game library scan holds the material, so it cannot appear in game either.
struct MaterialTile
{
    void *image = nullptr;
    bool missing = false;
};
inline MaterialTile material_thumbnail(const std::string &name, float edge,
                                       const std::filesystem::path &provider = {})
{
    MaterialTile tile;
    if (name.empty())
        return tile;
    const auto lit = rsr::map::map_material_thumbnail(name, provider, edge);
    if (lit.state == rsr::map::MapMaterialThumbState::NotFound)
    {
        rsr::map::map_library_scan(preset_pool::library_packages()); // no-op while the list is unchanged
        tile.missing = !rsr::map::map_library_scanning();
        return tile;
    }
    tile.image = lit.texture ? lit.texture : static_cast<void *>(material_preview(name, provider));
    return tile;
}
// Material picker tile: lit render at the tile edge, a render at the hover preview's own size, and a struck-out
// material icon for a material the game does not have. Returns true when clicked.
inline bool material_tile(const char *id, const std::string &name, const char *caption, bool selected, float edge,
                          const std::filesystem::path &provider = {})
{
    const auto tile = material_thumbnail(name, edge, provider);
    const bool clicked =
        image_tile(id, ImTextureRef(reinterpret_cast<ImTextureID>(tile.image)), tile.image != nullptr, caption,
                   selected, edge, kit::Icon::Material, tile.missing, tile_caption_lines, false,
                   [&name, &provider](float side) {
                       return ImTextureRef(
                           reinterpret_cast<ImTextureID>(rsr::map::map_material_thumbnail(name, provider, side).texture));
                   });
    if (tile.missing && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s\nNot in the loaded maps or the installed game", name.c_str());
    return clicked;
}
// The current material with Change and Pick from map; the picker drawer lists the materials that fit the role.
// Returns true when the material changed.
inline bool material_picker(const char *id, const char *label, std::string &material, MaterialRole role)
{
    return blend_paint::material_field(std::to_string(ImGui::GetID(id)), label, material, role);
}

// ------------------------------------------------------------------ model palette
// Device pixels of an image shown shown logical units wide (0: the renderer's default edge).
inline unsigned thumbnail_pixels(float shown)
{
    return shown > 0 ? unsigned(std::max(1l, std::lround(double(shown) * ImGui::GetIO().DisplayFramebufferScale.x)))
                     : 0u;
}
// Edge of the image inside an image_tile of this edge (kit::thumb_card insets a bone card by the extra small spacing).
inline float tile_image_edge(float edge)
{
    return std::max(1.f, edge - 2 * kit::met().space_xs);
}
inline ID3D11ShaderResourceView *model_thumbnail(ID3D11Device *device, const std::string &name, float shown = 0)
{
    if (!device || name.empty())
        return nullptr;
    std::shared_ptr<const ModelPreview> model;
    {
        std::lock_guard lock(map_assets_mutex());
        model = map_assets_get_model(name);
        if (!model)
            map_assets_request_model_visible(name);
    }
    return model ? map_model_thumbnail(device, model, map_assets_catalog_revision(),
                                       std::uint64_t(ImGui::GetFrameCount()), rsr::map::ModelThumbnailPose::reference, {}, {}, 0,
                                       thumbnail_pixels(shown))
                       .image
                 : nullptr;
}
// A model for previews: the loaded catalog's when it provides the name, else decoded for the preview alone from the
// installed package package_of(name) names (map_assets_request_model_from: outside the catalog, so what the open map
// loads, draws and compiles is unchanged). A catalog entry that settled without a model (its decode failed or was
// refused) also falls back to the installed package. Null while it loads or when neither provides it.
template <class PackageOf>
std::shared_ptr<const ModelPreview> model_for_preview(const std::string &name, PackageOf &&package_of)
{
    if (name.empty())
        return {};
    std::lock_guard lock(map_assets_mutex());
    if (auto model = map_assets_get_model(name))
        return model;
    if (!map_assets_catalog_ready())
        return {};
    // Shown now: a queued catalog decode moves ahead of background streaming (request() does that once per record).
    if (const auto status = map_assets_status(name, MapAssetKind::Model);
        (status.pending || !status.requested) && map_assets_request_model_visible(name))
        return {};
    const std::filesystem::path package = package_of(name);
    if (package.empty())
        return {};
    if (auto model = map_assets_get_model_from(package, name))
        return model;
    map_assets_request_model_from(package, name);
    return {};
}
// Why model_for_preview has no model to draw, in plain words; empty while it loads or once it is drawn.
template <class PackageOf>
std::string model_for_preview_problem(const std::string &name, PackageOf &&package_of)
{
    if (name.empty())
        return {};
    std::string catalog_blocker;
    {
        std::lock_guard lock(map_assets_mutex());
        if (!map_assets_catalog_ready() || map_assets_get_model(name))
            return {};
        const auto status = map_assets_status(name, MapAssetKind::Model);
        if (status.pending || (!status.requested && map_assets_request_model_visible(name)))
            return {};
        catalog_blocker = status.blocker;
    }
    const std::filesystem::path package = package_of(name);
    if (package.empty())
        return catalog_blocker.empty() ? "No installed package has " + leaf(name)
                                       : leaf(name) + " could not be read: " + catalog_blocker;
    const auto status = map_assets_status_from(package, name, MapAssetKind::Model);
    return status.blocker.empty() ? std::string{}
                                  : leaf(name) + " could not be read from " + package.filename().string() + ": " +
                                        status.blocker;
}
// Model render drawn 1:1 at shown logical units (tile_image_edge of the tile, or the hover preview's edge).
inline ID3D11ShaderResourceView *model_thumbnail(ID3D11Device *device, const std::shared_ptr<const ModelPreview> &model,
                                                 float shown = 0)
{
    return device && model ? map_model_thumbnail(device, model, map_assets_catalog_revision(),
                                                 std::uint64_t(ImGui::GetFrameCount()), rsr::map::ModelThumbnailPose::reference,
                                                 {}, {}, 0, thumbnail_pixels(shown))
                                 .image
                           : nullptr;
}
// Weighted multi-pick palette: chosen models as tiles with a weight under each; the + tile
// opens the catalog grid with search. weights stays parallel to paths.
inline bool model_palette(const char *id, std::vector<std::string> &paths, std::vector<double> &weights,
                          std::span<const std::string> catalog, ID3D11Device *device)
{
    ImGui::PushID(id);
    bool changed = false;
    weights.resize(paths.size(), 1.);
    auto *storage = ImGui::GetStateStorage();
    const ImGuiID open_id = ImGui::GetID("open");
    bool open = storage->GetBool(open_id, paths.empty());
    const float edge = tile_edge();
    const int columns = tile_columns(edge);
    int column = 0;
    for (std::size_t index = 0; index < paths.size(); ++index)
    {
        if (column++ % columns)
            ImGui::SameLine();
        ImGui::PushID(int(index));
        ImGui::BeginGroup();
        auto *image = model_thumbnail(device, paths[index], tile_image_edge(edge));
        image_tile("m", ImTextureRef(reinterpret_cast<ImTextureID>(image)), image != nullptr,
                   leaf(paths[index]).c_str(), false, edge, kit::Icon::Cube, false, tile_caption_lines, false,
                   [&](float big) { return ImTextureRef(reinterpret_cast<ImTextureID>(model_thumbnail(device, paths[index], big))); });
        const bool remove = ImGui::IsItemClicked(ImGuiMouseButton_Right);
        tip((paths[index] + "\nRight-click to remove").c_str());
        ImGui::SetNextItemWidth(edge);
        double low = 0.05, high = 100;
        changed |= ImGui::DragScalar("##w", ImGuiDataType_Double, &weights[index], .05f, &low, &high, "%.2gx",
                                     ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
        tip("How often this model is picked, relative to the others");
        ImGui::EndGroup();
        ImGui::PopID();
        if (remove)
        {
            paths.erase(paths.begin() + std::ptrdiff_t(index));
            weights.erase(weights.begin() + std::ptrdiff_t(index));
            changed = true;
            ImGui::PopID();
            return changed;
        }
    }
    if (column++ % columns)
        ImGui::SameLine();
    if (image_tile("add", {}, false, open ? "Close" : "Add", open, edge, open ? kit::Icon::Close : kit::Icon::Plus))
    {
        open = !open;
        storage->SetBool(open_id, open);
    }
    tip("Add models from the loaded packages");
    if (open)
    {
        static std::string filter;
        search("##search", filter, "Search models");
        std::vector<std::size_t> shown;
        for (std::size_t index = 0; index < catalog.size(); ++index)
            if (contains_ci(catalog[index], filter))
                shown.push_back(index);
        if (catalog.empty())
        {
            if (!preset_pool::loading_status("models"))
                hint("No installed game found");
        }
        tile_size_control();
        const float row_height = tile_height(edge) + ImGui::GetStyle().ItemSpacing.y;
        // Tiles draw in the pane's own window (no scrolling child); the clipper skips rows outside its visible rect.
        {
            ImGuiListClipper clip;
            clip.Begin(int((shown.size() + columns - 1) / columns), row_height);
            while (clip.Step())
                for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row)
                    for (int c = 0; c < columns; ++c)
                    {
                        const std::size_t at = std::size_t(row) * columns + c;
                        if (at >= shown.size())
                            break;
                        const auto &name = catalog[shown[at]];
                        if (c)
                            ImGui::SameLine();
                        ImGui::PushID(int(at));
                        auto used = std::find(paths.begin(), paths.end(), name);
                        auto *image = model_thumbnail(device, name, tile_image_edge(edge));
                        if (image_tile("m", ImTextureRef(reinterpret_cast<ImTextureID>(image)), image != nullptr,
                                       leaf(name).c_str(), used != paths.end(), edge, kit::Icon::Cube, false,
                                       tile_caption_lines, false, [&](float big) { return ImTextureRef(reinterpret_cast<ImTextureID>(model_thumbnail(device, name, big))); }))
                        {
                            if (used != paths.end())
                            {
                                weights.erase(weights.begin() + (used - paths.begin()));
                                paths.erase(used);
                            }
                            else
                            {
                                paths.push_back(name);
                                weights.push_back(1);
                            }
                            changed = true;
                        }
                        tip(name.c_str());
                        ImGui::PopID();
                    }
        }
    }
    ImGui::PopID();
    return changed;
}

// ------------------------------------------------------------------ effect browser
// Device of the last panel frame, for viewport ghosts drawn outside the panel.
inline ID3D11Device *&panel_device()
{
    static ID3D11Device *device{};
    return device;
}
// The installed game's copy of the effect; one that only a package loaded by hand has is shown from there.
inline kit::EffectPicture effect_picture(const std::string &name, float side)
{
    return kit::effect_picture(name, side,
                               kit::effect_installed(name) ? fs::path{} : path_utf8(map_assets_particle_package(name)));
}
// The shared picture of the effect, or in words why there is none. It plays when always_play is set, or once the mouse
// rests on it, as soon as the loaded packages have what it takes; until then the picture stays.
inline bool effect_tile(ID3D11Device *device, const std::string &name, float width, float height, bool selected,
                        bool always_play)
{
    static ImGuiID resting = 0; // the card the mouse rests on
    const auto id = ImGui::GetID(name.c_str());
    kit::ThumbCard card;
    kit::EffectPicture picture;
    card.selected = selected;
    if (ImGui::IsRectVisible({width, height}))
    {
        picture = effect_picture(name, std::max(width, height));
        kit::apply_effect_picture(card, picture);
        if (always_play || (resting == id && !map_assets_particle_package(name).empty()))
            if (const auto live = map_particle_tile(device, name, unsigned(width), unsigned(height), true); live.image)
            {
                card.texture = ImTextureRef(reinterpret_cast<ImTextureID>(live.image));
                card.has_texture = true;
                card.aspect = 0;
            }
    }
    const bool clicked = kit::thumb_card(name.c_str(), card, {width, height});
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        resting = id;
    else if (resting == id)
        resting = 0;
    tip(card.has_texture || picture.reason.empty() ? name.c_str() : (name + "\n" + picture.reason).c_str());
    return clicked;
}
// Search, the chosen effect as a big live tile, and a grid of pictures. Only a listed effect is ever chosen while
// typing: Enter takes the exact name or the only match. A name that is not listed needs its own button. sources is the
// union the caller wants to offer; its address changes with its contents.
inline bool effect_browser(const char *id, std::string &effect, std::span<const std::string> sources,
                           ID3D11Device *device)
{
    ImGui::PushID(id);
    panel_device() = device;
    bool changed = false;
    static std::string filter;
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool enter = ImGui::InputTextWithHint("##search", "Search effects", &filter,
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    tip("Type any part of a name. Enter takes the effect when the name is exact or only 1 matches.");
    // The names that match, made again only when the list or the search changes.
    struct Matches
    {
        const std::string *data = nullptr;
        std::size_t size = 0;
        std::string filter;
        std::vector<std::string> names;
        std::size_t exact = 0;
    };
    static Matches matches;
    if (matches.data != sources.data() || matches.size != sources.size() || matches.filter != filter)
    {
        Matches next{sources.data(), sources.size(), filter, {}, SIZE_MAX};
        for (const auto &name : sources)
            if (contains_ci(name, filter))
            {
                if (name.size() == filter.size())
                    next.exact = next.names.size(); // same length and contained: the same name
                next.names.push_back(name);
            }
        matches = std::move(next);
    }
    const auto &shown = matches.names;
    if (enter && !filter.empty())
        if (const auto take = matches.exact < shown.size() ? matches.exact : shown.size() == 1 ? 0 : shown.size();
            take < shown.size() && effect != shown[take])
        {
            effect = shown[take];
            changed = true;
        }
    if (!filter.empty() && !sources.empty())
    {
        if (shown.empty())
        {
            hint("No effect has this in its name.");
            if (kit::secondary_button("Use this name anyway", kit::Icon::Check, {-FLT_MIN, 0}))
            {
                effect = filter;
                changed = true;
            }
            tip("For an effect this PC does not have. The game needs its package to play it.");
        }
        else
            hint((std::to_string(shown.size()) + (shown.size() == 1 ? " effect" : " effects")).c_str());
    }
    const float width = ImGui::GetContentRegionAvail().x;
    if (!effect.empty())
    {
        effect_tile(device, effect, width, width * .5625f, true, true);
        ImGui::TextUnformatted(leaf(effect).c_str());
        tip(effect.c_str());
    }
    kit::effect_pictures_ahead(shown); // the rest of the list, while nothing on screen waits
    if (sources.empty())
    {
        if (!preset_pool::loading_status("effects"))
            hint("No installed game found");
    }
    tile_size_control();
    const float edge = tile_edge();
    const int columns = tile_columns(edge);
    const float row_height = tile_height(edge) + ImGui::GetStyle().ItemSpacing.y;
    // Tiles draw in the pane's own window (no scrolling child); the clipper skips rows outside its visible rect.
    {
        ImGuiListClipper clip;
        clip.Begin(int((shown.size() + columns - 1) / columns), row_height);
        while (clip.Step())
            for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row)
                for (int c = 0; c < columns; ++c)
                {
                    const std::size_t at = std::size_t(row) * columns + c;
                    if (at >= shown.size())
                        break;
                    const auto &name = shown[at];
                    if (c)
                        ImGui::SameLine();
                    ImGui::PushID(int(at));
                    ImGui::BeginGroup();
                    if (effect_tile(device, name, edge, edge, name == effect, false))
                    {
                        effect = name;
                        changed = true;
                    }
                    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + edge);
                    ImGui::TextUnformatted(leaf(name).c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::EndGroup();
                    ImGui::PopID();
                }
    }
    ImGui::PopID();
    return changed;
}

// ------------------------------------------------------------------ viewport
inline Vec3 closest_on_axis(Vec3 point, Vec3 axis, Vec3 eye, Vec3 ray, bool &ok)
{
    const auto w = point - eye;
    const double a = dot(axis, axis), b = dot(axis, ray), c = dot(ray, ray), d = dot(axis, w), e = dot(ray, w),
                 denominator = a * c - b * b;
    ok = std::abs(denominator) > 1e-9;
    return ok ? point + axis * ((b * e - c * d) / denominator) : point;
}
inline bool ray_plane(Vec3 eye, Vec3 ray, Vec3 point, Vec3 normal, Vec3 &hit)
{
    const double d = dot(ray, normal);
    if (std::abs(d) < 1e-9)
        return false;
    const double t = dot(point - eye, normal) / d;
    if (t <= 0)
        return false;
    hit = eye + ray * t;
    return true;
}
inline double snap(double v, double grid)
{
    return grid > 0 ? std::round(v / grid) * grid : v;
}
inline void draw_box(const Camera &camera, const CompileBounds &b, ImDrawList *draw, ImVec2 origin, ImVec2 size,
                     ImU32 line, ImU32 fill)
{
    std::array<Vec3, 8> corner;
    for (int i = 0; i < 8; ++i)
        corner[i] = {i & 1 ? b.maximum.x : b.minimum.x, i & 2 ? b.maximum.y : b.minimum.y,
                     i & 4 ? b.maximum.z : b.minimum.z};
    std::array<ImVec2, 8> p;
    std::array<bool, 8> ok;
    for (int i = 0; i < 8; ++i)
        ok[i] = project(camera, corner[i], origin, size, p[i]);
    if (fill && ok[4] && ok[5] && ok[7] && ok[6])
    {
        ImVec2 top[] = {p[4], p[5], p[7], p[6]};
        draw->AddConvexPolyFilled(top, 4, fill);
    }
    constexpr int edges[12][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}, {4, 5}, {5, 7},
                                  {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto &e : edges)
        if (ok[e[0]] && ok[e[1]])
            draw->AddLine(p[e[0]], p[e[1]], line, 1.5f);
}
// Screen motion of a drag along a world axis, measured where the handle is: pixels the cursor travels per world unit.
// Works from every camera angle: when the axis points more toward the camera than across the screen (a top face
// seen from above, a side seen end-on), dragging up moves along the axis toward the camera at the screen rate of a
// screen-parallel unit, so a handle never stops responding.
inline ImVec2 axis_pixels_per_unit(const Camera &camera, Vec3 at, Vec3 axis, ImVec2 origin, ImVec2 size)
{
    axis = normalized(axis);
    const double eps = std::max(length(at - camera.eye), 1.) * 1e-3;
    ImVec2 a, b, c;
    if (!project(camera, at, origin, size, a) || !project(camera, at + axis * eps, origin, size, b) ||
        !project(camera, at + camera.up() * eps, origin, size, c))
        return {};
    const ImVec2 along{float((b.x - a.x) / eps), float((b.y - a.y) / eps)};
    const double screen = std::hypot(c.x - a.x, c.y - a.y) / eps, across = std::hypot(along.x, along.y),
                 toward = -dot(axis, camera.forward());
    if (screen <= 0 || across >= std::abs(toward) * screen)
        return along;
    return {0.f, float(-screen * toward)};
}
// World units the cursor moved along an axis since the drag started, from the pixels-per-unit taken at the start.
inline double axis_drag_units(ImVec2 start, ImVec2 per_unit)
{
    const double den = double(per_unit.x) * per_unit.x + double(per_unit.y) * per_unit.y;
    if (den <= 0)
        return 0;
    const auto mouse = ImGui::GetIO().MousePos;
    return ((mouse.x - start.x) * per_unit.x + (mouse.y - start.y) * per_unit.y) / den;
}
// Resize cursor matching the screen direction of an axis.
inline ImGuiMouseCursor axis_cursor(ImVec2 per_unit)
{
    const float x = std::abs(per_unit.x), y = std::abs(per_unit.y);
    if (x > 2 * y)
        return ImGuiMouseCursor_ResizeEW;
    if (y > 2 * x)
        return ImGuiMouseCursor_ResizeNS;
    return (per_unit.x > 0) == (per_unit.y > 0) ? ImGuiMouseCursor_ResizeNWSE : ImGuiMouseCursor_ResizeNESW;
}
// Handle radius in pixels: constant on screen at every distance, from the UI font size.
inline float handle_radius()
{
    return ImGui::GetFontSize() * .5f;
}
// A resize knob: solid disc with a dark rim, lit when hot. `scale` sizes it relative to handle_radius().
inline void resize_knob(ImDrawList *draw, ImVec2 p, ImU32 color, bool lit, float scale = 1)
{
    const float r = handle_radius() * scale * (lit ? 1.25f : 1.f);
    draw->AddCircleFilled(p, r, lit ? IM_COL32(255, 255, 255, 255) : (color | IM_COL32(0, 0, 0, 255)));
    draw->AddCircle(p, r, IM_COL32(0, 0, 0, 220), 0, std::max(1.f, r / 6));
}
// Live size readout next to the cursor while a resize drag runs.
inline void size_readout(ImDrawList *draw, Vec3 extent)
{
    char text[96];
    std::snprintf(text, sizeof text, "W %.0f   D %.0f   H %.0f", extent.x, extent.y, extent.z);
    const auto mouse = ImGui::GetIO().MousePos;
    const float pad = ImGui::GetFontSize() * .25f;
    const ImVec2 at{mouse.x + ImGui::GetFontSize(), mouse.y + ImGui::GetFontSize()}, box = ImGui::CalcTextSize(text);
    draw->AddRectFilled({at.x - pad, at.y - pad}, {at.x + box.x + pad, at.y + box.y + pad}, IM_COL32(16, 16, 18, 230),
                        pad);
    draw->AddText(at, IM_COL32(255, 255, 255, 255), text);
}
// Box with 6 face handles. Drag a handle to move that face along its axis (grid-snapped) from any camera angle; the
// nearest handle wins where 2 overlap. Returns true on the release that changed the bounds; bounds update live while
// dragging. `face` on release tells which face moved (axis = face / 2, maximum side when odd). Each handle uses
// the gizmo's colour for the face's axis and are drawn at 2/3 of a knob; the grab radius stays 2 knob
// radii (3 drawn radii) so they remain easy to catch.
struct BoxDrag
{
    int face = -1, released_face = -1;
    CompileBounds start;
    ImVec2 mouse{}, per_unit{};
};
inline bool box_handles(const Camera &camera, CompileBounds &b, Vec3 ray, bool hovered, double grid, ImDrawList *draw,
                        ImVec2 origin, ImVec2 size, ImU32 color, BoxDrag &drag, bool *hot = nullptr)
{
    (void)ray;
    draw_box(camera, b, draw, origin, size, color, kit::with_alpha(color, .12f));
    const Vec3 center = (b.minimum + b.maximum) * .5;
    const auto mouse = ImGui::GetIO().MousePos;
    const float radius = handle_radius();
    auto value = [](Vec3 &v, int axis) -> double & { return axis == 0 ? v.x : axis == 1 ? v.y : v.z; };
    bool released = false;
    int over = -1;
    double over_depth = std::numeric_limits<double>::infinity();
    struct Knob
    {
        ImVec2 p, per_unit;
        bool shown;
    };
    std::array<Knob, 6> knobs{};
    for (int face = 0; face < 6; ++face)
    {
        const int axis = face / 2;
        Vec3 at = center;
        value(at, axis) = face % 2 ? value(b.maximum, axis) : value(b.minimum, axis);
        Vec3 direction{};
        value(direction, axis) = 1;
        auto &k = knobs[face];
        k.shown = project(camera, at, origin, size, k.p);
        if (!k.shown)
            continue;
        k.per_unit = axis_pixels_per_unit(camera, at, direction, origin, size);
        const float dx = mouse.x - k.p.x, dy = mouse.y - k.p.y;
        const double depth = length(at - camera.eye);
        if (hovered && drag.face < 0 && dx * dx + dy * dy <= radius * radius * 4 && depth < over_depth)
        {
            over = face;
            over_depth = depth;
        }
    }
    for (int face = 0; face < 6; ++face)
        if (knobs[face].shown)
            resize_knob(draw, knobs[face].p, axis_colors[face / 2],
                        drag.face == face || over == face, 2.f / 3);
    if (over >= 0 && drag.face < 0)
    {
        ImGui::SetMouseCursor(axis_cursor(knobs[over].per_unit));
        ImGui::SetTooltip("Drag to resize");
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            drag.face = over;
            drag.start = b;
            drag.mouse = mouse;
            drag.per_unit = knobs[over].per_unit;
        }
    }
    if (drag.face >= 0)
    {
        const int axis = drag.face / 2;
        const bool high = drag.face % 2;
        ImGui::SetMouseCursor(axis_cursor(drag.per_unit));
        auto start = drag.start;
        const double moved = axis_drag_units(drag.mouse, drag.per_unit),
                     v = snap((high ? value(start.maximum, axis) : value(start.minimum, axis)) + moved, grid);
        auto &lo = value(b.minimum, axis);
        auto &hi = value(b.maximum, axis);
        const double step = grid > 0 ? grid : 1.;
        if (high)
            hi = std::max(v, lo + step);
        else
            lo = std::min(v, hi - step);
        size_readout(draw, b.maximum - b.minimum);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            released = drag.start.minimum.x != b.minimum.x || drag.start.minimum.y != b.minimum.y ||
                       drag.start.minimum.z != b.minimum.z || drag.start.maximum.x != b.maximum.x ||
                       drag.start.maximum.y != b.maximum.y || drag.start.maximum.z != b.maximum.z;
            drag.released_face = drag.face;
            drag.face = -1;
        }
    }
    if (hot)
        *hot = over >= 0 || drag.face >= 0;
    return released;
}
// Draw-drag a footprint on the surface plane under the cursor; the box spans depth below it (or above it when upward).
// A drag sizes the box only once the pointer passes the system drag distance; a click without a drag places click (the
// box the tool previewed) when given, else ends with clicked set so the caller can treat it as a plain click.
// Placement never refuses a drag: an axis the drag leaves flat (a line drag, a drag inside one grid cell, a drag past
// the horizon) takes the previewed box's size on that axis, so every release yields a box with volume.
// The start call fixes the direction: upward spans depth above the clicked surface, else below it.
struct BoxDraw
{
    bool active = false, dragged = false, has_click = false, upward = false, clicked = false;
    Vec3 anchor{}, last{};
    CompileBounds bounds{}, click{};
};
inline bool box_draw(const Camera &camera, Vec3 ray, bool start, Vec3 start_point, double depth, double grid,
                     ImDrawList *draw, ImVec2 origin, ImVec2 size, ImU32 color, BoxDraw &d, bool upward = false,
                     const CompileBounds *click = nullptr)
{
    if (start)
    {
        d.active = true;
        d.dragged = false;
        d.clicked = false;
        d.upward = upward;
        d.has_click = click != nullptr;
        if (click)
            d.click = *click;
        d.anchor = {snap(start_point.x, grid), snap(start_point.y, grid), start_point.z};
        d.last = d.anchor;
    }
    if (!d.active)
        return false;
    auto solid = [](const CompileBounds &b) {
        return b.maximum.x > b.minimum.x && b.maximum.y > b.minimum.y && b.maximum.z > b.minimum.z;
    };
    if (!d.dragged && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
        d.dragged = true;
    if (!d.dragged)
    {
        if (d.has_click)
            draw_box(camera, d.click, draw, origin, size, color, kit::with_alpha(color, .18f));
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
            return false;
        d.active = false;
        d.clicked = true;
        if (!d.has_click)
            return false;
        d.bounds = d.click;
        // A flat preview (a tool size left at 0 on some axis) still places one grid cell on that axis.
        for (auto axis : {&Vec3::x, &Vec3::y, &Vec3::z})
            if (!(d.bounds.maximum.*axis > d.bounds.minimum.*axis))
            {
                const double half = (grid > 0 ? grid : 1.) * .5, mid = d.bounds.minimum.*axis;
                d.bounds.minimum.*axis = mid - (axis == &Vec3::z && d.upward ? 0 : half);
                d.bounds.maximum.*axis = mid + (axis == &Vec3::z && d.upward ? 2 * half : half);
            }
        return solid(d.bounds);
    }
    // A cursor past the horizon keeps the last footprint corner instead of collapsing the box.
    Vec3 hit;
    if (ray_plane(camera.eye, ray, d.anchor, {0, 0, 1}, hit))
        d.last = {snap(hit.x, grid), snap(hit.y, grid), d.anchor.z};
    hit = d.last;
    // Default size per axis: the previewed box, else one grid cell (the editor's own unit).
    const Vec3 fallback = d.has_click ? d.click.maximum - d.click.minimum : Vec3{grid, grid, grid};
    auto span = [&](double a, double b, double preset, double &lo, double &hi) {
        lo = std::min(a, b);
        hi = std::max(a, b);
        if (hi > lo)
            return;
        const double half = (preset > 0 ? preset : grid > 0 ? grid : 1.) * .5;
        lo = a - half;
        hi = a + half;
    };
    span(d.anchor.x, hit.x, fallback.x, d.bounds.minimum.x, d.bounds.maximum.x);
    span(d.anchor.y, hit.y, fallback.y, d.bounds.minimum.y, d.bounds.maximum.y);
    const double height = depth > 0 ? depth : fallback.z > 0 ? fallback.z : grid > 0 ? grid : 1.;
    d.bounds.minimum.z = d.upward ? d.anchor.z : d.anchor.z - height;
    d.bounds.maximum.z = d.upward ? d.anchor.z + height : d.anchor.z;
    draw_box(camera, d.bounds, draw, origin, size, color, kit::with_alpha(color, .18f));
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        d.active = false;
        return solid(d.bounds);
    }
    return false;
}
// Ring in a plane with 1 drag handle on its rim; returns true on the release that changed radius.
struct RadiusDrag
{
    bool active = false;
    double start = 0;
    ImVec2 mouse{}, per_unit{};
};
inline bool radius_handle(const Camera &camera, Vec3 center, Vec3 normal, double &radius, Vec3 ray, bool hovered,
                          double grid, ImDrawList *draw, ImVec2 origin, ImVec2 size, ImU32 color, RadiusDrag &drag,
                          bool *hot = nullptr, map::TerrainBrushShape shape = map::TerrainBrushShape::Circle)
{
    normal = normalized(normal);
    Vec3 u = std::abs(normal.z) < .9 ? normalized(cross(normal, {0, 0, 1})) : normalized(cross(normal, {1, 0, 0}));
    Vec3 v = cross(normal, u);
    if (shape == map::TerrainBrushShape::Square)
    {
        // The square lies on the brush axes the terrain brushes measure with; the knob sits mid-edge.
        map::TerrainPoint t, b;
        map::terrain_brush_axes({normal.x, normal.y, normal.z}, t, b);
        u = {t.x, t.y, t.z};
        v = {b.x, b.y, b.z};
        const Vec3 corners[] = {center + (u + v) * radius, center + (v - u) * radius, center - (u + v) * radius,
                                center + (u - v) * radius};
        for (int i = 0; i < 4; ++i)
        {
            ImVec2 p, q;
            if (project(camera, corners[i], origin, size, p) && project(camera, corners[(i + 1) % 4], origin, size, q))
                draw->AddLine(p, q, color, 2);
        }
    }
    const int segments =
        shape == map::TerrainBrushShape::Square ? -1 : std::clamp(int(radius / std::max(grid, 1e-3)) * 4, 32, 256);
    ImVec2 previous{};
    bool have = false;
    for (int i = 0; i <= segments; ++i)
    {
        const double a = 6.283185307179586 * i / segments;
        ImVec2 p;
        const bool ok =
            project(camera, center + u * (std::cos(a) * radius) + v * (std::sin(a) * radius), origin, size, p);
        if (ok && have)
            draw->AddLine(previous, p, color, 2);
        previous = p;
        have = ok;
    }
    const Vec3 handle_world = center + u * radius;
    ImVec2 handle;
    bool released = false, grab = false;
    const float r = handle_radius();
    const ImVec2 per_unit = axis_pixels_per_unit(camera, handle_world, u, origin, size);
    if (project(camera, handle_world, origin, size, handle))
    {
        const auto mouse = ImGui::GetIO().MousePos;
        const float dx = mouse.x - handle.x, dy = mouse.y - handle.y;
        grab = hovered && dx * dx + dy * dy <= r * r * 4;
        resize_knob(draw, handle, color, grab || drag.active);
    }
    if (grab && !drag.active)
    {
        ImGui::SetMouseCursor(axis_cursor(per_unit));
        ImGui::SetTooltip("Drag to resize");
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            drag.active = true;
            drag.start = radius;
            drag.mouse = ImGui::GetIO().MousePos;
            drag.per_unit = per_unit;
        }
    }
    if (drag.active)
    {
        // Screen-space drag along the rim direction: responds at every camera angle, including edge-on rings.
        (void)ray;
        radius = std::max(grid > 0 ? grid : 1., snap(drag.start + axis_drag_units(drag.mouse, drag.per_unit), grid));
        ImGui::SetMouseCursor(axis_cursor(drag.per_unit));
        char text[48];
        std::snprintf(text, sizeof text, "Radius %.0f", radius);
        const auto mouse = ImGui::GetIO().MousePos;
        draw->AddText({mouse.x + ImGui::GetFontSize(), mouse.y + ImGui::GetFontSize()}, IM_COL32(255, 255, 255, 255),
                      text);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            drag.active = false;
            released = radius != drag.start;
        }
    }
    if (hot)
        *hot = grab || drag.active;
    return released;
}
// Stem from base along direction with a knob at its tip; dragging the knob sets length within
// [lo,hi] (world units). Returns true on the release that changed length.
struct AxisDrag
{
    bool active = false;
    double start = 0;
    ImVec2 mouse{}, per_unit{};
};
inline bool axis_handle(const Camera &camera, Vec3 base, Vec3 direction, double &length, double lo, double hi, Vec3 ray,
                        bool hovered, ImDrawList *draw, ImVec2 origin, ImVec2 size, ImU32 color, AxisDrag &drag,
                        bool *hot = nullptr)
{
    direction = normalized(direction);
    ImVec2 a, b;
    bool grab = false, released = false;
    const float r = handle_radius();
    const ImVec2 per_unit = axis_pixels_per_unit(camera, base + direction * length, direction, origin, size);
    if (project(camera, base, origin, size, a) && project(camera, base + direction * length, origin, size, b))
    {
        const auto mouse = ImGui::GetIO().MousePos;
        const float dx = mouse.x - b.x, dy = mouse.y - b.y;
        grab = hovered && dx * dx + dy * dy <= r * r * 4;
        draw->AddLine(a, b, color, 2);
        resize_knob(draw, b, color, grab || drag.active);
    }
    if (grab && !drag.active)
    {
        ImGui::SetMouseCursor(axis_cursor(per_unit));
        ImGui::SetTooltip("Drag to resize");
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            drag.active = true;
            drag.start = length;
            drag.mouse = ImGui::GetIO().MousePos;
            drag.per_unit = per_unit;
        }
    }
    if (drag.active)
    {
        // Screen-space drag along the stem: responds at every camera angle, including looking down the stem.
        (void)ray;
        length = std::clamp(drag.start + axis_drag_units(drag.mouse, drag.per_unit), lo, hi);
        ImGui::SetMouseCursor(axis_cursor(drag.per_unit));
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            drag.active = false;
            released = length != drag.start;
        }
    }
    if (hot)
        *hot = grab || drag.active;
    return released;
}
} // namespace tool_kit

std::string model_place_class(const State &s);  // map_editor_prop_entities.inl
std::vector<std::string> model_place_classes();
namespace model_picker
{

namespace tk = tool_kit;
namespace kit = rsr::ui;
// The class placed models get (Models pane, building tiers, game assets) is remembered with the editor's ImGui
// settings: the user's last choice comes back next session. Static props are the default (State::place_static_props).
struct ClassMemory
{
    std::string cls;
    const State *applied = nullptr;
};
inline ClassMemory &class_memory()
{
    static ClassMemory m;
    return m;
}
inline void initialize_preferences()
{
    if (!ImGui::GetCurrentContext() || ImGui::FindSettingsHandler("ReSourceModelPlacement"))
        return;
    ImGuiSettingsHandler handler;
    handler.TypeName = "ReSourceModelPlacement";
    handler.TypeHash = ImHashStr(handler.TypeName);
    handler.ReadOpenFn = [](ImGuiContext *, ImGuiSettingsHandler *, const char *name) -> void * {
        return std::string_view(name) == "Last" ? &class_memory() : nullptr;
    };
    handler.ReadLineFn = [](ImGuiContext *, ImGuiSettingsHandler *, void *, const char *line) {
        constexpr std::string_view key = "Class=";
        if (std::string_view value(line); value.starts_with(key))
        {
            class_memory().cls = std::string(value.substr(key.size()));
            class_memory().applied = nullptr;
        }
    };
    handler.WriteAllFn = [](ImGuiContext *, ImGuiSettingsHandler *, ImGuiTextBuffer *out) {
        if (class_memory().cls.empty())
            return;
        out->appendf("[ReSourceModelPlacement][Last]\nClass=%s\n\n", class_memory().cls.c_str());
    };
    ImGui::AddSettingsHandler(&handler);
    // The tile size every picker grid shares (Preview: N px), remembered the same way.
    ImGuiSettingsHandler tiles;
    tiles.TypeName = "ReSourcePickerTiles";
    tiles.TypeHash = ImHashStr(tiles.TypeName);
    tiles.ReadOpenFn = [](ImGuiContext *, ImGuiSettingsHandler *, const char *name) -> void * {
        return std::string_view(name) == "Shared" ? &rsr::map::map_picker_tile_size() : nullptr;
    };
    tiles.ReadLineFn = [](ImGuiContext *, ImGuiSettingsHandler *, void *, const char *line) {
        if (int size = 0; std::sscanf(line, "Size=%d", &size) == 1 && size > 0)
            rsr::map::map_picker_tile_size() = size;
    };
    tiles.WriteAllFn = [](ImGuiContext *, ImGuiSettingsHandler *, ImGuiTextBuffer *out) {
        out->appendf("[ReSourcePickerTiles][Shared]\nSize=%d\n\n", rsr::map::map_picker_tile_size());
    };
    ImGui::AddSettingsHandler(&tiles);
}
// Call before any control that changes the placed class: restores the remembered class once per editor state,
// then records every later change. A remembered class the schema no longer offers is ignored.
inline void remember_place_class(State &s)
{
    auto &m = class_memory();
    if (m.applied != &s)
    {
        m.applied = &s;
        const auto offered = model_place_classes();
        if (!m.cls.empty() && std::find(offered.begin(), offered.end(), m.cls) != offered.end())
        {
            s.place_class = m.cls;
            s.place_static_props = rb_class_is_s3("static_prop", m.cls);
        }
        return;
    }
    if (const auto now = model_place_class(s); now != m.cls)
    {
        m.cls = now;
        ImGui::MarkIniSettingsDirty();
    }
}
} // namespace model_picker
void model_placement_control(State &s);
std::string model_place_class(const State &s);
void refresh_authoring_catalog(State &s); // map_editor_right.inl
std::span<const std::string> effect_sources(const State &s); // map_editor_right.inl
// A colour in the map and where it is.
struct MapColour
{
    Vec3 at;
    std::array<float, 3> rgb{};
};
namespace blend_paint // map_blend_paint.inl
{
void initialize_preferences();
// Tile, name, Change (opens the picker drawer in the viewport) and Pick from map. owner names the edited object: the
// drawer closes when its field is no longer shown. True when the user picked another value.
bool model_field(State &s, const std::string &owner, const std::string &current, std::string &picked,
                 ID3D11Device *device);
bool colour_field(State &s, const std::string &owner, std::array<float, 3> &rgb,
                  const std::function<std::vector<MapColour>()> &colours, const char *title = "Light colour");
// Height the open drawer takes from the bottom of a viewport of this height; the view is drawn in what is left.
float reserve_drawer(const State &s, float available);
// A host that can close the Paint materials panel: offer before drawing it, then ask whether Close was pressed.
void offer_close();
bool close_asked();
} // namespace blend_paint
namespace inspector_pickers // map_editor_inspector_pickers.inl
{
// Packages a model comes from, the first ones shown and the rest behind their count.
void package_rows(const std::string &model);
// The same in 1 line: "name.rpak and 3 more". Empty when no loaded package holds the model.
std::string package_summary(const std::string &model);
// A model's picture and name with a second line.
void model_card(const std::string &model, const char *detail, ID3D11Device *device);
// A path as 1 fitted line; a click turns it into a text field. True when Enter changed value.
bool path_line(const std::string &owner, std::string &value, const char *hint);
// The model's own skins as tiles with a render of each. owner names the edited object. True when picked changed it.
bool skin_field(const std::string &owner, const std::string &model, const std::string &current, std::string &picked,
                ID3D11Device *device);
// Label with 1 to 3 number fields under it, a coloured letter before each. live: values follow every step of a drag,
// else only its end. Returns the edited component, or -1.
int number_row(const char *id, const char *label, std::span<const char *const> letters, double *values, float speed,
               double low, const char *format, bool live, const char *tooltip = nullptr, bool axis_colors = true);
// The number fields alone, in the rest of the line and in the ID of the caller. digits: most decimals shown; the field
// opens with the full value when it is typed. unit follows the number. idle: text shown instead of the numbers until a
// field is used ("Mixed").
int number_cells(std::span<const char *const> letters, double *values, float speed, double low, int digits, bool live,
                 const char *tooltip = nullptr, bool axis_colors = true, const char *unit = "",
                 const char *idle = nullptr);
// What an entity key names: from the entity schema's key roles, else from what the loaded packages call its value.
enum class ValueKind
{
    Text,
    Model,
    Material,
    Effect,
    Target
};
ValueKind value_kind(State &s, std::string_view classname, std::string_view key, const std::string &value);
// The picker of that kind; drawn is false (and nothing is drawn) when the key takes plain text.
bool value_field(State &s, const std::string &owner, std::string_view classname, std::string_view key,
                 std::string &value, ID3D11Device *device, bool &drawn);
} // namespace inspector_pickers
namespace brush_presets
{

void initialize_preferences();
void open(State &s, int kind = -1);
void panel(State &s, ID3D11Device *device, bool can_edit);
// The open shape or building: its sizes, materials and repeats. The Place pane draws it unless Properties does.
void settings(State &s, ID3D11Device *device, bool can_edit);
// Puts the shape these options make on the cursor, without the Presets page.
void place(State &s, Options options);
// Its sizes, material and repeats, while it is on the cursor.
void placed_settings(State &s);
bool active(const State &s);
} // namespace brush_presets
namespace place_ui // map_editor_place_tiles.inl
{

struct GridCell
{
    const char *label = "", *about = "";
};
// Dark picture tiles in columns: the picture, the name and what it is in small text. A tile keeps every word of its
// name, so the tiles of 1 row are as high as the longest name needs. item runs after each tile, as its last item.
void grid(const char *id, int columns, std::size_t count, const std::function<GridCell(std::size_t)> &cell,
          const std::function<bool(std::size_t)> &selected,
          const std::function<void(std::size_t, ImVec2, ImVec2)> &picture,
          const std::function<void(std::size_t, bool clicked)> &item);
// 1 dark row of a list of the map's own objects: a name and a small fact at its end.
void row_text(ImVec2 lo, ImVec2 hi, bool hot, const std::string &name, const std::string &end, const ImU32 *dot);
bool model_picture(ID3D11Device *device, const std::string &name, ImVec2 lo, ImVec2 hi, ImU32 box, bool facing);
const char *search_hint(State &s, std::string_view category);
// The first content of a Place category. True when the category's full lists follow below it; drew says whether any
// tile was shown.
bool pane(State &s, std::string_view category, const char *filter, ID3D11Device *device, bool &drew);
// Every entity class of a Place category as picture tiles, grouped by what the things do. False when nothing fits.
bool class_tiles(State &s, int category, const char *filter, ID3D11Device *device);
// Picture of an entity class: its model, else its icon, inside a box when it fills an area.
void class_picture(ID3D11Device *device, std::string_view classname, ImVec2 lo, ImVec2 hi);
// What a tile says about a class: the first line of its description.
std::string class_line(std::string_view classname);
// Whether a tile of the open pane already places this preset.
bool tile_places(State &s, std::string_view category, const rsr::map::quick_presets::Preset &p);
// The object on the cursor, in Properties: picture, settings, what the map already holds. False when there is none.
bool next_object(State &s, ID3D11Device *device);
// Whether Properties shows the next object, so the Place pane does not repeat its settings.
bool details_shown(const State &s);
// What the entity sends to others when something happens to it. True when it changed.
bool output_rows(Entity &e);
// The reach of the light on the cursor, and of the selected light with a handle that changes it. True while the
// handle has the mouse.
bool light_viewport(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size);
bool owns_click();
// The kinds of sound as picture tiles. Returns the class that was clicked, empty when none was.
std::string sound_kinds(std::string_view active);
// Settings of the shape on the cursor. False when it is no shape.
bool shape_settings(State &s);
// The shapes the viewport menu offers, with the pictures of their tiles.
std::size_t menu_shape_count(State &s);
const char *menu_shape_label(State &s, std::size_t i);
void menu_shape_picture(State &s, std::size_t i, ImVec2 lo, ImVec2 hi);
void menu_shape_pick(State &s, std::size_t i);
// Throws when a kind that can be placed has no tile, no picture of its own or no line that explains it.
void test_panes();
} // namespace place_ui
void model_placement_control(State &s);
bool place_model_batch(State &, std::string_view, std::span<const Vec3>);
Entity model_entity(State &, std::string_view, Vec3, bool);
void place_models(State &, std::vector<Entity>);
namespace preset_pool
{

Browser &browser();
std::vector<fs::path> library_packages();
bool library_indexing(std::size_t &done, std::size_t &total);
void mount_missing_models(std::uint64_t load_generation);
std::size_t missing_models_waiting();
void mount_missing_effects(std::uint64_t load_generation);
std::size_t missing_effects_waiting();
const std::string &missing_models_failure();
bool loading_status(const char *what);
namespace tk = tool_kit;
void panel(State &s, ID3D11Device *device, bool can_edit, bool models_only = false);
} // namespace preset_pool

namespace quick_presets_ui
{

namespace qp = rsr::map::quick_presets;
using qp::iequal;
struct Runtime
{
    qp::Library lib;
    bool loaded = false;
    std::map<std::string, std::uint64_t, std::less<>> provided; // kind -> revision its provided presets came from
    char save_name[128]{}, save_category[128]{"My presets"}, rename[128]{};
    std::uint64_t lights_revision = ~std::uint64_t{};
    std::vector<ObjectId> lights;
    char light_filter[128]{};
    bool transaction = false;
    std::array<int, 3> kelvin_rgb{-1, -1, -1};
    float kelvin = 6500;
    std::uint64_t generation = 0; // counts reloads; content cached per preset follows it
    // Presets browser (map_editor_presets_browser.inl): content filter (0 all, 1 brushes, 2 models, 3 mixed), search,
    // and what the Save popup saves (empty: the selection).
    int content = 0;
    char browser_filter[128]{};
    std::function<bool(State &, qp::Preset &, std::string &)> save_source;
    bool open_save = false;
    // "Harvest open map": the open map's entities are collected on the UI thread, then Harvest::write (which waits for
    // the installed-game material library to resolve cables) runs here off it; polled by harvest_poll.
    struct HarvestDone
    {
        qp::HarvestReport report;
        std::string error;
        bool ok = false;
    };
    rsr::map::Task<HarvestDone> harvest;
};
Runtime &rt();
} // namespace quick_presets_ui

namespace quick_lighting
{

namespace qp = rsr::map::quick_presets;
using qp::iequal;
using quick_presets_ui::rt;
void draw(State &s);
} // namespace quick_lighting

void studio_rail(const char *id, const ui::PropTab *tabs, const SI *glyphs, int count, int &active,
                 const char *const *hints = nullptr);
void primitive_placement(State &s, bool start);
void tool_body(State &s, ID3D11Device *device);
const char *tool_title(const State &s);
void model_browser_settings(State &s, ID3D11Device *device); // map_editor_right.inl
void model_browser_list(State &s, ID3D11Device *device);
// Place categories other code names (indexes into draw_place_panel's list); paint hosts painting and blending.
constexpr int scripts_category = 13, script_props_category = 14, movers_category = 15, paint_category = 16;
void draw_place_panel(State &s, ID3D11Device *device);
namespace skybox_wf
{

using Bytes = std::vector<std::uint8_t>;
bool placement(State &s, Vec3 &position, std::string &modelscale);
void panel(State &s, ID3D11Device *device);
} // namespace skybox_wf

namespace quick_presets_ui
{

namespace bp = brush_presets;
} // namespace quick_presets_ui

bool commit_viewport_decal(State &s, Vec3 position, Vec3 normal, const DecalOptions &options, ObjectId &id,
                           std::string &error);
bool commit_viewport_decal(State &s, Vec3 position, ObjectId &id, std::string &error);
void update_material_names(State &s);
namespace build_tools
{

namespace tk = tool_kit;
namespace kit = rsr::ui;
void navmesh_overlay(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size);

// Which tab of the Build panel is shown: 0 Build, 1 Test.
inline int pane_tab = 0;
void build_panel(State &s);
} // namespace build_tools

namespace decal_edit
{

void place_viewport(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size);
bool handles(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size);
} // namespace decal_edit

void surface_panel(State &s);
bool tool_tile(const char *id, StudioIcon glyph, rsr::ui::Icon fallback, const char *caption, bool selected,
               const std::string &tooltip, float edge);
float tool_tile_edge(std::span<const char *const> captions);
const TerrainMesh *selected_terrain(const State &s);
bool refine_selected_terrain(State &s);
bool offer_terrain(State &s);
void terrain_tool_hint(State &);
void tool_guide(State &);                                            // map_editor_tool_guides.inl
void tool_guide(const char *key, const char *action = nullptr);      // the guide of 1 named tool
void terrain_tool_tiles(State &);
double tool_extent(const State &);
void box_hologram(const State &s, Vec3 lower, Vec3 upper, ImU32 color, ImDrawList *draw, ImVec2 origin, ImVec2 size);
CompileBounds rest_box(Vec3 at, Vec3 normal, Vec3 extent);
bool work_plane_point(const State &s, Vec3 ray, double preferred_z, Vec3 &at);
void entity_hologram(const State &s, const std::string &cls, Vec3 at, ImDrawList *draw, ImVec2 origin, ImVec2 size);
double tool_extent(const State &s);
bool place_editor_water(State &s);
// Audio tool in the viewport: the selected entity's audible radius (or volume box) with handles,
// and click (point classes) or drag (volume classes) placement while placing is armed.
void authoring_ring(const Camera &camera, Vec3 center, Vec3 normal, double radius, ImDrawList *draw, ImVec2 origin,
                    ImVec2 size, ImU32 color);
// Terrain brush outline: the circle above, or the square footprint on the same brush axes the brush applies.
void authoring_ring(const Camera &camera, Vec3 center, Vec3 normal, double radius, ImDrawList *draw, ImVec2 origin,
                    ImVec2 size, ImU32 color, TerrainBrushShape shape);
bool audio_viewport(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size);
void water_viewport(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size);
// Brush circle in the viewport. It follows the cursor and parks while the cursor is inside it, so
// the rim knob (radius) and the center stem (strength) can be dragged. Returns true while a knob
// owns the mouse; the caller then skips painting.
struct BrushRing
{
    bool valid = false;
    Vec3 center{}, normal{0, 0, 1};
    tool_kit::RadiusDrag radius;
    tool_kit::AxisDrag strength;
};
bool brush_ring(State &s, BrushRing &ring, bool hovered, bool stroking, const PickResult &target, bool on_target,
                bool follow_normal, Vec3 ray, double &radius, double radius_max, double *strength, double strength_max,
                ImU32 color, ImDrawList *draw, ImVec2 origin, ImVec2 size,
                TerrainBrushShape shape = TerrainBrushShape::Circle);
bool sculpt_brush_overlay(State &s, bool hovered, const PickResult &target, Vec3 ray, ImDrawList *draw, ImVec2 origin,
                          ImVec2 size);
struct ZiplineTool
{
    int stage = 0, frame = -1, drag = -1;
    bool lift = false, consumed = false;
    double grab = 0, height = 0;
};
ZiplineTool &zipline_tool();
void zipline_panel(State &s, bool can_edit);
bool zipline_viewport(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size);
using KI = rsr::ui::Icon;
// Guard posts and patrol paths (map_guard_tools.inl), a section of the NPCs page.
namespace guard_tools
{
void panel(State &s, bool can_edit);
bool viewport(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size);
bool escape_busy();                       // Esc belongs to this tool now
bool draws(ObjectId from, ObjectId to); // the leg between 2 patrol points, instead of the plain link line
} // namespace guard_tools
namespace gameplay_tools
{

namespace tk = tool_kit;
namespace kit = rsr::ui;

inline constexpr std::string_view npc_bases[] = {"CAI_BaseNPC", "CSpawner"};
inline constexpr std::string_view spawn_bases[] = {"CTeamSpawnPoint"};
inline constexpr std::string_view point_bases[] = {"CAI_Hint", "CNodeEnt", "CAssaultPoint", "CPathCorner",
                                                   "CPathTrack"};
inline constexpr std::string_view trigger_bases[] = {"CBaseTrigger"};
struct GroupSpec
{
    std::span<const std::string_view> bases;
    bool ai_graph; // placing one turns the AI graph of the build on
};
inline const GroupSpec npc_groups[] = {{npc_bases, true}, {spawn_bases, false}, {point_bases, true}};
inline const GroupSpec trigger_groups[] = {{trigger_bases, false}};

// ------------------------------------------------------------------ schema
inline bool built_on(const S3EntityClass &c, std::span<const std::string_view> bases)
{
    for (auto base : bases)
    {
        if (c.native_class == base || c.datamap == base)
            return true;
        for (const auto &f : c.fields)
            if (f.declared_by == base)
                return true;
    }
    return false;
}
// "OnStartTouch" -> "On start touch", "cover_stand" -> "Cover stand".
inline std::string words(std::string_view name)
{
    std::string out;
    char prev = 0;
    for (char c : name)
    {
        const auto u = static_cast<unsigned char>(c);
        if (c == '_' || c == ' ')
        {
            if (!out.empty() && out.back() != ' ')
                out += ' ';
            prev = ' ';
            continue;
        }
        if (std::isupper(u) && prev &&
            (std::islower(static_cast<unsigned char>(prev)) || std::isdigit(static_cast<unsigned char>(prev))) &&
            !out.empty() && out.back() != ' ')
            out += ' ';
        out += char(std::tolower(u));
        prev = c;
    }
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    if (!out.empty())
        out[0] = char(std::toupper(static_cast<unsigned char>(out[0])));
    return out;
}
struct Entry
{
    std::string_view classname;
    std::string caption, about;
    bool described{}, ai_graph{};
};
struct Group
{
    std::string title;
    std::vector<Entry> entries;
};
// The classes built on the bases of the specs, grouped by what they do (entity-purposes.json).
inline std::vector<Group> make_groups(std::span<const GroupSpec> specs)
{
    std::vector<std::string_view> names;
    std::unordered_map<std::string_view, bool> graph;
    for (const auto &spec : specs)
        for (const auto &c : rb_entity_schema_s3())
            if (!graph.contains(c.classname) && built_on(c, spec.bases))
            {
                names.push_back(c.classname);
                graph.emplace(c.classname, spec.ai_graph);
            }
    std::vector<Group> out;
    for (const auto &group : group_entity_classes(names))
    {
        Group g{group.title, {}};
        for (const auto &row : group.rows)
        {
            const auto about = rb_entity_description_s3(row.classname);
            g.entries.push_back({row.classname, row.label, about.empty() ? row.label : std::string(about),
                                 !about.empty(), graph.at(row.classname)});
        }
        out.push_back(std::move(g));
    }
    return out;
}
inline const std::vector<Group> &npc_tiles()
{
    static const auto groups = make_groups(npc_groups);
    return groups;
}
inline const std::vector<Group> &trigger_tiles()
{
    static const auto groups = make_groups(trigger_groups);
    return groups;
}
inline const Entry *find_entry(const std::vector<Group> &groups, std::string_view classname,
                               const Group **group = nullptr)
{
    for (const auto &g : groups)
        for (const auto &e : g.entries)
            if (e.classname == classname)
            {
                if (group)
                    *group = &g;
                return &e;
            }
    return nullptr;
}
inline bool numeric(S3FieldType type)
{
    return type == S3FieldType::Float || type == S3FieldType::Integer || type == S3FieldType::Short ||
           type == S3FieldType::Byte || type == S3FieldType::Float16Id;
}
inline std::vector<std::string_view> fields_of(std::string_view classname, bool (S3EntityField::*role)() const noexcept)
{
    std::vector<std::string_view> out;
    if (const auto *c = rb_find_entity_s3(classname))
        for (const auto &f : c->fields)
            if ((f.*role)() && !rb_map_output_blocked_s3(f.name) &&
                std::find(out.begin(), out.end(), f.name) == out.end())
                out.push_back(f.name);
    return out;
}
inline double parse_number(std::string_view text, double fallback)
{
    double v{};
    const auto r = std::from_chars(text.data(), text.data() + text.size(), v);
    return r.ec == std::errc{} && std::isfinite(v) ? v : fallback;
}
inline std::string number_text(double v)
{
    char text[64];
    std::snprintf(text, sizeof text, "%.9g", v);
    return text;
}

// ------------------------------------------------------------------ state and caches
struct Node
{
    ObjectId id{};
    std::string classname, name, guid;
    Vec3 center{}, minimum{}, maximum{};
    bool volume{};
};
enum class Pick
{
    None,
    Link,
    Output
};
struct RadiusKey
{
    std::string name;
    double value{};
};
struct Tools
{
    int npc_frame = -10, trigger_frame = -10, owned_frame = -10;
    std::string npc_armed, trigger_armed, npc_search, trigger_search;
    bool npc_graph{};
    Pick pick{};
    ObjectId pick_source{};
    std::size_t pick_output{};
    bool pick_new{};
    double trigger_height = 128;
    Entity trigger_settings, npc_settings; // keys the user set for the next trigger and the next NPC or point
    tk::BoxDraw drawing;
    ObjectId drawing_selects{}; // a click (no drag) that started on this entity selects it
    tk::BoxDrag handles;
    std::vector<tk::RadiusDrag> rings;
    std::vector<RadiusKey> radii;
    ObjectId radii_entity{};
    std::uint64_t radii_revision = ~0ull;
    std::uint64_t revision = ~0ull;
    std::vector<Node> nodes;
    std::vector<std::pair<std::size_t, std::size_t>> edges;
    std::unordered_map<std::string, std::string> models;
    std::uint64_t selection_revision = ~0ull, selection_document = ~0ull;
    ObjectId selected{};
    std::uint64_t box_revision = ~0ull;
    ObjectId box_selected{};
    bool box_ok{};
    TriggerDraft box_draft;
    CompileBounds box_live{};
    ObjectId keys_entity{};
    std::uint64_t keys_revision = ~0ull;
    std::unordered_map<std::string, std::string> keys;
    struct OutputEdit
    {
        double delay{};
        std::string parameter;
        std::uint32_t times{1};
    };
    ObjectId outputs_entity{};
    std::uint64_t outputs_revision = ~0ull;
    std::vector<OutputEdit> outputs;
};
inline Tools &tools()
{
    static Tools t;
    return t;
}
inline bool npc_active()
{
    return tools().npc_frame >= ImGui::GetFrameCount() - 1;
}
inline bool trigger_active()
{
    return tools().trigger_frame >= ImGui::GetFrameCount() - 1;
}
// True on frames where a gameplay tool used the click, so the viewport does not also select.
inline bool owns_click()
{
    return tools().owned_frame == ImGui::GetFrameCount();
}
// Escape belongs to the tool while it cancels a pick, a placement or a drawn volume.
inline bool escape_busy()
{
    const auto &t = tools();
    return (npc_active() || trigger_active()) &&
           (t.pick != Pick::None || t.drawing.active || (npc_active() && !t.npc_armed.empty()));
}

inline void refresh(const State &s)
{
    auto &t = tools();
    if (t.revision == s.editor.revision())
        return;
    t.revision = s.editor.revision();
    t.nodes.clear();
    t.edges.clear();
    t.models.clear();
    const auto &doc = s.editor.document();
    std::unordered_multimap<std::string, std::size_t> names;
    std::unordered_map<std::string, std::size_t> guids;
    auto skip = [](const std::string &c) {
        return c.empty() || rb_is_world_class_s3(c);
    };
    std::vector<FacePolygon> faces;
    std::string error;
    for (const auto &e : doc.entities)
    {
        Node n;
        n.classname = e.property("classname");
        if (skip(n.classname))
            continue;
        n.id = e.id;
        n.name = e.property("targetname");
        n.guid = e.property("link_guid");
        bool any = false;
        for (const auto &b : e.brushes)
        {
            faces.clear();
            if (!polygons(b, faces, error))
                continue;
            for (const auto &f : faces)
                for (const auto v : f.vertices)
                {
                    if (!any)
                    {
                        n.minimum = n.maximum = v;
                        any = true;
                    }
                    else
                    {
                        n.minimum = {std::min(n.minimum.x, v.x), std::min(n.minimum.y, v.y),
                                     std::min(n.minimum.z, v.z)};
                        n.maximum = {std::max(n.maximum.x, v.x), std::max(n.maximum.y, v.y),
                                     std::max(n.maximum.z, v.z)};
                    }
                }
        }
        n.volume = any;
        n.center = any ? (n.minimum + n.maximum) * .5 : e.origin();
        if (auto model = e.property("model"); !model.empty() && model.front() != '*')
            t.models.try_emplace(n.classname, std::move(model));
        const auto at = t.nodes.size();
        if (!n.name.empty())
            names.emplace(n.name, at);
        if (!n.guid.empty())
            guids.emplace(n.guid, at);
        t.nodes.push_back(std::move(n));
    }
    std::size_t i = 0;
    for (const auto &e : doc.entities)
    {
        const auto cls = e.property("classname");
        if (skip(cls))
            continue;
        for (const auto &[k, v] : e.properties)
        {
            if (v.empty())
                continue;
            if (k.starts_with("link_to_guid_"))
            {
                if (auto g = guids.find(v); g != guids.end() && g->second != i)
                    t.edges.emplace_back(i, g->second);
                continue;
            }
            if (k != "target" && !rb_is_output_s3(cls, k))
                continue;
            const auto [a, b] = names.equal_range(v.substr(0, v.find_first_of(",\x1b")));
            for (auto it = a; it != b; ++it)
                if (it->second != i)
                    t.edges.emplace_back(i, it->second);
        }
        ++i;
    }
}
inline const Node *node(ObjectId id)
{
    for (const auto &n : tools().nodes)
        if (n.id == id)
            return &n;
    return nullptr;
}
inline std::string caption(const Node &n)
{
    if (!n.name.empty())
        return n.name;
    if (const auto *e = find_entry(npc_tiles(), n.classname))
        return e->caption;
    if (const auto *e = find_entry(trigger_tiles(), n.classname))
        return e->caption;
    return words(n.classname);
}
// The one selected entity (a selected brush resolves to its owner); worldspawn does not count.
inline ObjectId selected_entity(const State &s)
{
    auto &t = tools();
    if (t.selection_revision == s.editor.selection_revision() && t.selection_document == s.editor.revision())
        return t.selected;
    t.selection_revision = s.editor.selection_revision();
    t.selection_document = s.editor.revision();
    t.selected = {};
    const auto &sel = s.editor.selection();
    if (sel.size() != 1)
        return {};
    for (const auto &e : s.editor.document().entities)
    {
        bool hit = e.id == sel.front();
        for (const auto &b : e.brushes)
            hit |= b.id == sel.front();
        if (hit)
        {
            if (!rb_is_world_class_s3(e.property("classname")))
                t.selected = e.id;
            break;
        }
    }
    return t.selected;
}
inline const Entity *entity(const Document &d, ObjectId id)
{
    for (const auto &e : d.entities)
        if (e.id == id)
            return &e;
    return nullptr;
}
inline Entity *entity(Document &d, ObjectId id)
{
    for (auto &e : d.entities)
        if (e.id == id)
            return &e;
    return nullptr;
}
template <class F> bool edit(State &s, F &&change)
{
    auto doc = s.editor.document();
    if (!change(doc))
        return false;
    std::string error;
    if (!s.editor.apply_document(std::move(doc), error))
    {
        if (!error.empty())
            s.status = error;
        return false;
    }
    changed(s);
    return true;
}
inline void select(State &s, ObjectId id)
{
    s.editor.select(id);
    selection_changed(s);
}
// Generated identities: a targetname from the class and id, a 64-bit hex GUID; both unique in the map.
inline std::string ensure_name(Document &d, ObjectId id)
{
    auto *e = entity(d, id);
    if (!e)
        return {};
    if (auto own = e->property("targetname"); !own.empty())
        return own;
    std::unordered_set<std::string> used;
    for (const auto &x : d.entities)
        if (auto n = x.property("targetname"); !n.empty())
            used.insert(std::move(n));
    const auto base = e->property("classname") + "_" + std::to_string(id);
    auto name = base;
    for (int n = 2; used.contains(name); ++n)
        name = base + "_" + std::to_string(n);
    e->set_property("targetname", name);
    return name;
}
inline std::string ensure_guid(Document &d, ObjectId id)
{
    auto *e = entity(d, id);
    if (!e)
        return {};
    if (auto own = e->property("link_guid"); !own.empty())
        return own;
    std::unordered_set<std::string> used;
    for (const auto &x : d.entities)
        if (auto g = x.property("link_guid"); !g.empty())
            used.insert(std::move(g));
    std::uint64_t x = 0x9e3779b97f4a7c15ull * (std::uint64_t(id) + 1);
    char text[17];
    do
    {
        x ^= x >> 31;
        x *= 0xbf58476d1ce4e5b9ull;
        x ^= x >> 29;
        std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(x));
    } while (used.contains(text));
    e->set_property("link_guid", text);
    return text;
}

// ------------------------------------------------------------------ links and outputs
inline void link(State &s, ObjectId from, ObjectId to)
{
    if (edit(s, [&](Document &d) {
            const auto guid = ensure_guid(d, to);
            const auto name = ensure_name(d, to);
            auto *a = entity(d, from);
            if (!a || guid.empty())
                return false;
            for (const auto &[k, v] : a->properties)
                if (k.starts_with("link_to_guid_") && v == guid)
                    return false;
            int n = 0;
            while (!a->property("link_to_guid_" + std::to_string(n)).empty())
                ++n;
            a->set_property("link_to_guid_" + std::to_string(n), guid);
            const auto keys = fields_of(a->property("classname"), &S3EntityField::is_key);
            if (std::find(keys.begin(), keys.end(), std::string_view("target")) != keys.end() &&
                a->property("target").empty())
                a->set_property("target", name);
            return true;
        }))
        s.status = "Linked";
}
struct Connection
{
    std::string target, input, parameter, delay{"0"}, count{"-1"};
};
inline Connection parse(std::string_view v)
{
    Connection c;
    std::string *parts[] = {&c.target, &c.input, &c.parameter, &c.delay, &c.count};
    const char separator = v.find('\x1b') != v.npos ? '\x1b' : ',';
    std::size_t start = 0;
    for (auto *p : parts)
    {
        if (start > v.size())
            break;
        const auto end = v.find(separator, start);
        *p = std::string(v.substr(start, end == v.npos ? v.npos : end - start));
        start = end == v.npos ? v.size() + 1 : end + 1;
    }
    return c;
}
inline std::string join(const Connection &c)
{
    return c.target + ',' + c.input + ',' + c.parameter + ',' + c.delay + ',' + c.count;
}
inline std::string first_input(std::string_view classname)
{
    const auto inputs = fields_of(classname, &S3EntityField::is_input);
    return inputs.empty() ? std::string{} : std::string(inputs.front());
}
// Edit the index-th output of an entity (outputs are schema output keys in property order).
template <class F> bool edit_output(State &s, ObjectId id, std::size_t index, F &&change)
{
    return edit(s, [&](Document &d) {
        auto *e = entity(d, id);
        if (!e)
            return false;
        const auto cls = e->property("classname");
        std::size_t n = 0;
        for (auto it = e->properties.begin(); it != e->properties.end(); ++it)
            if (rb_is_output_s3(cls, it->first) && n++ == index)
                return change(d, *e, it);
        return false;
    });
}
inline void connect(State &s, ObjectId from, ObjectId to, bool add, std::size_t index)
{
    if (add)
    {
        edit(s, [&](Document &d) {
            const auto name = ensure_name(d, to);
            auto *a = entity(d, from);
            auto *b = entity(d, to);
            if (!a || !b || name.empty())
                return false;
            const auto events = fields_of(a->property("classname"), &S3EntityField::is_output);
            if (events.empty())
                return false;
            Connection c;
            c.target = name;
            c.input = first_input(b->property("classname"));
            a->properties.emplace_back(std::string(events.front()), join(c));
            return true;
        });
        return;
    }
    edit_output(s, from, index, [&](Document &d, Entity &, auto it) {
        const auto name = ensure_name(d, to);
        const auto *b = entity(d, to);
        if (!b || name.empty())
            return false;
        auto c = parse(it->second);
        c.target = name;
        const auto inputs = fields_of(b->property("classname"), &S3EntityField::is_input);
        if (std::find(inputs.begin(), inputs.end(), std::string_view(c.input)) == inputs.end())
            c.input = inputs.empty() ? std::string{} : std::string(inputs.front());
        it->second = join(c);
        return true;
    });
}
// Radius keys (numeric schema keys named *radius*) of an entity with their current or default values.
inline const std::vector<RadiusKey> &radius_keys(const State &s, ObjectId id)
{
    auto &t = tools();
    const bool dragging = std::any_of(t.rings.begin(), t.rings.end(), [](const auto &r) { return r.active; });
    if (dragging || (t.radii_entity == id && t.radii_revision == s.editor.revision()))
        return t.radii;
    t.radii.clear();
    t.radii_entity = id;
    t.radii_revision = s.editor.revision();
    const auto *e = entity(s.editor.document(), id);
    const auto *c = e ? rb_find_entity_s3(e->property("classname")) : nullptr;
    if (!c)
        return t.radii;
    for (const auto &f : c->fields)
    {
        if (!f.is_key() || !numeric(f.type) || !tk::contains_ci(f.name, "radius") ||
            std::any_of(t.radii.begin(), t.radii.end(), [&](const auto &r) { return r.name == f.name; }))
            continue;
        const auto own = e->property(f.name);
        t.radii.push_back(
            {std::string(f.name), parse_number(own, f.default_value ? parse_number(*f.default_value, 0) : 0)});
    }
    t.rings.resize(t.radii.size());
    return t.radii;
}
inline void set_key(State &s, ObjectId id, const std::string &key, const std::string &value)
{
    edit(s, [&](Document &d) {
        auto *x = entity(d, id);
        if (!x || x->property(key) == value)
            return false;
        x->set_property(key, value);
        return true;
    });
}
inline bool trigger_placeable(std::string_view classname)
{
    static std::unordered_map<std::string_view, bool> known;
    auto [it, fresh] = known.try_emplace(classname, false);
    if (fresh)
    {
        TriggerDraft d;
        std::string error;
        set_trigger_draft_class(d, classname, error);
        it->second = error.empty() && d.classname == classname && trigger_draft_compilable(d, error);
    }
    return it->second;
}

// ------------------------------------------------------------------ viewport
inline int pick_node(const State &s, Vec3 ray, ImVec2 origin, ImVec2 size)
{
    const auto &t = tools();
    const auto mouse = ImGui::GetIO().MousePos;
    const float reach = ImGui::GetFontSize() * 1.2f;
    int best = -1;
    float best_distance = reach * reach;
    for (std::size_t i = 0; i < t.nodes.size(); ++i)
    {
        if (t.nodes[i].volume)
            continue;
        ImVec2 p;
        if (!project(s.camera, t.nodes[i].center, origin, size, p))
            continue;
        const float dx = p.x - mouse.x, dy = p.y - mouse.y, d = dx * dx + dy * dy;
        if (d < best_distance)
        {
            best_distance = d;
            best = int(i);
        }
    }
    if (best >= 0)
        return best;
    double nearest = std::numeric_limits<double>::max();
    for (std::size_t i = 0; i < t.nodes.size(); ++i)
    {
        const auto &n = t.nodes[i];
        if (!n.volume)
            continue;
        double low = -std::numeric_limits<double>::max(), high = std::numeric_limits<double>::max();
        bool miss = false;
        const double eye[] = {s.camera.eye.x, s.camera.eye.y, s.camera.eye.z}, dir[] = {ray.x, ray.y, ray.z},
                     lo[] = {n.minimum.x, n.minimum.y, n.minimum.z}, hi[] = {n.maximum.x, n.maximum.y, n.maximum.z};
        for (int a = 0; a < 3 && !miss; ++a)
        {
            if (std::abs(dir[a]) < 1e-12)
            {
                miss = eye[a] < lo[a] || eye[a] > hi[a];
                continue;
            }
            double t1 = (lo[a] - eye[a]) / dir[a], t2 = (hi[a] - eye[a]) / dir[a];
            if (t1 > t2)
                std::swap(t1, t2);
            low = std::max(low, t1);
            high = std::min(high, t2);
            miss = low > high;
        }
        if (!miss && low > 0 && low < nearest)
        {
            nearest = low;
            best = int(i);
        }
    }
    return best;
}
inline void mark(const State &s, const Node &n, ImDrawList *draw, ImVec2 origin, ImVec2 size, ImU32 color)
{
    if (n.volume)
        tk::draw_box(s.camera, {n.minimum, n.maximum}, draw, origin, size, color, kit::with_alpha(color, .15f));
    ImVec2 p;
    if (!project(s.camera, n.center, origin, size, p))
        return;
    draw->AddCircle(p, ImGui::GetFontSize() * .8f, color, 0, 2.5f);
    const auto label = caption(n);
    draw->AddText({p.x + ImGui::GetFontSize(), p.y - ImGui::GetFontSize() * .5f}, color, label.c_str());
}
inline bool viewport(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    auto &t = tools();
    const int frame = ImGui::GetFrameCount();
    const bool npc = npc_active(), trig = trigger_active();
    if ((!npc && !trig) || s.flying || s.authoring != AuthoringMode::None)
    {
        t.pick = Pick::None;
        t.drawing.active = false;
        return false;
    }
    refresh(s);
    const ObjectId sel = selected_entity(s);
    const ImU32 link_color = IM_COL32(255, 196, 80, 170), link_hot = IM_COL32(255, 232, 150, 255),
                accent = trig ? IM_COL32(110, 210, 255, 255) : IM_COL32(130, 230, 150, 255);
    for (const auto &[a, b] : t.edges)
    {
        const auto &from = t.nodes[a];
        const auto &to = t.nodes[b];
        if (guard_tools::draws(from.id, to.id))
            continue;
        ImVec2 p, q;
        if (!project(s.camera, from.center, origin, size, p) || !project(s.camera, to.center, origin, size, q))
            continue;
        const bool hot = from.id == sel || to.id == sel;
        const auto color = hot ? link_hot : link_color;
        draw->AddLine(p, q, color, hot ? 2.5f : 1.5f);
        const float dx = q.x - p.x, dy = q.y - p.y, length = std::sqrt(dx * dx + dy * dy);
        if (length < 16)
            continue;
        const float ux = dx / length, uy = dy / length, head = ImGui::GetFontSize() * .45f;
        const ImVec2 m{p.x + dx * .6f, p.y + dy * .6f};
        draw->AddTriangleFilled({m.x + ux * head, m.y + uy * head},
                                {m.x - ux * head - uy * head * .6f, m.y - uy * head + ux * head * .6f},
                                {m.x - ux * head + uy * head * .6f, m.y - uy * head - ux * head * .6f}, color);
    }
    const bool escape = !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (escape && t.pick != Pick::None)
    {
        t.pick = Pick::None;
        s.status.clear();
        t.owned_frame = frame;
        return true;
    }
    if (escape && npc && !t.npc_armed.empty())
    {
        t.npc_armed.clear();
        t.owned_frame = frame;
        return true;
    }
    bool hot = false;
    if (trig && sel)
    {
        if (t.box_revision != s.editor.revision() || t.box_selected != sel)
        {
            t.box_revision = s.editor.revision();
            t.box_selected = sel;
            std::string error;
            ObjectId owner{};
            t.box_ok = read_placed_trigger(s.editor.document(), sel, t.box_draft, owner, error) && owner == sel;
            if (t.box_ok)
                t.box_live = {t.box_draft.minimum, t.box_draft.maximum};
        }
        if (t.box_ok &&
            tk::box_handles(s.camera, t.box_live, ray, hovered, s.grid, draw, origin, size, accent, t.handles, &hot))
        {
            auto draft = t.box_draft;
            draft.minimum = t.box_live.minimum;
            draft.maximum = t.box_live.maximum;
            std::string error;
            if (update_placed_trigger(s.editor, sel, s.editor.revision(), draft, error))
                changed(s);
            else
            {
                if (!error.empty())
                    s.status = error;
                t.box_live = {t.box_draft.minimum, t.box_draft.maximum};
            }
        }
        else if (!t.box_ok)
            if (const auto *n = node(sel); n && n->volume)
                tk::draw_box(s.camera, {n->minimum, n->maximum}, draw, origin, size, accent,
                             kit::with_alpha(accent, .12f));
    }
    if (npc && sel)
    {
        if (const auto *n = node(sel))
        {
            auto &radii = const_cast<std::vector<RadiusKey> &>(radius_keys(s, sel));
            for (std::size_t i = 0; i < radii.size(); ++i)
            {
                if (radii[i].value <= 0)
                    continue;
                bool ring_hot = false;
                if (tk::radius_handle(s.camera, n->center, {0, 0, 1}, radii[i].value, ray, hovered && !hot, s.grid,
                                      draw, origin, size, accent, t.rings[i], &ring_hot))
                    set_key(s, sel, radii[i].name, number_text(radii[i].value));
                hot |= ring_hot;
            }
        }
    }
    if (t.drawing.active)
    {
        if (tk::box_draw(s.camera, ray, false, {}, t.trigger_height, s.grid, draw, origin, size, accent, t.drawing,
                         true))
        {
            TriggerDraft d;
            std::string error;
            set_trigger_draft_class(d, t.trigger_armed, error);
            if (t.trigger_settings.property("classname") == t.trigger_armed)
            {
                d.properties.clear(); // the settings began as the start values, so a key taken out stays out
                for (const auto &[key, value] : t.trigger_settings.properties)
                    if (key != "classname")
                        d.properties[key] = value;
            }
            d.minimum = t.drawing.bounds.minimum;
            d.maximum = t.drawing.bounds.maximum;
            rb_triggers::fit_shape(d.classname, d.minimum, d.maximum);
            ObjectId id{};
            if (error.empty() && place_trigger_draft(s.editor, d, id, error))
            {
                select(s, id);
                changed(s);
            }
            else if (!error.empty())
                s.status = error;
        }
        else if (!t.drawing.active && t.drawing.clicked && t.drawing_selects)
            select(s, t.drawing_selects);
        if (!t.drawing.active)
            t.drawing_selects = {};
        t.owned_frame = frame;
        return true;
    }
    if (hot)
    {
        t.owned_frame = frame;
        return true;
    }
    if (!hovered)
        return false;
    const bool click = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    const int hit = pick_node(s, ray, origin, size);
    if (t.pick != Pick::None)
    {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (hit >= 0 && t.nodes[hit].id != t.pick_source)
            mark(s, t.nodes[hit], draw, origin, size, link_hot);
        if (click)
        {
            if (hit >= 0 && t.nodes[hit].id != t.pick_source)
            {
                const auto target = t.nodes[hit].id;
                if (t.pick == Pick::Link)
                    link(s, t.pick_source, target);
                else
                    connect(s, t.pick_source, target, t.pick_new, t.pick_output);
            }
            t.pick = Pick::None;
            if (s.status.starts_with("Click the entity"))
                s.status.clear();
            t.owned_frame = frame;
        }
        return true;
    }
    const bool armed = npc ? !t.npc_armed.empty() : !t.trigger_armed.empty() && trigger_placeable(t.trigger_armed);
    if (!armed)
        return false;
    // NPC placement: a click on an existing entity selects it.
    if (hit >= 0 && !trig)
    {
        mark(s, t.nodes[hit], draw, origin, size, accent);
        if (click)
        {
            select(s, t.nodes[hit].id);
            t.owned_frame = frame;
        }
        return true;
    }
    auto surface = pick_surface(s.geometry(), s.camera.eye, ray, s.camera.forward());
    Vec3 at = surface.position, normal = surface.normal;
    if (!surface.id)
    {
        normal = {0, 0, 1};
        if (!work_plane_point(s, ray, 0, at))
            return hit >= 0;
    }
    if (dot(normal, ray) > 0)
        normal = normal * -1;
    // Triggers: a drag draws a new volume from anywhere, over or inside existing volumes and entities too; a plain
    // click on an existing entity selects it, a plain click elsewhere places the previewed box.
    CompileBounds shown{};
    if (trig)
    {
        const auto &d = s.trigger_designer.draft;
        shown = rest_box(at, normal, {d.maximum.x - d.minimum.x, d.maximum.y - d.minimum.y, t.trigger_height});
        if (hit >= 0)
            mark(s, t.nodes[hit], draw, origin, size, accent);
        else
            box_hologram(s, shown.minimum, shown.maximum, accent, draw, origin, size);
    }
    else
        entity_hologram(s, t.npc_armed, at, draw, origin, size);
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (!click)
        return true;
    t.owned_frame = frame;
    if (trig)
    {
        t.drawing_selects = hit >= 0 ? t.nodes[hit].id : ObjectId{};
        tk::box_draw(s.camera, ray, true, at, t.trigger_height, s.grid, draw, origin, size, accent, t.drawing,
                     normal.z > -.5, hit >= 0 ? nullptr : &shown);
        return true;
    }
    const auto forward = s.camera.forward();
    const double yaw = std::atan2(forward.y, forward.x) * 57.29577951308232;
    const auto classname = t.npc_armed;
    const bool graph = t.npc_graph;
    ObjectId placed{};
    if (edit(s, [&](Document &d) {
            if (d.entities.empty() || d.next_id > max_object_id)
                return false;
            Entity e;
            e.id = placed = d.next_id++;
            e.set_property("classname", classname);
            e.set_property("origin", number_text(at.x) + " " + number_text(at.y) + " " + number_text(at.z));
            e.set_property("angles", "0 " + number_text(std::round(yaw)) + " 0");
            if (t.npc_settings.property("classname") == classname)
                for (const auto &[key, value] : t.npc_settings.properties)
                    e.set_property(key, value);
            d.entities.push_back(std::move(e));
            return true;
        }))
    {
        select(s, placed);
        if (graph)
            set_map_compile_ai_graph_enabled(true);
    }
    return true;
}
} // namespace gameplay_tools
// Paths tool (map_mover_editor.inl).
namespace path_tools
{
inline constexpr int page = 9; // State::authoring_page
void panel(State &s, bool can_edit);
bool viewport(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size);
bool escape_busy(); // Esc belongs to this tool now
} // namespace path_tools

void update_material_names(State &s);
void view_panel(State &s, ID3D11Device *device);
Entity model_entity(State &s, std::string_view model, Vec3 position, bool sky);
void place_models(State &s, std::vector<Entity> entities);
bool place_model_batch(State &s, std::string_view model, std::span<const Vec3> positions);
// Type selector (every class that takes a model) and the Models pane's type, dimensions and model settings
// (map_editor_prop_entities.inl).
void model_placement_control(State &s);
void model_browser_settings(State &s, ID3D11Device *device);
void model_browser_list(State &s, ID3D11Device *device);
void use_browser_asset(State &s, const MapAssetSelection &asset, const PickResult *target = nullptr);
bool position_trigger_preview(State &s);
void right_column(State &s, ID3D11Device *device);
void draw_editor_authoring_windows(State &, bool);
using PropPackages = std::shared_ptr<const std::vector<Package>>;

using PropEdit = std::pair<std::string, std::string>;
std::string model_place_class(const State &s);
std::vector<std::string> model_place_classes();
void model_placement_control(State &s);
const char *tool_title(const State &s);
void tool_body(State &s, ID3D11Device *device);
void tools_panel(State &s, ID3D11Device *device);
void annotation_panel(State &s);
bool delete_selection_available(const State &s);
// Stores where the camera of the open project is, before another map replaces it or RUT closes (map_view_memory.hpp).
void remember_open_view();
void delete_selection(State &s);
// Several objects and notes at once (map_editor_multi_select.inl).
bool select_additive();
void select_everything(State &s);
std::vector<std::uint64_t> selected_notes(const State &s);
// A gizmo handle was clicked: it waits for a typed value (map_editor_typed_transform.inl). axis -1: all axes.
void arm_handle(State &s, ModalOp op, int axis);
void select_line(State &s, ObjectId clicked, bool add);
bool select_list_range(State &s, std::span<const ObjectId> shown, ObjectId clicked, bool add);
void properties_panel(State &s, ID3D11Device *device);
#include "map_editor_brush_resize.inl" // resize the selection: face handles, Width/Depth/Height, adjust box

void draw_asset_shelf(State &s, ID3D11Device *);
void place_drag_update(State &s, bool over_viewport);
void draw_document_references(State &s);
void draw_content_panel(State &s, ID3D11Device *device);
float segment_distance(ImVec2 p, ImVec2 a, ImVec2 b);
void authoring_ring(const Camera &camera, Vec3 center, Vec3 normal, double radius, ImDrawList *draw, ImVec2 origin,
                    ImVec2 size, ImU32 color);
void finish_authoring_stroke(State &s);
void authoring_viewport(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size);
bool terrain_radius_shortcut(State &s);
void update_sculpt_stroke(State &s, bool hovered, const PickResult &target);
void draw_trigger_draft_preview(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size);
bool trigger_draft_handles(State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size, bool hovered);
bool begin_marquee(State &s, ImVec2 mouse, ImVec2 origin, ImVec2 size, bool add, bool);
void marquee_viewport(State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size);
void toggle_move_selection(State &s, ObjectId id);
bool move_selected(const State &s, ObjectId id);
void clear_direct_move(State &s);
Vec3 solid_drag(State &s, Vec3 candidate, std::span<const Vec3> allowed);
void prepare_move_snap(State &s);
MoveSnapOptions drag_snap_options(const State &s);
bool snap_drag(State &s, Vec3 desired, const MoveSnapOptions &o, Vec3 &result, std::string &error);
bool begin_direct_move(State &s, const PickResult &hit, ImVec2 mouse, ImVec2 origin = {}, ImVec2 size = {});
bool move_ray_plane(Vec3 eye, Vec3 ray, Vec3 anchor, Vec3 normal, Vec3 &point);
void direct_move_viewport(State &s, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size);
void draw_selection_outline(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size);
// The snap/outline bounds of one object through the geometry id index (no scan); null when it has none.
const MoveSnapBounds *geometry_object_bounds(const Geometry &g, ObjectId id);
bool prepare_projected_sky(State &s, bool &upload, std::string &error);
bool auto_sky_member(const PropInstance &prop, Vec3 o);
AutoSkyResult compute_auto_sky(const Document &document, const Geometry &g);
bool prepare_auto_sky(State &s);
void draw_lighting_guides(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size);
void draw_cover_candidate_guides(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size);
void draw_ai_graph_overlay(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size);
void adopt_group_edit(State &s);
void finish_material_stroke(State &s);
void material_paint_panel(State &s);
void draw_editor_authoring_windows(State &s, bool embedded);// Background loading summary and the loading screen (WP11 owns). Moved verbatim from map_editor.cpp (WP0); included at
// the original spot inside its namespace. Background map loading summary (async build, streamed prop appends, model
// decode, sky/native uploads, texture streaming) for the viewport overlay and the status bar. O(1) reads plus
// short-lock counters: no scans, no long locks.
struct LoadStage
{
    const char *name;
    std::string text;
    std::uint64_t signature{}; // changes whenever the stage makes progress
    float progress = -1;       // done / total; negative while the total is unknown
    std::size_t left{};
};
struct BackgroundLoading
{
    bool active = false;
    bool streaming = false; // only residency work of a drawn scene, which recurs with camera moves
    bool edit = false;      // the first stage is a viewport update, which every edit causes
    float progress = -1;
    std::string text;
    std::vector<LoadStage> stages; // all unfinished work, first the one shown
};
BackgroundLoading background_loading(const State &s);
// Full-viewport loading screen: shown from map open until everything is warmed up (the condition of the headless
// "preview: settled"), then fades out. The scene keeps rendering underneath so shaders and texture streaming warm.
// The map's own <map>_loadscreen.rpak image (newest patch) is decoded on a worker and drawn aspect-filled behind the
// progress UI, with the game's loading spinner. A map without one gets a plain backdrop and RUT's progress ring.
struct LoadingScreenImage
{
    std::atomic<bool> done{false};
    bool own = false; // read after done
    Bytes dds;
};
// Apex loading icon: the engine's level-load spinner (materials/vgui/spinner.vtf in the frontend VPK, drawn by r5apex
// as "__spinner"): an animated RGBA VTF whose frames build the Apex bars emblem in, hold it and wipe it out. The
// worker stacks the frames into one vertical-strip DDS; the draw picks the frame by time.
struct LoadingIconJob
{
    std::atomic<bool> done{false};
    Bytes dds;
    unsigned frames = 0, width = 0, height = 0;
};
struct LoadingScreen
{
    bool armed = false;
    std::shared_ptr<const void> requested; // package snapshot the asset worker last searched
    std::string title;
    std::filesystem::path source; // the map file or VPK being opened
    double fade_start = -1, started = -1;
    unsigned quiet_frames = 0;  // drawn frames in a row without any pending stage
    bool reported = false;
    std::string stage;          // stage on screen, and the most items it had left
    std::size_t stage_most = 0;
    float shown = 0;
    bool searched = false, looked_up = false; // the map's own loading screen: search started, search answered
    bool own = false;                         // the map has one, or is one of the game's maps
    std::shared_ptr<LoadingScreenImage> job;
    GpuTexture image;
    std::shared_ptr<LoadingIconJob> icon_job;
    GpuTexture spinner;
    unsigned spinner_frames = 0, spinner_width = 0, spinner_height = 0;
    rb_jobs::Watch watch; // stall detection over the pending stages (see rb_job_watch.hpp)
    std::string stalled;  // stage that stopped progressing while the process went quiet; empty while all progress
    bool dismissed = false; // the user continued past the screen; background work keeps running (status bar)
    bool blocks_input() const { return armed && fade_start < 0; }
};
inline LoadingScreen loading_screen;
inline std::uint64_t loading_screen_generation = 0; // Editor::load_generation() the screen was last shown for
// The loading screen's asset worker (icon + loadscreen image). Owned, never detached: a new map, a document replace
// and shutdown cancel it and join it, so no worker outlives the session it was started for.
struct LoadingWorker
{
    rsr::map::Worker thread;
    std::shared_ptr<std::atomic<bool>> cancel;
    void stop()
    {
        if (cancel)
            cancel->store(true);
        if (thread.joinable())
            thread.join();
        thread = rsr::map::Worker{};
        cancel.reset();
    }
    ~LoadingWorker() { stop(); }
};
inline LoadingWorker loading_worker;
inline bool ui_create_trace_seen_load = false;
void arm_loading_screen(const State &s, std::string title, std::filesystem::path source);
void draw_loading_screen(const State &s, ID3D11Device *device);
void set_element_mode(State &s, ElementMode mode);
void toggle_overlays(State &s);
std::vector<std::uint32_t> mesh_face(EditOps &e, const TerrainMesh &m, std::uint32_t seed);
const EditOps::ClipPreview &clip_preview(State &s);
void terrain_tool_hint(State &s);
void terrain_tool_tiles(State &s);
void draw_menu_status(State &s, ImVec2 p, float width);
void annotation_panel(State &s);
bool delete_selection_available(const State &s);
void delete_selection(State &s);
void viewport(State &s, ID3D11Device *device);
void command_palette_frame(State &s);
void draw_layout_menu(State &s);
void draw_layout_bar(State &s);
void draw_document_references(State &s);
void draw_dock_workspace(State &s, ID3D11Device *device, float height);
} // namespace map_editor_detail
using namespace map_editor_detail;

bool map_editor_load_path(const std::filesystem::path &path, std::string &error);
unsigned map_editor_settle_frames();
} // namespace rsr

namespace ui_create_trace
{

bool after_load();
} // namespace ui_create_trace

namespace rsr
{

const std::string &map_viewport_shader_source();
} // namespace rsr
