#include "map_editor_internal.hpp"
#include <backends/imgui_impl_dx11.h>
#include <intrin.h>
#include <dxgi1_3.h>

namespace rsr
{

namespace map_editor_detail
{

void update_viewport_buffer_bytes(ID3D11Device *device)
{
    static ID3D11Device *known = nullptr;
    if (!device || device == known)
        return;
    known = device;
    constexpr std::uint64_t mb = 1024 * 1024;
    std::uint64_t bytes = std::uint64_t(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM) * mb;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter)) &&
        SUCCEEDED(adapter->GetDesc(&desc)))
        bytes = std::max<std::uint64_t>(
            bytes, std::min<std::uint64_t>(std::uint64_t(double(desc.DedicatedVideoMemory) *
                                                         D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_B_TERM),
                                           std::uint64_t(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_C_TERM) * mb));
    viewport_buffer_bytes = std::min<std::uint64_t>(bytes, std::numeric_limits<UINT>::max());
} // cbuffer Lighting array size, shared with the shader source
// RAM one editor cache (terrain LOD plans, geometry undo deltas) may retain: 1/8 of the
// physical memory available now, the same share as the scene geometry history.
std::size_t editor_cache_budget()
{
    return std::size_t(
        (std::min<std::uint64_t>)(rsr::available_physical_memory() / 8, (std::numeric_limits<std::size_t>::max)()));
}
const GameInstallLayout &game_install_layout()
{
    static const GameInstallLayout layout = [] {
        GameInstallLayout l;
        if (const auto *v = rb_profile::member(rb_profile_json("install-roles.json"), "layout"))
        {
            l.rpak_directories = rb_profile::strings(rb_profile::member(v, "rpakDirectories"));
            l.rpak_extensions = rb_profile::strings(rb_profile::member(v, "rpakExtensions"));
            l.shared_rpaks = rb_profile::strings(rb_profile::member(v, "sharedRpaks"));
            l.frontend_vpks = rb_profile::strings(rb_profile::member(v, "frontendVpks"));
            l.loading_spinners = rb_profile::strings(rb_profile::member(v, "loadingSpinners"));
        }
        return l;
    }();
    return layout;
}
// Clips segment a-b (view depths za, zb) to just in front of the camera near plane (1% epsilon); false when wholly
// behind it.
bool clip_to_near(Vec3 &a, Vec3 &b, double za, double zb, double near_plane)
{
    const double keep = near_plane * 1.01, place = near_plane * 1.011;
    if (za < keep && zb < keep)
        return false;
    if (za < keep)
        a = a + (b - a) * ((place - za) / (zb - za));
    else if (zb < keep)
        b = b + (a - b) * ((place - zb) / (za - zb));
    return true;
}
const StaticPropFadeProfile &static_prop_fade_profile()
{
    static const StaticPropFadeProfile profile = [] {
        StaticPropFadeProfile p;
        namespace P = rb_profile;
        const auto *v = P::member(rb_profile_json("formats/rbsp47.json"), "static_prop_fade");
        if (!v)
            return p;
        p.present = true;
        p.no_forced_fade_flag = std::uint32_t(P::real(*v, "noForcedFadeFlag", 0));
        p.no_fade_distance = P::real(*v, "noFadeDistance", 0);
        p.default_min = P::real(*v, "defaultMin", 0);
        p.default_scale = P::real(*v, "defaultScale", 0);
        p.floor = P::real(*v, "floor", 0);
        p.no_fade_gather_scalar = P::real(*v, "noFadeGatherScalar", 1);
        return p;
    }();
    return profile;
}
void apply_placement_keys(Entity &e)
{
    for (const auto &[k, v] : rb_class_placement_keys_s3(e.property("classname")))
        e.set_property(std::string(k), std::string(v));
} // mesh_face: face_index is the mesh triangle index
// The base material the viewport draws a terrain triangle with: a layered mesh draws every triangle with its first
// layer (later layers blend over it), otherwise the triangle's own material slot; empty when the slot is out of range.
const std::string &terrain_draw_material(const TerrainMesh &terrain, std::size_t material_slot)
{
    static const std::string none;
    if (!terrain.material_layers.empty())
        return terrain.material_layers.front();
    return material_slot < terrain.materials.size() ? terrain.materials[material_slot] : none;
}
// The material that shows most on a terrain triangle.
const std::string &terrain_triangle_material(const TerrainMesh &terrain, const TerrainTriangle &triangle)
{
    if (!terrain.material_layers.empty())
        return terrain.material_layers[terrain_triangle_layers(terrain, triangle).strongest];
    return terrain_draw_material(terrain, triangle.material);
}
// Object-to-world rows that mirror (negative determinant) reverse the screen winding of every triangle, so those
// instances draw in their own group with the front-face convention flipped (cull and pack scatter, draw_props, sun
// casters).
inline bool mirrored_rows(const std::array<float, 12> &r)
{
    const double a = r[0], b = r[1], c = r[2], d = r[4], e = r[5], f = r[6], g = r[8], h = r[9], i = r[10];
    return a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g) < 0;
}
// Imported baked lightmap atlas ("RLM1" header + RGBA8 pixels), cached per device and path.
// RSR_NAN_VIEW=1 paints non-finite scene colour magenta; =2 also paints exact-black scene colour cyan (debug only).
static float nan_view_mode()
{
    static const float mode = [] {
        const char *v = rsr::env_setting("RSR_NAN_VIEW");
        return v && *v && *v != '0' ? (*v == '2' ? 2.f : 1.f) : 0.f;
    }();
    return mode;
}
// Loaded lightmaps of the open document (released with it: Canvas::release_document_resources).
// srgb: the game samples plane 0 of lump 0x62 (colour, alpha = intensity byte) through an sRGB view and plane 1
// (sky direction, sun visibility) through a linear one.
static std::map<std::pair<std::string, bool>, ComPtr<ID3D11ShaderResourceView>> imported_lightmaps;
static ID3D11ShaderResourceView *imported_lightmap(ID3D11DeviceContext *context, const std::string &path, bool srgb)
{
    auto &cache = imported_lightmaps;
    static ID3D11Device *cached_device = nullptr;
    if (path.empty() || !context)
        return nullptr;
    ComPtr<ID3D11Device> device;
    context->GetDevice(&device);
    if (device.Get() != cached_device)
    {
        cache.clear();
        cached_device = device.Get();
    }
    const std::pair<std::string, bool> key{path, srgb};
    if (const auto hit = cache.find(key); hit != cache.end())
        return hit->second.Get();
    auto &cached = cache[key];
    std::ifstream in(std::filesystem::path(path), std::ios::binary);
    std::uint32_t head[4]{};
    if (!in.read(reinterpret_cast<char *>(head), sizeof head) || head[0] != 0x314d4c52u || !head[1] || !head[2] ||
        head[1] > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || head[2] > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)
        return nullptr; /* feature level 11 2D texture maximum */
    std::vector<std::uint8_t> pixels(std::size_t(head[1]) * head[2] * 4);
    if (!in.read(reinterpret_cast<char *>(pixels.data()), std::streamsize(pixels.size())))
        return nullptr;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = head[1];
    desc.Height = head[2];
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{pixels.data(), head[1] * 4, 0};
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(device->CreateTexture2D(&desc, &data, &texture)) ||
        FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &cached)))
        cached.Reset();
    return cached.Get();
}
// Streamed appends (props [grid.count,n) added after the grid was built): bins only the new props into the existing
// cell layout (out-of-extent props clamp to edge cells, whose bounds grow) and rebuilds the CSR arrays, O(n) copies
// instead of a full re-bin of every prop sphere (25-70 ms on the UI thread per append on large maps).
// Returns the cells that received props (sorted, unique).
inline std::vector<std::uint32_t> extend_prop_grid(const std::vector<PropInstance> &props, PropGridData &g,
                                                   std::vector<std::uint32_t> &items, std::vector<std::uint32_t> &start,
                                                   std::vector<std::array<float, 6>> &bounds)
{
    const std::size_t n = props.size(), old = g.count, cells = std::size_t(g.nx) * g.ny;
    if (n <= old || start.size() != cells + 1 || bounds.size() != cells)
        return {};
    std::vector<std::uint32_t> where(n - old), added(cells + 1, 0);
    for (std::size_t i = old; i < n; ++i)
    {
        const auto &prop = props[i];
        const auto x = std::uint32_t(std::clamp((double(prop.sphere[0]) - g.lx) * g.sx, 0., double(g.nx - 1))),
                   y = std::uint32_t(std::clamp((double(prop.sphere[1]) - g.ly) * g.sy, 0., double(g.ny - 1)));
        const auto c = y * g.nx + x;
        where[i - old] = c;
        ++added[c + 1];
        auto &b = bounds[c];
        const float r = prop.sphere[3];
        for (int k = 0; k < 3; ++k)
        {
            b[k] = std::min(b[k], prop.sphere[k] - r);
            b[k + 3] = std::max(b[k + 3], prop.sphere[k] + r);
        }
    }
    std::vector<std::uint32_t> next_start(cells + 1, 0), next_items(n);
    for (std::size_t c = 0; c < cells; ++c)
        next_start[c + 1] = next_start[c] + (start[c + 1] - start[c]) + added[c + 1];
    std::vector<std::uint32_t> cursor(cells);
    for (std::size_t c = 0; c < cells; ++c)
    {
        std::copy(items.begin() + start[c], items.begin() + start[c + 1], next_items.begin() + next_start[c]);
        cursor[c] = next_start[c] + (start[c + 1] - start[c]);
    }
    for (std::size_t i = old; i < n; ++i)
        next_items[cursor[where[i - old]]++] = std::uint32_t(i);
    items = std::move(next_items);
    start = std::move(next_start);
    g.count = n;
    std::sort(where.begin(), where.end());
    where.erase(std::unique(where.begin(), where.end()), where.end());
    return where;
} // build() may run on a worker

// Per-prop CBufModelInstance record from Apex baked light probes (record 0 = default lighting).
// Baked per-prop probe (lump 0x66 by sprp row) when the prop has a lighting origin (the probe was
// sampled at that absolute point) or still sits within 1 unit of its baked sprp origin; otherwise
// (moved/new prop) the nearest world probe through the probe tree at the prop origin.
// Leading whitespace-separated numbers (std::from_chars, no locale); trailing text is ignored like a stream extraction.
bool parse_leading_numbers(std::string_view text, double *out, unsigned count)
{
    const char *at = text.data();
    const char *end = at + text.size();
    for (unsigned i = 0; i < count; ++i)
    {
        while (at < end && (*at == ' ' || *at == '\t'))
            ++at;
        if (at < end && *at == '+')
            ++at;
        if (at == end)
            return false;
        const auto r = std::from_chars(at, end, out[i]);
        if (r.ec != std::errc{} || (r.ptr < end && *r.ptr != ' ' && *r.ptr != '\t' && i + 1 < count))
            return false;
        at = r.ptr;
    }
    return true;
}
// Pure part (thread-safe): the probe record and its lighting-class key; false = default lighting (record 0).
bool prop_probe_compute(const Geometry &g, const Entity &entity, Vec3 origin, const PropInstance &prop,
                        map::ModelInstanceGpu &r, std::uint64_t &key)
{
    prop.screen = entity.property("_resource_prop_kind") == "rui_screen";
    if (!g.probes || g.probes->probes.empty() || g.prop_lighting.empty())
        return false;
    const auto &P = *g.probes;
    auto integer = [](const std::string &t, long long fallback) {
        if (t.empty())
            return fallback;
        char *end = nullptr;
        const auto v = std::strtoll(t.c_str(), &end, 10);
        return end && !*end ? v : fallback;
    };
    auto value = [&](std::string_view key) -> const std::string & {
        static const std::string none;
        for (const auto &p : entity.properties)
            if (p.first == key)
                return p.second;
        return none;
    };
    long long probe = -1, cubemap = integer(value("_resource_source_sprp_envcubemap"), -1);
    // A stored row (lump 0x66) past the probe table: the game gives that prop the "no probe" values, SH rows
    // (0,0,0,1) and everything else 0.
    bool no_probe = false;
    if (const auto baked = integer(value("_resource_source_sprp_lightprobe"), -1); baked >= 0)
    {
        bool keep = !value("lightingorigin_position").empty();
        // %2x per byte, as sscanf would read it (one or two hex digits; a single digit ends at a non-hex character).
        auto hex_byte = [](const char *t, unsigned &byte) {
            auto digit = [](char c) -> int {
                return c >= '0' && c <= '9'   ? c - '0'
                       : c >= 'a' && c <= 'f' ? c - 'a' + 10
                       : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                              : -1;
            };
            const int hi = digit(t[0]);
            if (hi < 0)
                return false;
            const int lo = digit(t[1]);
            byte = lo < 0 ? unsigned(hi) : unsigned(hi * 16 + lo);
            return true;
        };
        if (!keep)
        {
            const auto &row = value("_resource_source_sprp_row");
            if (row.size() >= 24)
            {
                float at[3];
                bool ok = true;
                for (unsigned k = 0; k < 3 && ok; ++k)
                {
                    std::uint32_t bits = 0;
                    for (unsigned b = 0; b < 4; ++b)
                    {
                        unsigned byte = 0;
                        ok &= hex_byte(row.c_str() + k * 8 + b * 2, byte);
                        bits |= std::uint32_t(byte) << (8 * b);
                    }
                    at[k] = std::bit_cast<float>(bits);
                }
                keep = ok && std::abs(at[0] - origin.x) <= 1 && std::abs(at[1] - origin.y) <= 1 &&
                       std::abs(at[2] - origin.z) <= 1;
            }
        }
        if (std::size_t(baked) >= P.probes.size())
            no_probe = keep;
        else
        {
            // Records baked entirely dark (zero SH, sky and sun: probe sampled inside the mesh) fall back to the
            // world tree.
            const auto &q = P.probes[std::size_t(baked)];
            bool dark = true;
            for (const auto &row : q.sh)
                for (auto v : row)
                    dark &= v == 0;
            for (auto v : q.sky)
                dark &= v == 0;
            if (keep && !dark)
                probe = baked;
            if (keep && dark && rsr::env_setting("RSR_PROBE_DEBUG"))
                std::fprintf(stderr, "[probe] dark baked record %lld for %s -> world tree\n", baked,
                             value("model").c_str());
        }
    }
    const float at[3] = {float(origin.x), float(origin.y), float(origin.z)};
    if (no_probe)
    {
        if (cubemap < 0)
        {
            const int ref = map::apex_lightprobe_lookup(P, at);
            cubemap = ref < 0 ? 0 : P.refs[ref].cubemap;
        }
    }
    else if (probe < 0)
    {
        const int ref = map::apex_lightprobe_lookup(P, at);
        if (ref < 0)
            return false;
        probe = P.refs[ref].probe;
        cubemap = P.refs[ref].cubemap;
    }

    else if (cubemap < 0)
    {
        const int ref = map::apex_lightprobe_lookup(P, at);
        cubemap = ref < 0 ? 0 : P.refs[ref].cubemap;
    }
    r = {};
    std::copy(prop.rows.begin(), prop.rows.end(), r.rows);
    std::copy(prop.rows.begin(), prop.rows.end(), r.prev);
    r.diffuse_modulation[0] = r.diffuse_modulation[1] = r.diffuse_modulation[2] = r.diffuse_modulation[3] = 1;
    if (const auto &color = value("rendercolor"); !color.empty())
    {
        double c[3];
        bool parsed = parse_leading_numbers(color, c, 3);
        if (!parsed)
        {
            std::istringstream in(color);
            in.imbue(std::locale::classic());
            parsed = bool(in >> c[0] >> c[1] >> c[2]);
        }
        if (parsed)
            for (unsigned k = 0; k < 3; ++k)
                r.diffuse_modulation[k] = float(std::clamp(c[k], 0., 255.) / 255.);
    }
    if (const auto a = integer(value("renderamt"), 255); a >= 0 && a <= 255)
        r.diffuse_modulation[3] = float(a) / 255.f;
    r.foliage_cubemap = std::uint32_t(std::max<long long>(cubemap, 0)) & 0xffffu;
    r.lightmap_id = -1;
    if (no_probe)
        for (auto &row : r.sh)
            row[3] = 1;
    else
        map::apex_probe_lighting(P.probes[std::size_t(probe)], r);

    // Legacy import metadata. This quantized key must never select the record for a draw.
    {
        const auto &sh = r.sh;
        const float up[3] = {std::max(0.f, sh[0][2] + sh[0][3]), std::max(0.f, sh[1][2] + sh[1][3]),
                             std::max(0.f, sh[2][2] + sh[2][3])};
        const float lum = .2126f * up[0] + .7152f * up[1] + .0722f * up[2];
        auto bin = [](float v, float lo, float hi, int n) {
            return std::uint64_t(std::clamp(int((v - lo) / (hi - lo) * float(n)), 0, n - 1));
        };
        const float sky = std::sqrt(r.sky_dir[0] * r.sky_dir[0] + r.sky_dir[1] * r.sky_dir[1] +
                                    r.sky_dir[2] * r.sky_dir[2]),
                    sun = std::bit_cast<float>(r.packed_sun);
        key = bin(std::log2(std::max(lum, 1e-4f)), -10.f, 4.f, 28);
        key = key * 6 + bin(sky, 0, 1.0001f, 6);
        key = key * 3 + bin(sun, 0, 1.0001f, 3);
        key = key * 8 + bin(r.sky_dir[2] / std::max(sky, 1e-4f), -1, 1.0001f, 8);
        key = key * 6 + bin(up[0] / std::max(up[1], 1e-6f), .5f, 1.7f, 6);
        key = key * 6 + bin(up[2] / std::max(up[1], 1e-6f), .5f, 1.7f, 6);
        for (const float c : r.diffuse_modulation)
            key = key * 256 + std::uint64_t(std::lround(std::clamp(c, 0.f, 1.f) * 255));
    }
    return true;
}
// Serial part: appends the record and assigns its lighting class (first record in build order represents the class).
std::uint32_t prop_probe_register(Geometry &g, const map::ModelInstanceGpu &r, std::uint64_t key, std::uint32_t order)
{
    const auto index = std::uint32_t(g.prop_lighting.size());
    g.prop_lighting.push_back(r);
    {
        const auto [it, fresh] = g.prop_lighting_group_index.emplace(key, std::uint32_t(g.prop_lighting_rep.size()));
        if (fresh)
        {
            g.prop_lighting_rep.push_back(index);
            g.prop_lighting_rep_order.push_back(order);
        }
        else if (order < g.prop_lighting_rep_order[it->second])
        {
            g.prop_lighting_rep[it->second] = index;
            g.prop_lighting_rep_order[it->second] = order;
        }
        g.prop_lighting_group.resize(g.prop_lighting.size(), 0);
        g.prop_lighting_group[index] = it->second;
    }
    return index;
}
std::uint32_t prop_probe_record(Geometry &g, const Entity &entity, Vec3 origin, const PropInstance &prop,
                                std::uint32_t order)
{
    map::ModelInstanceGpu r;
    std::uint64_t key = 0;
    return prop_probe_compute(g, entity, origin, prop, r, key) ? prop_probe_register(g, r, key, order) : 0;
}
// Editor preview draws one LOD per model: the lowest bodymodel-0 LOD present.
unsigned prop_preview_lod(const ModelPreview &model)
{
    unsigned lod = UINT_MAX;
    for (const auto &mesh : model.submeshes)
        if (mesh.bodymodel == 0)
            lod = std::min(lod, unsigned(mesh.lod));
    return lod;
}
std::array<Vec3, 8> prop_corners(const PropInstance &p)
{
    std::array<Vec3, 8> out;
    for (unsigned i = 0; i < 8; ++i)
    {
        const double x = i & 1 ? p.local_high[0] : p.local_low[0], y = i & 2 ? p.local_high[1] : p.local_low[1],
                     z = i & 4 ? p.local_high[2] : p.local_low[2];
        const auto &r = p.rows;
        out[i] = {r[0] * x + r[1] * y + r[2] * z + r[3], r[4] * x + r[5] * y + r[6] * z + r[7],
                  r[8] * x + r[9] * y + r[10] * z + r[11]};
    }
    return out;
}
#include "map_environment_sky.inl"

void check(HRESULT hr, const char *operation)
{
    if (FAILED(hr))
        throw std::runtime_error(std::string(operation) + " (" + std::to_string(unsigned(hr)) + ")");
}
// Immutable prop model GPU buffers shared by every canvas on one device (main and auto-sky canvases):
// keyed by (device, source model); the buffers hold the source alive, so a live weak entry proves the
// key pointer still names that model. Freed when no canvas entry references them.
struct SharedPropBuffers
{
    std::shared_ptr<const ModelPreview> source;
    ComPtr<ID3D11Buffer> vertices, indices, tangents;
};
inline std::mutex shared_prop_mutex;
inline std::map<std::pair<ID3D11Device *, const ModelPreview *>, std::weak_ptr<SharedPropBuffers>> shared_prop_cache;
inline std::size_t shared_prop_prune = 1024;
bool reuse_shared_prop_buffers(ID3D11Device *device, const std::shared_ptr<const ModelPreview> &model,
                                      bool need_tangents, ComPtr<ID3D11Buffer> &vertices, ComPtr<ID3D11Buffer> &indices,
                                      ComPtr<ID3D11Buffer> &tangents, std::shared_ptr<const void> &holder)
{
    std::lock_guard lock(shared_prop_mutex);
    const auto found = shared_prop_cache.find({device, model.get()});
    if (found == shared_prop_cache.end())
        return false;
    auto shared = found->second.lock();
    if (!shared || shared->source != model || (need_tangents && !shared->tangents))
        return false;
    vertices = shared->vertices;
    indices = shared->indices;
    tangents = shared->tangents;
    holder = std::move(shared);
    return true;
}
void publish_shared_prop_buffers(ID3D11Device *device, const std::shared_ptr<const ModelPreview> &model,
                                        const ComPtr<ID3D11Buffer> &vertices, const ComPtr<ID3D11Buffer> &indices,
                                        const ComPtr<ID3D11Buffer> &tangents, std::shared_ptr<const void> &holder)
{
    if (!vertices || !indices)
        return;
    auto shared = std::make_shared<SharedPropBuffers>(SharedPropBuffers{model, vertices, indices, tangents});
    std::lock_guard lock(shared_prop_mutex);
    if (shared_prop_cache.size() >= shared_prop_prune)
    {
        std::erase_if(shared_prop_cache, [](const auto &item) { return item.second.expired(); });
        shared_prop_prune = std::max<std::size_t>(1024, shared_prop_cache.size() * 2);
    }
    shared_prop_cache[{device, model.get()}] = shared;
    holder = std::move(shared);
}
// True when no chunk crosses a page of the given size (worker-built chunks may predate the device's page size).
inline bool render_chunks_paged(const std::vector<RenderChunk> &chunks, std::size_t solid, std::size_t page)
{
    for (const auto &c : chunks)
    {
        if (!c.draw[1])
            continue;
        const std::size_t first = c.draw[3] ? c.draw[0] - solid : c.draw[0];
        if (first / page != (first + c.draw[1] - 1) / page)
            return false;
    }
    return true;
}
auto Canvas::correction_failed() const -> bool
{ return correction_gpu.failed; }

void Canvas::prof(const char *label)
{
        auto &g = rsr::map_profile::profiler();
        if (g.enabled)
            g.mark(context.Get(), profile_tag, label);
        /* Kick the GPU at heavy pass boundaries: otherwise the driver holds the whole frame's commands until its own
     flush, leaving the GPU idle while the CPU records props/world (opt-in RSR_EARLY_FLUSH=1: measured slower on WE fly,
     32 vs 20 ms median, so off by default). */
        static const bool early_flush = [] {
            const char *v = rsr::env_setting("RSR_EARLY_FLUSH");
            return v && *v == '1';
        }();
        if (early_flush && (!std::strcmp(label, "world") || !std::strcmp(label, "world-decal") ||
                            !std::strcmp(label, "props-translucent") || !std::strcmp(label, "after")))
            context->Flush();
        static const bool stall = rsr::env_setting("RSR_STALL_TRACE") != nullptr;
        if (!stall)
            return;
        const auto now = std::chrono::steady_clock::now();
        ULONG64 cycles = 0;
        QueryThreadCycleTime(GetCurrentThread(), &cycles);
        const ULONG64 tsc = __rdtsc();
        if (stall_section && std::strcmp(label, "setup") != 0)
        {
            const double ms = std::chrono::duration<double, std::milli>(now - stall_section_start).count();
            if (ms > 2)
            { /* run: share of the section this thread was on a core (low = preempted or blocked, not slow code) */
                const double run = tsc > stall_section_tsc
                                       ? 100. * double(cycles - stall_section_cycles) / double(tsc - stall_section_tsc)
                                       : 0.;
                rsr::load_trace(std::string("stall: canvas ") + profile_tag + ":" + stall_section + " " +
                                std::to_string(ms) + " ms run " + std::to_string(int(run)) + "%");
            }
        }
        stall_section = label;
        stall_section_start = now;
        stall_section_cycles = cycles;
        stall_section_tsc = tsc;
    }

auto Canvas::editor_material_ps_slots() -> map::NativePsSlots
{
        map::NativePsSlots s;
        for (unsigned t : {0u, 1u, 2u, 3u, 20u, 21u, 23u})
            s.srv.set(t);
        for (unsigned t = 8; t < 20; ++t)
            s.srv.set(t);
        for (unsigned b : {4u, 7u, 8u, 9u})
            s.cb.set(b);
        for (unsigned x : {0u, 3u, 4u, 5u})
            s.sampler.set(x);
        return s;
    }

void Canvas::add_editor_ps_reads(ID3DBlob *blob)
{
        auto &r = native_editor_reads;
        ComPtr<ID3D11ShaderReflection> reflection;
        if (!blob || FAILED(D3DReflect(blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&reflection))))
        {
            r.srv.set();
            r.cb.set();
            r.sampler.set();
            return;
        }
        D3D11_SHADER_DESC desc{};
        if (FAILED(reflection->GetDesc(&desc)))
        {
            r.srv.set();
            r.cb.set();
            r.sampler.set();
            return;
        }
        for (UINT i = 0; i < desc.BoundResources; ++i)
        {
            D3D11_SHADER_INPUT_BIND_DESC b{};
            if (FAILED(reflection->GetResourceBindingDesc(i, &b)))
                continue;
            for (UINT k = 0; k < std::max(1u, b.BindCount); ++k)
            {
                const UINT slot = b.BindPoint + k;
                if (b.Type == D3D_SIT_CBUFFER)
                {
                    if (slot < r.cb.size())
                        r.cb.set(slot);
                }
                else if (b.Type == D3D_SIT_SAMPLER)
                {
                    if (slot < r.sampler.size())
                        r.sampler.set(slot);
                }
                else if (slot < r.srv.size())
                    r.srv.set(slot);
            }
        }
    }

auto Canvas::raster_bases() const -> std::array<ID3D11RasterizerState *, 4>
{
        return {raster.Get(), decal_raster.Get(), raster_ccw.Get(), decal_raster_ccw.Get()};
    }

auto Canvas::cull_twin(ID3D11RasterizerState *state, D3D11_CULL_MODE mode) const -> ID3D11RasterizerState *
{
        const auto bases = raster_bases();
        for (std::size_t b = 0; b < bases.size(); ++b)
            if (state == bases[b] || state == raster_culled[b][0].Get() || state == raster_culled[b][1].Get())
                return mode == D3D11_CULL_BACK    ? raster_culled[b][0].Get()
                       : mode == D3D11_CULL_FRONT ? raster_culled[b][1].Get()
                                                  : bases[b];
        return state;
    }

auto Canvas::cull_of(ID3D11RasterizerState *state) const -> D3D11_CULL_MODE
{
        for (std::size_t b = 0; b < raster_culled.size(); ++b)
        {
            if (state == raster_culled[b][0].Get())
                return D3D11_CULL_BACK;
            if (state == raster_culled[b][1].Get())
                return D3D11_CULL_FRONT;
        }
        return D3D11_CULL_NONE;
    }

auto Canvas::prop_cull_state(ID3D11RasterizerState *state, D3D11_CULL_MODE mode, bool mirrored) const -> ID3D11RasterizerState *
{
        const auto bases = raster_bases();
        int family = -1;
        for (std::size_t b = 0; b < bases.size(); ++b)
            if (state == bases[b] || state == raster_culled[b][0].Get() || state == raster_culled[b][1].Get())
                family = int(b & 1);
        for (int f = 0; f < 2; ++f)
            for (const auto &side : prop_culled[f])
                for (const auto &s : side)
                    if (state == s.Get())
                        family = f;
        if (family < 0 || !prop_culled[family][0][0])
            return state;
        if (mode == D3D11_CULL_NONE)
            return bases[std::size_t(family) + (mirrored ? 2 : 0)];
        return prop_culled[family][mirrored][mode == D3D11_CULL_FRONT].Get();
    }

void Canvas::set_prop_cull(D3D11_CULL_MODE mode, bool mirrored)
{
        ID3D11RasterizerState *cur = nullptr;
        context->RSGetState(&cur);
        auto *want = prop_cull_state(cur, mode, mirrored != view_mirrored);
        if (want != cur)
            context->RSSetState(want);
        if (cur)
            cur->Release();
    }

void Canvas::set_cull(D3D11_CULL_MODE mode)
{
        ID3D11RasterizerState *cur = nullptr;
        context->RSGetState(&cur);
        auto *want = cull_twin(cur, mode);
        if (want != cur)
            context->RSSetState(want);
        if (cur)
            cur->Release();
    }

void Canvas::world_cull(std::size_t index)
{
        const auto *binding = index < chunk_bindings.size() ? chunk_bindings[index] : nullptr;
        auto mode = binding ? binding->cull : D3D11_CULL_BACK;
        const bool gizmo_mirror = index < chunks.size() && chunks[index].draw[2] && gizmo_transform.active &&
                                  gizmo_transform.scale.x * gizmo_transform.scale.y * gizmo_transform.scale.z < 0;
        if (mode != D3D11_CULL_NONE && gizmo_mirror != view_mirrored)
            mode = mode == D3D11_CULL_BACK ? D3D11_CULL_FRONT : D3D11_CULL_BACK;
        set_cull(mode);
    }

auto Canvas::chunk_indirect(std::size_t index) const -> ID3D11Buffer *
{
        return chunk_tables[index / chunk_table_size].indirect.Get();
    }

auto Canvas::chunk_argument(std::size_t index) const -> UINT
{ return UINT(index % chunk_table_size * argument_stride); }

auto Canvas::copy_scene_depth(ID3D11RenderTargetView *rt, ID3D11DepthStencilView *dsv, unsigned w,
                                               unsigned h) -> ID3D11ShaderResourceView *
{
        if (depth_copy_failed || !depth || !scene_depth_view || !dsv)
            return nullptr;
        const unsigned ms = msaa_samples > 1 ? 1u : 0u;
        if (!depth_copy_cs[ms])
        {
            static constexpr char source[] = R"(
#ifdef MS
Texture2DMS<float> src:register(t0);
#else
Texture2D<float> src:register(t0);
#endif
RWTexture2D<float> dst:register(u0);
[numthreads(8,8,1)]void main(uint3 id:SV_DispatchThreadID){uint w,h;dst.GetDimensions(w,h);if(id.x>=w||id.y>=h)return;
#ifdef MS
 dst[id.xy]=src.Load(int2(id.xy),0);
#else
 dst[id.xy]=src.Load(int3(id.xy,0));
#endif
})";
            const D3D_SHADER_MACRO macros[] = {{"MS", "1"}, {nullptr, nullptr}};
            ComPtr<ID3DBlob> code, errors;
            if (FAILED(rsr::compile_shader_cached(source, sizeof(source) - 1, "map scene depth copy",
                                                  ms ? macros : nullptr, nullptr, "main", "cs_5_0",
                                                  D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &errors)) ||
                FAILED(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                                   &depth_copy_cs[ms])))
            {
                depth_copy_failed = true;
                return nullptr;
            }
        }
        if (!water_depth || water_depth_w != w || water_depth_h != h)
        {
            water_depth_srv.Reset();
            water_depth_uav.Reset();
            water_depth.Reset();
            D3D11_TEXTURE2D_DESC td{};
            td.Width = w;
            td.Height = h;
            td.MipLevels = td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R32_FLOAT;
            td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            if (FAILED(device->CreateTexture2D(&td, nullptr, &water_depth)) ||
                FAILED(device->CreateShaderResourceView(water_depth.Get(), nullptr, &water_depth_srv)) ||
                FAILED(device->CreateUnorderedAccessView(water_depth.Get(), nullptr, &water_depth_uav)))
            {
                water_depth_srv.Reset();
                water_depth_uav.Reset();
                water_depth.Reset();
                depth_copy_failed = true;
                return nullptr;
            }
            water_depth_w = w;
            water_depth_h = h;
        }
        ID3D11ShaderResourceView *none = nullptr;
        ID3D11UnorderedAccessView *no_uav = nullptr;
        context->PSSetShaderResources(73, 1, &none);
        context->OMSetRenderTargets(1, &rt, nullptr);
        auto *srv = scene_depth_view.Get();
        auto *uav = water_depth_uav.Get();
        context->CSSetShader(depth_copy_cs[ms].Get(), nullptr, 0);
        context->CSSetShaderResources(0, 1, &srv);
        context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
        context->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
        context->CSSetShaderResources(0, 1, &none);
        context->CSSetUnorderedAccessViews(0, 1, &no_uav, nullptr);
        context->CSSetShader(nullptr, nullptr, 0);
        context->OMSetRenderTargets(1, &rt, dsv);
        return water_depth_srv.Get();
    }

auto Canvas::halton(unsigned index, unsigned base) -> float
{
        float f = 1, r = 0;
        for (; index; index /= base)
        {
            f /= float(base);
            r += f * float(index % base);
        }
        return r;
    }

auto Canvas::ensure_temporal_targets(unsigned w, unsigned h) -> bool
{
        if (taa_failed || !taa_ps || !overlay_ps || !overlay_depth_state)
            return false;
        if (taa_w == w && taa_h == h && taa_history[0] && taa_history[1])
            return true;
        taa_valid = false;
        taa_w = taa_h = 0;
        hdr_resolved = nullptr;
        for (unsigned i = 0; i < 2; ++i)
        {
            taa_history_view[i].Reset();
            taa_history_target[i].Reset();
            taa_history[i].Reset();
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = w;
            desc.Height = h;
            desc.MipLevels = desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            desc.SampleDesc.Count = 1;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, &taa_history[i])) ||
                FAILED(device->CreateRenderTargetView(taa_history[i].Get(), nullptr, &taa_history_target[i])) ||
                FAILED(device->CreateShaderResourceView(taa_history[i].Get(), nullptr, &taa_history_view[i])))
            {
                for (unsigned k = 0; k < 2; ++k)
                {
                    taa_history_view[k].Reset();
                    taa_history_target[k].Reset();
                    taa_history[k].Reset();
                }
                taa_error = "Temporal AA history allocation failed";
                taa_failed = true;
                return false;
            }
            const float zero[4]{};
            context->ClearRenderTargetView(taa_history_target[i].Get(), zero);
        }
        taa_w = w;
        taa_h = h;
        return true;
    }

auto Canvas::temporal_resolve(unsigned w, unsigned h, ID3D11RenderTargetView *rt, ID3D11DepthStencilView *dsv,
                          const float (&p)[24], const std::array<float, 24> &previous, Vec3 eye_step,
                          const float (&jitter)[2], float cap, float min_weight, bool copy_back) -> bool
{
        auto fail = [&](const char *reason) {
            taa_error = reason;
            taa_failed = true;
            taa_valid = false;
            return false;
        };
        /* TAA runs single-sample only, and the DSV is detached below before sampling, so the full-scene depth is read
     in place (bit-identical to the old R32 CS copy, without its dispatch). */
        static const bool legacy_copies =
            rsr::env_setting("RSR_FP_LEGACY_COPIES") != nullptr; /* TEMP A/B gate, removed after measuring */
        auto *depth_srv =
            legacy_copies ? copy_scene_depth(rt, dsv, w, h) : (msaa_samples == 1 ? scene_depth_view.Get() : nullptr);
        if (!depth_srv)
            return fail("Temporal AA needs the single-sample scene depth");
        if (!taa_constants)
        {
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth = 176;
            desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            if (FAILED(device->CreateBuffer(&desc, nullptr, &taa_constants)))
                return fail("Temporal AA constants allocation failed");
        }
        const float c[44] = {jitter[0],
                             jitter[1],
                             float(w),
                             float(h),
                             taa_valid ? 1.f : 0.f,
                             cap,
                             min_weight,
                             nan_view_mode(),
                             p[16],
                             p[17],
                             p[18],
                             p[19],
                             previous[16],
                             previous[17],
                             previous[18],
                             previous[19],
                             p[4],
                             p[5],
                             p[6],
                             0,
                             p[8],
                             p[9],
                             p[10],
                             0,
                             p[12],
                             p[13],
                             p[14],
                             0,
                             previous[4],
                             previous[5],
                             previous[6],
                             0,
                             previous[8],
                             previous[9],
                             previous[10],
                             0,
                             previous[12],
                             previous[13],
                             previous[14],
                             0,
                             float(eye_step.x),
                             float(eye_step.y),
                             float(eye_step.z),
                             0};
        context->UpdateSubresource(taa_constants.Get(), 0, nullptr, c, 0, 0);
        const unsigned next = taa_index ^ 1u;
        auto *target_view = taa_history_target[next].Get();
        context->OMSetRenderTargets(1, &target_view, nullptr);
        D3D11_VIEWPORT vp{0, 0, float(w), float(h), 0, 1};
        context->RSSetViewports(1, &vp);
        context->RSSetState(raster.Get());
        context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        context->OMSetDepthStencilState(nullptr, 0);
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(post_vs.Get(), nullptr, 0);
        context->GSSetShader(nullptr, nullptr, 0);
        context->PSSetShader(taa_ps.Get(), nullptr, 0);
        auto *temporal_cb = taa_constants.Get();
        context->PSSetConstantBuffers(10, 1, &temporal_cb);
        auto *effects_cb = effects_buffer.Get();
        context->PSSetConstantBuffers(3, 1, &effects_cb);
        auto *linear = sample_state.Get();
        context->PSSetSamplers(0, 1, &linear);
        ID3D11ShaderResourceView *inputs[3] = {hdr_view.Get(), taa_history_view[taa_index].Get(), depth_srv};
        context->PSSetShaderResources(0, 3, inputs);
        context->Draw(3, 0);
        ID3D11ShaderResourceView *none[3] = {};
        context->PSSetShaderResources(0, 3, none);
        ID3D11Buffer *no_cb = nullptr;
        context->PSSetConstantBuffers(10, 1, &no_cb);
        context->OMSetRenderTargets(0, nullptr, nullptr);
        /* The resolved image is copied back into the HDR scene target only when editor lines will be drawn on it (they
     must not enter the history); otherwise bloom, composite and linear_image() read the history target directly. */
        if (copy_back || legacy_copies)
        {
            context->CopyResource(hdr_texture.Get(), taa_history[next].Get());
            hdr_resolved = nullptr;
        }
        else
            hdr_resolved = taa_history_view[next].Get();
        taa_index = next;
        taa_valid = true;
        return true;
    }

void Canvas::build_prop_grid(const Geometry &geo, bool selection_dirty)
{
        StallTimer stall_timer{"prop-grid"};
        const std::size_t n = geo.props.size();
        // Append-only change since this grid: extend it in place (full re-bin once the set outgrows the layout 4x).
        static const bool extend_enabled = [] {
            const char *v = rsr::env_setting("RSR_PROP_GRID_EXTEND");
            return !(v && v[0] == '0');
        }();
        if (extend_enabled && grid_serial != geo.prop_serial && geo.prop_append_from_serial == grid_serial &&
            geo.prop_append_from_count == grid_count && n > grid_count && grid_layout.count == grid_count &&
            grid_start.size() == std::size_t(grid_layout.nx) * grid_layout.ny + 1 &&
            n <= 4 * std::max<std::size_t>(grid_layout.layout_count, 1024))
        {
            const auto touched_cells = extend_prop_grid(geo.props, grid_layout, grid_items, grid_start, grid_bounds);
            // Cells that received appended props: their selection flag and fade reach are refreshed here (the fade
            // of every other cell is unchanged), so an append does not re-scan the whole grid.
            const bool fade_current = grid_fade_serial == grid_serial && grid_fade_count == grid_count &&
                                      grid_fade.size() == grid_bounds.size();
            for (const auto c : touched_cells)
            {
                for (auto k = grid_start[c]; k < grid_start[c + 1]; ++k)
                    if (grid_items[k] >= grid_count && grid_selected.size() == grid_bounds.size() &&
                        geo.props[grid_items[k]].selected)
                        grid_selected[c] = 1;
                if (fade_current)
                {
                    float m = 0;
                    for (auto k = grid_start[c]; k < grid_start[c + 1]; ++k)
                    {
                        const float f = geo.props[grid_items[k]].fade_squared;
                        if (f <= 0)
                        {
                            m = 0;
                            break;
                        }
                        m = std::max(m, f);
                    }
                    grid_fade[c] = m;
                }
            }
            const bool fade_extended = fade_current;
            if (grid_layout.count == n)
            {
                grid_serial = geo.prop_serial;
                grid_count = n;
                if (fade_extended)
                {
                    grid_fade_serial = grid_serial;
                    grid_fade_count = n;
                }
            }
        }
        if (grid_serial != geo.prop_serial || grid_count != n)
        {
            selection_dirty = true;
            grid_serial = geo.prop_serial;
            grid_count = n;
            // A background build precomputes the grid (Geometry::prop_grid); otherwise it is built here.
            grid_items = decltype(grid_items){};
            grid_start = decltype(grid_start){};
            grid_bounds = decltype(grid_bounds){}; // release the old grid before building the new one
            auto &pre = geo.prop_grid;
            if (pre.serial != geo.prop_serial || pre.count != n)
            {
                pre = {};
                compute_prop_grid(geo.props, pre);
            }
            if (prop_hashes_prefix_valid(geo) && geo.prop_hash.props == n && pre.selected.size() == pre.bounds.size() &&
                pre.fade.size() == pre.bounds.size())
            {
                grid_selected = std::move(pre.selected);
                selection_dirty = false;
                grid_fade = std::move(pre.fade);
                grid_fade_serial = grid_serial;
                grid_fade_count = n;
            }
            grid_items = std::move(pre.items);
            grid_start = std::move(pre.start);
            grid_bounds = std::move(pre.bounds);
            grid_layout = std::move(pre);
            grid_layout.items = {};
            grid_layout.start = {};
            grid_layout.bounds = {};
            pre = {};
        }
        if (!selection_dirty && grid_selected.size() == grid_bounds.size())
            return;
        grid_selected.assign(grid_bounds.size(), 0); // random geo.props reads: spread over cores
        parallel_ranges(grid_bounds.size(), 256, [&](std::size_t c0, std::size_t c1) {
            for (std::size_t c = c0; c < c1 && c + 1 < grid_start.size(); ++c)
                for (auto k = grid_start[c]; k < grid_start[c + 1]; ++k)
                    if (geo.props[grid_items[k]].selected)
                    {
                        grid_selected[c] = 1;
                        break;
                    }
        });
    }

void Canvas::create_screen_face(ID3D11Device *d)
{
        constexpr unsigned n = 64;
        std::vector<std::uint32_t> texels(n * n);
        for (unsigned y = 0; y < n; ++y)
            for (unsigned x = 0; x < n; ++x)
            {
                const float u = (x + .5f) / n, v = (y + .5f) / n;
                const float edge = std::clamp(std::min({u, 1 - u, v, 1 - v}) * 7.f, 0.f, 1.f);
                const float vignette = .55f + .45f * edge * edge * (3 - 2 * edge);
                const float scan = (y & 1) ? .82f : 1.f;
                const auto q = std::uint32_t(std::clamp(vignette * scan, 0.f, 1.f) * 255.f + .5f);
                texels[y * n + x] = q | (q << 8) | (q << 16) | 0xff000000u;
            }
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = n;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA tex{texels.data(), n * 4, 0};
        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(d->CreateTexture2D(&td, &tex, &texture)) ||
            FAILED(d->CreateShaderResourceView(texture.Get(), nullptr, &screen_face_view)))
            screen_face_view.Reset();
        // baseTint, emissiveTint, materialOptions (flags 1|4: albedo t0 * tint, glow t2 * emissive; no alpha cutoff),
        // padded to the full Material cbuffer.
        float material[44] = {.03f, .03f, .032f, 1, .052f, .062f, .078f, 0, 5, -1, 0, 1};
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = sizeof(material);
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA data{material, 0, 0};
        if (FAILED(d->CreateBuffer(&bd, &data, &screen_face_material)))
            screen_face_material.Reset();
    }

void Canvas::mark_screen_faces(std::size_t m)
{
        const bool debug = rsr::env_setting("RSR_SCREEN_DEBUG") != nullptr;
        if (auto *model = prop_slots[m])
        {
            const bool host = m < prop_screen_models.size() && prop_screen_models[m];
            // RUI target: a material that failed to resolve (blocked) or a translucent/additive/decal overlay sheet.
            // Plain emissive trims (light strips) on a multi-material host are not screens.
            auto flagged = [](const PropMesh &mesh) {
                const auto *b = mesh.binding;
                return (b && !*b) || (b && (b->transparent || b->additive || b->decal)) || mesh.material.decal;
            };
            // No RUI-target material: a single-material host is the display board itself (the whole mesh is the
            // screen).
            bool any_flagged = false, single = true;
            if (host)
                for (const auto &mesh : model->meshes)
                {
                    any_flagged = any_flagged || flagged(mesh);
                    if (!(mesh.material.guid == model->meshes.front().material.guid &&
                          mesh.material.name == model->meshes.front().material.name))
                        single = false;
                }
            for (auto &mesh : model->meshes)
            {
                const auto *b = mesh.binding;
                const bool face = host && (any_flagged ? flagged(mesh) : single);
                if (face)
                    mesh.pass = 0;
                else if (!face && mesh.screen)
                {
                    mesh.pass = mesh.material.decal || (b && b->decal) ? 1
                                : b && b->additive                     ? 3
                                : b && b->transparent                  ? 2
                                : map::map_water_preview_kind(b)       ? 2
                                                                       : 0;
                }
                mesh.screen = face;
                if (debug && host)
                    std::fprintf(
                        stderr,
                        "[screen] slot %zu mat '%s' guid %llx bound %d blocker '%s' family '%s' tex %d emis %d transp "
                        "%d add %d decal %d native %d idx %u -> face %d\n",
                        m, mesh.material.name.c_str(), (unsigned long long)mesh.material.guid, b && *b ? 1 : 0,
                        b ? b->blocker.c_str() : "", b ? b->shader_family.c_str() : "", b && b->textured,
                        b && b->emissive, b && b->transparent, b && b->additive, b && b->decal, b && b->native ? 1 : 0,
                        mesh.index_count, face ? 1 : 0);
            }
        }
    }

auto Canvas::portal_view(const Camera &c, unsigned w, unsigned h) -> map::portal::View
{
        return {c.eye,
                c.forward(),
                c.right(),
                c.up(),
                c.projection_scale * double(h) / std::max(1u, w),
                c.projection_scale};
    }

void Canvas::pack_all_props(bool hide, bool probes)
{
        auto &out = all_props.data;
        const auto &scene = *cull_scene;
        const auto buckets = scene.slots.size() * kPropLods;
        out.counts.assign(buckets, 0);
        out.mirrored.assign(buckets, 0);
        out.offsets.resize(buckets);
        out.demand.assign(buckets, 0);
        out.active_models.clear();
        out.list.clear();
        out.triangles = 0;
        out.cb.resize(1);
        out.portals = {};
        for (std::uint32_t i = 0; i < scene.props.size(); ++i)
        {
            const auto &pr = scene.props[i];
            if ((hide && !pr.selected) || pr.model >= scene.slots.size() ||
                !scene.slots[pr.model])
                continue;
            const auto b = std::uint32_t(pr.model * kPropLods);
            ++out.counts[b];
            if (mirrored_rows(pr.rows))
                ++out.mirrored[b];
            out.list.push_back({i, b, 0});
        }
        std::uint32_t total = 0;
        for (std::size_t b = 0; b < buckets; ++b)
        {
            out.offsets[b] = total;
            if (!out.counts[b])
                continue;
            out.active_models.push_back(b / kPropLods);
            out.demand[b] = FLT_MAX;
            total += out.counts[b];
            out.triangles += out.counts[b] * scene.slots[b / kPropLods]->lod_triangles[0];
        }
        out.visible = total;
        out.upload.resize(total);
        out.source.resize(total);
        out.upload_slot.resize(total);
        /* each bucket: normal instances, then mirrored ones (cursor pair per bucket) */
        auto cursor = out.offsets, mirror_cursor = out.offsets;
        for (std::size_t b = 0; b < buckets; ++b)
            mirror_cursor[b] += out.counts[b] - out.mirrored[b];
        all_props_at.assign(scene.props.size(), ~std::uint32_t{0});
        for (const auto &item : out.list)
        {
            const auto &pr = scene.props[item.prop];
            const auto at = (mirrored_rows(pr.rows) ? mirror_cursor : cursor)[item.bucket]++;
            const auto slot = probes && pr.lighting < scene.lights ? pr.lighting : 0u;
            out.source[at] = item.prop;
            out.upload_slot[at] = slot;
            out.upload[at] = {pr.rows, {pr.selected ? 1.f : 0.f, std::bit_cast<float>(slot), 0, 0}};
            all_props_at[item.prop] = at;
        }
        std::vector<VisibleProp>().swap(out.list);
        all_props.area = {Camera{}, 0, 0, true};
        all_props_fresh = true;
        packed_slots = prop_slots;
        packed_hide = hide;
        packed_probes = probes;
    }

bool Canvas::patch_all_props(const CullScene &previous, const std::vector<std::uint32_t> &changed, bool hide,
                             bool probes)
{
        const auto &scene = *cull_scene;
        auto &out = all_props.data;
        // Slots past previous.props.size() are appended (an edit splice): they are merged into their buckets below.
        // The pack's existing slots, model slots must be an unchanged prefix of the new scene's.
        const auto old_n = previous.props.size();
        if (!all_props_fresh || !all_props.area.universal || hide != packed_hide || probes != packed_probes ||
            packed_slots.size() > prop_slots.size() ||
            !std::equal(packed_slots.begin(), packed_slots.end(), prop_slots.begin()) ||
            all_props_at.size() != old_n || old_n > scene.props.size() || previous.lights != scene.lights)
            return false;
        auto included = [&](const PropInstance &pr, std::uint32_t i) {
            return !((hide && !pr.selected) || pr.model >= scene.slots.size() ||
                     !scene.slots[pr.model]);
        };
        // A changed slot that keeps its bucket and half is patched in place; one that leaves, enters or switches a
        // bucket (a splice tombstone, a model swap, a mirror flip) and every appended slot go through the ordered
        // re-bucket pass below (O(packed), memory bandwidth only; never the full sort).
        std::vector<std::uint32_t> fresh, gone;
        for (const auto i : changed)
        {
            const auto &was = previous.props[i], &now = scene.props[i];
            const bool in = included(now, i), had = included(was, i);
            const bool same = in && had && was.model == now.model && mirrored_rows(was.rows) == mirrored_rows(now.rows);
            if (had && (all_props_at[i] >= out.source.size() || out.source[all_props_at[i]] != i))
                return false;
            if (same)
                continue;
            if (had)
                gone.push_back(all_props_at[i]);
            if (in)
                fresh.push_back(i);
        }
        for (const auto i : changed)
        {
            const auto &pr = scene.props[i];
            if (!included(pr, i) || all_props_at[i] >= out.source.size() || out.source[all_props_at[i]] != i)
                continue;
            const auto at = all_props_at[i];
            const auto slot = probes && pr.lighting < scene.lights ? pr.lighting : 0u;
            out.upload_slot[at] = slot;
            out.upload[at] = {pr.rows, {pr.selected ? 1.f : 0.f, std::bit_cast<float>(slot), 0, 0}};
        }
        for (auto i = std::uint32_t(old_n); i < scene.props.size(); ++i)
            if (included(scene.props[i], i))
                fresh.push_back(i);
        all_props_at.resize(scene.props.size(), ~std::uint32_t{0});
        packed_slots = prop_slots;
        if (fresh.empty() && gone.empty())
            return true;
        const auto buckets = scene.slots.size() * kPropLods, old_buckets = out.counts.size();
        out.counts.resize(buckets, 0);
        out.mirrored.resize(buckets, 0);
        out.offsets.resize(buckets, 0);
        out.demand.resize(buckets, 0);
        std::vector<char> removed(out.source.size(), 0);
        for (const auto at : gone)
        {
            removed[at] = 1;
            all_props_at[out.source[at]] = ~std::uint32_t{0};
        }
        std::vector<std::uint32_t> add(buckets, 0), add_mirrored(buckets, 0);
        for (const auto i : fresh)
        {
            const auto &pr = scene.props[i];
            const auto b = std::size_t(pr.model) * kPropLods;
            ++add[b];
            if (mirrored_rows(pr.rows))
                ++add_mirrored[b];
        }
        const auto total = out.upload.size() - gone.size() + fresh.size();
        std::vector<PropInstanceGpu> upload(total);
        std::vector<std::uint32_t> source(total), upload_slot(total), cursor(buckets), mirror_cursor(buckets);
        std::uint32_t at = 0;
        out.active_models.clear();
        out.triangles = 0;
        for (std::size_t b = 0; b < buckets; ++b)
        {
            const auto first = b < old_buckets ? out.offsets[b] : 0u, n = out.counts[b], m = out.mirrored[b];
            // Copies [from, from + count) minus the removed positions; returns how many it kept.
            auto copy = [&](std::uint32_t from, std::uint32_t count) {
                std::uint32_t kept = 0;
                for (auto k = from; k < from + count;)
                {
                    auto end = k;
                    while (end < from + count && !removed[end])
                        ++end;
                    std::copy(out.upload.begin() + k, out.upload.begin() + end, upload.begin() + at);
                    std::copy(out.source.begin() + k, out.source.begin() + end, source.begin() + at);
                    std::copy(out.upload_slot.begin() + k, out.upload_slot.begin() + end, upload_slot.begin() + at);
                    at += end - k;
                    kept += end - k;
                    k = end;
                    while (k < from + count && removed[k])
                        ++k;
                }
                return kept;
            };
            out.offsets[b] = at;
            const auto normal = copy(first, n - m);
            cursor[b] = at;
            at += add[b] - add_mirrored[b];
            const auto mirrored = copy(first + (n - m), m);
            mirror_cursor[b] = at;
            at += add_mirrored[b];
            out.counts[b] = normal + mirrored + add[b];
            out.mirrored[b] = mirrored + add_mirrored[b];
            out.demand[b] = out.counts[b] ? FLT_MAX : 0.f;
            if (!out.counts[b])
                continue;
            out.active_models.push_back(b / kPropLods);
            out.triangles += out.counts[b] * scene.slots[b / kPropLods]->lod_triangles[0];
        }
        for (const auto i : fresh)
        {
            const auto &pr = scene.props[i];
            const auto b = std::size_t(pr.model) * kPropLods;
            const auto to = (mirrored_rows(pr.rows) ? mirror_cursor : cursor)[b]++;
            const auto slot = probes && pr.lighting < scene.lights ? pr.lighting : 0u;
            source[to] = i;
            upload_slot[to] = slot;
            upload[to] = {pr.rows, {pr.selected ? 1.f : 0.f, std::bit_cast<float>(slot), 0, 0}};
        }
        out.upload.swap(upload);
        out.source.swap(source);
        out.upload_slot.swap(upload_slot);
        out.visible = total;
        for (std::uint32_t k = 0; k < total; ++k)
            all_props_at[out.source[k]] = k;
        return true;
    }

void Canvas::bind_document(std::uint64_t load)
{
    if (load == document_load)
        return;
    if (document_load != ~std::uint64_t{0})
        release_document_resources();
    document_load = load;
}

void Canvas::release_document_resources()
{
    imported_lightmaps.clear();
    // An in-flight cull job keeps its own scene and result; dropping the future discards both when it finishes.
    prop_job = {};
    CullResult displayed;
    commit_prop_cull(displayed); // swaps the shown lists out (empty in their place, nothing to upload)
    spare = {};
    guard = {};
    all_props = {};
    cull_scene.reset(); // forces a full rebuild and pack from the next geometry
    have_front = false;
    ++cull_generation;
    instance_buffer.Reset();
    instance_capacity = 0;
    // The driver keeps its internal upload and staging pools at the previous map's peak; Trim hands them back so the
    // next map grows them to its own need, as a fresh load does.
    ComPtr<IDXGIDevice3> dxgi;
    if (device && SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi))))
        dxgi->Trim();
}

void Canvas::commit_prop_cull(CullResult &result)
{
        auto &b = result.data;
        std::swap(front_area, result.area);
        prop_cull_camera = front_area.camera;
        prop_async_last = front_area.travel > 0 || front_area.universal;
        std::swap(active_models, b.active_models);
        std::swap(prop_demand, b.demand);
        ++prop_list_serial;
        std::swap(portals, b.portals);
        std::swap(prop_counts, b.counts);
        std::swap(prop_mirrored, b.mirrored);
        std::swap(prop_offsets, b.offsets);
        std::swap(prop_upload_slot, b.upload_slot);
        std::swap(prop_upload, b.upload);
        std::swap(prop_upload_source, b.source);
        std::swap(prop_cb_records, b.cb);
        std::swap(prop_visible, b.visible);
        std::swap(prop_triangles, b.triangles);
        prop_cb_dirty = true;
        using cc = std::chrono::steady_clock;
        const auto t_up = cc::now();
        const std::size_t total = prop_upload.size();
        /* identical re-cull (static camera): the buffer already holds these instances, skip the full re-upload */
        const bool same_upload = total && instance_buffer && total <= instance_capacity && b.upload.size() >= total &&
                                 prop_upload.size() >= total &&
                                 std::memcmp(prop_upload.data(), b.upload.data(), total * sizeof(PropInstanceGpu)) == 0;
        if (total && !same_upload)
        {
            if (total > instance_capacity || !instance_buffer)
            { /* create first, then swap: a failed allocation keeps the old buffer and capacity consistent (no null
                 buffer with a large capacity) */
                const std::size_t capacity = std::max<std::size_t>(total + total / 2, 1024);
                D3D11_BUFFER_DESC desc{};
                desc.ByteWidth = UINT(capacity * sizeof(PropInstanceGpu));
                desc.Usage = D3D11_USAGE_DEFAULT;
                desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                ComPtr<ID3D11Buffer> created;
                check(create_gpu_buffer(device.Get(), desc, nullptr, &created), "Create prop instance buffer");
                instance_buffer = std::move(created);
                instance_capacity = capacity;
            }
            // DEFAULT (video memory): every instanced mesh draw re-reads its instance range, which from a DYNAMIC
            // (host) buffer crosses PCIe.
            D3D11_BOX box{0, 0, 0, UINT(total * sizeof(PropInstanceGpu)), 1, 1};
            context->UpdateSubresource(instance_buffer.Get(), 0, &box, prop_upload.data(), 0, 0);
        }
        if (rsr::map_profile::profiler().enabled)
        {
            auto &t = b.t;
            auto ms = [&](int a, int c) {
                return t[c] == cc::time_point{} || t[a] == cc::time_point{}
                           ? 0.
                           : std::chrono::duration<double, std::milli>(t[c] - t[a]).count();
            };
            const double up = std::chrono::duration<double, std::milli>(cc::now() - t_up).count();
            const double work = ms(0, 4);
            if (work + up > 3)
            {
                char line[220];
                std::snprintf(line, sizeof line,
                              "cull_props%s %.2f ms: grid %.2f classify %.2f merge %.2f emit %.2f upload %.2f",
                              b.async ? " worker" : "", work + up, ms(0, 1), ms(1, 2), ms(2, 3), ms(3, 4), up);
                rsr::load_trace(line);
            }
        }
    }

void Canvas::prop_occlusion_hook(const Geometry &geo, const float (&p)[24], const ViewEffects &effects)
{
        // Prop visibility settings change which props occlude: a stale Hi-Z/readback would keep hidden props as
        // invisible occluders.
        const std::array<float, 5> occ_settings{
            effects.hide_props ? 1.f : 0.f, effects.prop_distance, effects.prop_min_pixels,
            effects.prop_fade ? 1.f : 0.f,
            effects.prop_budget}; /* streamed appends (props[0,count) untouched) only add occluders the Hi-Z lacks,
                                     which stays conservative: keep it instead of dropping occlusion and forcing a sync
                                     re-cull per append */
        const bool appended_only = !prop_dirty && geo.prop_append_from_serial &&
                                   prop_occ_serial[0] == std::uint64_t(geo.prop_append_from_serial);
        const bool changed = prop_dirty || (prop_occ_serial[0] != std::uint64_t(geo.prop_serial) && !appended_only) ||
                             prop_occ_serial[1] != std::uint64_t(geo.sky_props_serial) ||
                             prop_occ_settings != occ_settings;
        if (!changed)
            prop_occ_serial[0] = std::uint64_t(geo.prop_serial);
        if (changed)
        {
            prop_occ_settings = occ_settings;
            prop_occ_serial[0] = std::uint64_t(geo.prop_serial);
            prop_occ_serial[1] = std::uint64_t(geo.sky_props_serial);
            occlusion_ready = false;
            if (occlusion)
                occlusion->discard_cpu();
        }
        // Moving camera: test against the newest completed depth copy in the camera it was rendered with
        // (reprojection); the eye's travel since then pads every sphere. Pure rotation keeps occlusion exact (same eye
        // point).
        prop_occ_view.depth = nullptr;
        std::uint64_t gen = 0;
        static const bool enabled = [] {
            const char *v = rsr::env_setting("RSR_PROP_OCCLUSION");
            return !v || v[0] != '0';
        }();
        if (enabled && !changed && effects.occlusion && effects.culling && occlusion_ready && occlusion &&
            !gizmo_transform.active)
        {
            gen =
                occlusion->readback(prop_occ_view.depth, prop_occ_view.width, prop_occ_view.height, prop_occ_view.view);
            const float *e = prop_occ_view.view;
            prop_occ_view.pad = std::sqrt(double(p[0] - e[0]) * (p[0] - e[0]) + double(p[1] - e[1]) * (p[1] - e[1]) +
                                          double(p[2] - e[2]) * (p[2] - e[2]));
            if (!gen || prop_occ_view.pad > 1024)
            {
                gen = 0;
                prop_occ_view.depth = nullptr;
            }
        }
        /* Only exact lists consume depth. Keep the existing reprojection padding. */
        const bool exact = gen && std::memcmp(prop_occ_view.view, p, sizeof(p)) == 0;
        if (gen && !exact)
            prop_occ_view.pad += 8;
        prop_occ_changed = (gen == 0) != (prop_occ_gen == 0) || (exact && gen != prop_occ_gen);
        prop_occ_gen = gen;
    }

void Canvas::stream_demand(const Camera &cam, unsigned h)
{
        if (!::rsr::tex_stream::active())
            return; // nothing streamed (auto "full" mode): skip demand entirely
        // Cached binding pointers are only reused while the asset/binding catalogs that own them are unchanged.
        const std::uint64_t stamp = prop_material_epoch * 0x9e3779b97f4a7c15ull ^
                                    binding_serial * 0xbf58476d1ce4e5b9ull ^ prop_binding_catalog ^
                                    std::uint64_t(prop_slots.size()) << 48;
        const bool full = stamp != stream_stamp;
        const std::array<double, 6> view{
            cam.eye.x,
            cam.eye.y,
            cam.eye.z,
            double(cam.projection_scale) * h,
            double(prop_list_serial),
            double(((visible_geometry * 0x9e3779b97f4a7c15ull) ^ std::uint64_t(visible_solids.size())) >> 11)};
        ++stream_frame;
        /* reference width: the device's largest 2D texture; nearest distance: the camera near plane */
        const double kRef = double(gpu_texture_limits(device.Get()).dimension_2d),
                     kNear = (std::max)(double(cam.near_plane), 1e-3);
        auto add = [&](const ModelMaterialBinding *b, std::uint32_t want) {
            if (!b || !*b)
                return;
            auto &m = stream_max[b];
            m = std::max(m, want);
        };
        /* demand depends only on the catalogs (stamp), the view and the prop list (serial in view): a still camera
         * recomputes nothing */
        if (full || (stream_frame - stream_pass_frame >= 4 && view != stream_view))
        {
            stream_stamp = stamp;
            stream_view = view;
            stream_pass_frame = stream_frame;
            stream_max.clear();
            const double ps = double(cam.projection_scale) * h;
            const Vec3 eye = cam.eye;
            auto need = [&](double distance, double size) {
                const double v = 2 * ps * std::max(kRef, size) / std::max(kNear, distance);
                return v >= 4e9 ? UINT32_MAX : std::uint32_t(v);
            };
            // World chunks: max per binding group (chunk_binding_groups), so the hash map only sees one entry per
            // group.
            stream_group.clear();
            for (const auto index : visible_solids)
            {
                if (index >= chunks.size() || index >= chunk_bindings.size() || index >= chunk_binding_groups.size())
                    continue;
                const auto &c = chunks[index];
                const Vec3 gap{std::max({double(c.low[0]) - eye.x, eye.x - double(c.high[0]), 0.}),
                               std::max({double(c.low[1]) - eye.y, eye.y - double(c.high[1]), 0.}),
                               std::max({double(c.low[2]) - eye.z, eye.z - double(c.high[2]), 0.})};
                const Vec3 ext{double(c.high[0] - c.low[0]), double(c.high[1] - c.low[1]),
                               double(c.high[2] - c.low[2])};
                const auto want = need(std::sqrt(dot(gap, gap)), std::sqrt(dot(ext, ext)));
                const auto g = chunk_binding_groups[index];
                if (g >= stream_group.size())
                    stream_group.resize(std::size_t(g) + 1, {0u, std::size_t(-1)});
                auto &e = stream_group[g];
                e.first = std::max(e.first, want);
                e.second = index;
            }
            for (const auto &[want, index] : stream_group)
            {
                if (index == std::size_t(-1))
                    continue;
                add(chunk_bindings[index], want);
                if (index < chunk_layer_bindings.size())
                    for (const auto *l : chunk_layer_bindings[index])
                        add(l, want);
            }
            // Props: per model/LOD bucket the largest need over its visible instances, then every mesh binding of that
            // LOD.
            for (const auto m : active_models)
                for (std::size_t lod = 0; lod < kPropLods; ++lod)
                {
                    const auto b = m * kPropLods + lod;
                    if (prop_demand[b] <= 0)
                        continue;
                    const auto &gpu = *prop_slots[m];
                    const double v = 2 * ps * double(prop_demand[b]);
                    const std::uint32_t want = v >= 4e9 ? UINT32_MAX : std::uint32_t(v);
                    for (auto k = gpu.lod_meshes[lod]; k < gpu.lod_meshes[lod + 1] && k < gpu.meshes.size(); ++k)
                    {
                        add(gpu.meshes[k].binding, want);
                        for (const auto *layer : gpu.meshes[k].layers)
                            add(layer, want);
                    }
                }
            stream_wanted.assign(stream_max.begin(), stream_max.end());
        }
        for (const auto &[b, want] : stream_wanted)
            ::rsr::tex_stream::request_binding(*b, want);
    }

void Canvas::apply_prop_transforms(const Geometry &geo)
{
        const bool chained = prop_transform_seen == geo.prop_transform_from && grid_serial == geo.prop_serial &&
                             grid_count == geo.props.size() && grid_start.size() == grid_bounds.size() + 1 &&
                             grid_items.size() == geo.props.size();
        prop_transform_seen = geo.prop_transform_serial;
        /* New depth copies refresh the exact list after the transform. */
        if (!chained)
        {
            prop_dirty = true;
            grid_serial = ~std::uint64_t{0};
            rsr::load_trace("canvas: prop transforms not chained, full re-cull");
            return;
        }
        std::vector<char> moved(geo.props.size(), 0);
        for (auto i : geo.prop_moved)
            if (i < moved.size())
                moved[i] = 1;
        for (std::size_t k = 0; k < grid_items.size(); ++k)
        {
            const auto i = grid_items[k];
            if (!moved[i])
                continue;
            const auto c = std::size_t(std::upper_bound(grid_start.begin(), grid_start.end(), std::uint32_t(k)) -
                                       grid_start.begin()) -
                           1;
            if (c >= grid_bounds.size())
                continue;
            auto &b = grid_bounds[c];
            const auto &prop = geo.props[i];
            const float r = prop.sphere[3];
            for (int a = 0; a < 3; ++a)
            {
                b[a] = std::min(b[a], prop.sphere[a] - r);
                b[a + 3] = std::max(b[a + 3], prop.sphere[a] + r);
            }
        }
        std::size_t first = SIZE_MAX, last = 0;
        if (prop_upload_source.size() >= prop_visible && prop_upload.size() >= prop_visible)
            for (std::size_t at = 0; at < prop_visible; ++at)
            {
                const auto i = prop_upload_source[at];
                if (i < moved.size() && moved[i])
                {
                    prop_upload[at].rows = geo.props[i].rows;
                    first = std::min(first, at);
                    last = at;
                }
            }
        if (first != SIZE_MAX && instance_buffer && last < instance_capacity)
        {
            D3D11_BOX box{UINT(first * sizeof(PropInstanceGpu)),      0, 0,
                          UINT((last + 1) * sizeof(PropInstanceGpu)), 1, 1};
            context->UpdateSubresource(instance_buffer.Get(), 0, &box, prop_upload.data() + first, 0, 0);
        }
        prop_transform_pending = true;
    }

void Canvas::cull_props(const Geometry &geo, const Camera &cam, unsigned w, unsigned h, const float (&p)[24],
                    const ViewEffects &effects)
{
        using cull_clock = std::chrono::steady_clock;
        if (prop_transform_seen != geo.prop_transform_serial)
            apply_prop_transforms(geo);
        prop_occlusion_hook(geo, p, effects);
        const bool probes = geo.prop_lighting.size() > 1 && effects.native_shaders && effects.probe_lighting;
        const std::array<float, 15> quality{effects.prop_budget,
                                            effects.prop_fade ? 1.f : 0.f,
                                            effects.occlusion ? 1.f : 0.f,
                                            effects.prop_min_pixels,
                                            effects.prop_distance,
                                            effects.render_distance,
                                            effects.culling ? 1.f : 0.f,
                                            float(w),
                                            float(h),
                                            effects.hide_props ? 1.f : 0.f,
                                            effects.model_lod ? 1.f : 0.f,
                                            effects.lod_pixels,
                                            effects.lod_bias,
                                            probes ? 1.f : 0.f,
                                            effects.native_shaders && effects.vertex_displacement ? 1.f : 0.f};
        const auto previous = last_prop_view;
        last_prop_view = cam;
        const bool first_view = !cull_scene;
        const bool moving = !first_view && !Coverage{previous}.covers(cam);
        prop_occ_pending |= prop_occ_changed;
        const bool rebuild = !cull_scene || prop_dirty || prop_appended || prop_transform_pending ||
                             prop_cull_serial != geo.prop_serial || prop_sky_serial != geo.sky_props_serial ||
                             cull_scene->epoch != margin_epoch || cull_scene->portal_data != geo.portal_data ||
                             cull_scene->lights != geo.prop_lighting.size() ||
                             cull_scene->props.size() != geo.props.size();
        bool repack = true;
        if (rebuild)
        {
            build_prop_grid(geo, prop_dirty);
            /* RSR_PROP_FADE_TRACE: the largest props beyond their retail fade reach from this eye (diagnostics, once
             * per 1000 units of eye travel) */
            if (static const bool fade_trace = rsr::env_setting("RSR_PROP_FADE_TRACE") != nullptr;
                fade_trace && effects.prop_fade)
            {
                static Vec3 last{1e30, 0, 0};
                if (length(cam.eye - last) > 1000)
                {
                    last = cam.eye;
                    std::vector<std::pair<float, std::size_t>> big;
                    for (std::size_t i = 0; i < geo.props.size(); ++i)
                    {
                        const auto &pr = geo.props[i];
                        if (pr.fade_squared <= 0)
                            continue;
                        const Vec3 rel{pr.sphere[0] - cam.eye.x, pr.sphere[1] - cam.eye.y, pr.sphere[2] - cam.eye.z};
                        const double d2 = dot(rel, rel);
                        if (d2 > 1.21 * pr.fade_squared && dot(rel, cam.forward()) > 0)
                            big.push_back({pr.sphere[3], i});
                    }
                    std::sort(big.begin(), big.end(), [](auto &a, auto &b) { return a.first > b.first; });
                    for (std::size_t k = 0; k < big.size() && k < 25; ++k)
                    {
                        const auto &pr = geo.props[big[k].second];
                        const Vec3 rel{pr.sphere[0] - cam.eye.x, pr.sphere[1] - cam.eye.y, pr.sphere[2] - cam.eye.z};
                        const auto *m = pr.model < geo.prop_models.size() ? geo.prop_models[pr.model].get() : nullptr;
                        char line[400];
                        std::snprintf(
                            line, sizeof line, "fade-trace: r %.0f dist %.0f fade %.0f mdlfade %.0f flags %x %s",
                            pr.sphere[3], std::sqrt(dot(rel, rel)), std::sqrt(pr.fade_squared),
                            m ? m->fade_distance : 0.f, m ? m->studio_flags : 0u,
                            pr.model < geo.prop_model_names.size() ? geo.prop_model_names[pr.model].c_str() : "?");
                        rsr::load_trace(line);
                    }
                    char line[96];
                    std::snprintf(line, sizeof line, "fade-trace: %zu props in front beyond fade", big.size());
                    rsr::load_trace(line);
                }
            }
            if (grid_fade_serial != grid_serial || grid_fade_count != grid_count ||
                grid_fade.size() != grid_bounds.size())
            {
                grid_fade.assign(grid_bounds.size(), 0.f);
                for (std::size_t c = 0; c < grid_bounds.size() && c + 1 < grid_start.size(); ++c)
                {
                    float m = 0;
                    for (auto k = grid_start[c]; k < grid_start[c + 1]; ++k)
                    {
                        const float f = geo.props[grid_items[k]].fade_squared;
                        if (f <= 0)
                        {
                            m = 0;
                            break;
                        }
                        m = std::max(m, f);
                    }
                    grid_fade[c] = m;
                }
                grid_fade_serial = grid_serial;
                grid_fade_count = grid_count;
            }
            StallTimer scene_timer{"cull:scene"};
            // The retired scene's storage is reused once no cull job holds it: its pages are already resident, so the
            // copy below costs memory bandwidth, not a fresh allocation's page faults.
            std::shared_ptr<CullScene> scene;
            if (retired_scene && retired_scene.use_count() == 1)
                scene = std::const_pointer_cast<CullScene>(std::move(retired_scene));
            else
                scene = std::make_shared<CullScene>();
            retired_scene.reset();
            // The worker reads its own copy; copy in parallel and, against the previous scene of the same size, list
            // the slots whose packed fields changed (an edit or a selection flips a few) so the pack can be patched.
            scene->props.resize(geo.props.size());
            const auto *previous_scene = cull_scene.get();
            // Diff against the previous scene's prefix: an edit splice only appends slots (tombstones change in place).
            const bool diff = previous_scene && previous_scene->props.size() <= geo.props.size();
            const auto diff_end = diff ? previous_scene->props.size() : 0;
            std::vector<std::uint32_t> changed;
            std::mutex changed_lock;
            parallel_ranges(geo.props.size(), 16384, [&](std::size_t i0, std::size_t i1) {
                std::copy(geo.props.begin() + std::ptrdiff_t(i0), geo.props.begin() + std::ptrdiff_t(i1),
                          scene->props.begin() + std::ptrdiff_t(i0));
                if (!diff)
                    return;
                std::vector<std::uint32_t> local;
                for (auto i = i0; i < std::min(i1, diff_end); ++i)
                {
                    const auto &a = previous_scene->props[i], &b = geo.props[i];
                    if (a.rows != b.rows || a.selected != b.selected || a.model != b.model ||
                        a.lighting != b.lighting || a.id != b.id)
                        local.push_back(std::uint32_t(i));
                }
                if (!local.empty())
                {
                    std::lock_guard lock{changed_lock};
                    changed.insert(changed.end(), local.begin(), local.end());
                }
            });
            scene->lights = geo.prop_lighting.size();
            scene->portal_data = geo.portal_data;
            scene->margins = prop_margin;
            scene->epoch = margin_epoch;
            scene->items = grid_items;
            scene->start = grid_start;
            scene->bounds = grid_bounds;
            scene->selected = grid_selected;
            scene->fade = grid_fade;
            scene->slots.clear();
            scene->slots.reserve(prop_slots.size());
            for (auto *model : prop_slots)
            {
                if (model)
                    scene->slots.emplace_back(
                        CullModel{model->lod_count, model->lod_by_distance, model->lod_switch, model->lod_triangles});
                else
                    scene->slots.emplace_back();
            }
            auto previous = std::exchange(cull_scene, std::move(scene));
            front_is_pack = false; // whatever the front holds was packed from an earlier scene
            repack = !diff || !patch_all_props(*previous, changed, effects.hide_props, probes);
            retired_scene = std::move(previous);
        }
        if (rebuild || prop_quality != quality)
        {
            if ((rebuild && repack) || (!rebuild && front_area.universal) || prop_quality[9] != quality[9] ||
                prop_quality[13] != quality[13])
            {
                StallTimer t{"cull:pack-all"};
                pack_all_props(effects.hide_props, probes);
            }
            ++cull_generation;
            have_front = false;
            prop_quality = quality;
            prop_dirty = prop_appended = prop_transform_pending = false;
            prop_cull_serial = geo.prop_serial;
            prop_sky_serial = geo.sky_props_serial;
        }
        auto publish = [&](CullResult &result) {
            const bool restore_all = have_front && front_area.universal;
            const bool retain =
                have_front && front_area.travel > 0 && result.area.travel == 0 && !result.area.universal;
            // all_props_fresh: all_props holds the latest full pack (patchable); it travels with the pack's buffers.
            const bool publishing_pack = &result == &all_props && all_props_fresh, front_was_pack = front_is_pack;
            commit_prop_cull(result);
            have_front = true;
            front_is_pack = publishing_pack;
            if (restore_all)
            {
                std::swap(all_props, result);
                all_props_fresh = have_front && front_was_pack;
            }
            else
            {
                if (&result == &all_props)
                    all_props_fresh = false;
                if (retain)
                    std::swap(guard, result);
            }
            std::copy_n(p, 24, prop_camera.begin());
        };
        /* packaged_task futures never join on destruction. Poll before touching
     the output and discard completions from a previous scene or quality. */
        if (prop_job.valid() && prop_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            spare = prop_job.get();
            if (spare.generation == cull_generation && spare.area.covers(cam) && (!spare.area.occluded || prop_occ_gen))
            {
                if (spare.area.travel > 0 && have_front && !prop_async_last && front_area.covers(cam))
                    std::swap(guard, spare);
                else if (spare.area.travel > 0 || !moving)
                    publish(spare);
            }
        }
        auto valid_front = [&] {
            return have_front && front_area.covers(cam) && (!front_area.occluded || prop_occ_gen);
        };
        const bool reserve_ready = guard.generation == cull_generation && guard.area.covers(cam);
        if (!valid_front() && reserve_ready)
        {
            publish(guard);
            guard.generation = 0;
        }
        const bool covered = valid_front();
        const bool exact = covered && !prop_async_last;
        const bool prepare_guard = exact && !reserve_ready && !cam.custom;
        if (exact && !prepare_guard && !prop_occ_pending && !gizmo_transform.active)
            return;
        if (covered && prop_job.valid() && !cam.custom)
            return;
        /* Small moves inside the inner quarter need neither a job nor an upload. */
        if (moving && covered && front_area.travel > 0)
        {
            auto inner = front_area;
            inner.travel *= .25;
            inner.rotation *= .25;
            if (inner.covers(cam))
                return;
        }
        const bool recenter = covered && front_area.travel > 0 && !moving && !Coverage{front_area.camera}.covers(cam);
        const bool bootstrap = cam.custom || (!covered && !moving);
        const bool widen = !cam.custom && (moving || !covered || front_area.universal || recenter || prepare_guard);
        const double step = length(cam.eye - previous.eye);
        const double turn = length(cam.forward() - previous.forward()) + length(cam.right() - previous.right());
        const double travel = widen ? std::max(128., first_view ? 0. : step * 4) : 0.;
        const double angle = widen ? std::clamp(first_view ? 0. : turn * 3, .105, 2.83) : 0.;
        auto occ = prop_occ_view;
        std::vector<float> depth_copy;
        if ((bootstrap || !widen) && occ.depth)
            depth_copy.assign(occ.depth, occ.depth + std::size_t(occ.width) * occ.height);
        occ.depth = nullptr;
        occ.pad += 16;
        auto run = [scene = cull_scene, cam, w, h, effects, probes, occ, depth_copy = std::move(depth_copy),
                    prop_occ_gen = prop_occ_gen](PropCullOut &out, const Coverage &area) {
            const double move_pad = area.travel, rotation = area.rotation;
            const bool motion = move_pad > 0;
            const auto &geo = *scene;
            const auto &prop_slots = geo.slots;
            const auto &prop_margin = geo.margins;
            const auto &grid_start = geo.start;
            const auto &grid_items = geo.items;
            const auto &grid_selected = geo.selected;
            const auto &grid_bounds = geo.bounds;
            const auto &grid_fade = geo.fade;
            const auto margin_epoch = geo.epoch;
            auto prop_occ_view = occ;
            prop_occ_view.depth = motion || depth_copy.empty() ? nullptr : depth_copy.data();
            out.t = {};
            out.t[0] = out.t[1] = cull_clock::now();
            auto &pc = out.portals;
            const bool solve = effects.culling && !cam.custom && geo.portal_data;
            if (!solve)
            {
                pc.mask.data.reset();
                pc.mask.origin = map::portal::none;
            }
            pc.rejected = 0;
            pc.margin_epoch = margin_epoch;
            auto &cull_t = out.t;
            auto &prop_list = out.list;
            auto &prop_counts = out.counts;
            auto &prop_offsets = out.offsets;
            auto &prop_upload = out.upload;
            auto &prop_upload_source = out.source;
            auto &prop_upload_slot = out.upload_slot;
            auto &prop_cb_records = out.cb;
            auto &prop_triangles = out.triangles;
            auto &prop_visible = out.visible;
            const auto models = prop_slots.size(), buckets = models * kPropLods;
            prop_counts.assign(buckets, 0);
            out.mirrored.assign(buckets, 0);
            prop_offsets.assign(buckets, 0);
            prop_triangles = 0;
            prop_cb_records.resize(1);
            /* Keep the synchronous planes. A rotation changes signed distance by at most rotation * range. */
            const double turn_pad = .1222, shift = 32.;
            auto widen = [turn_pad](double scale) {
                const double half = std::atan(1 / std::max(1e-6, scale));
                return 1 / std::tan(std::min(half + turn_pad, 1.55));
            };
            const Vec3 eye = cam.eye, forward = cam.forward(),
                       right = cam.right() * widen(cam.projection_scale * double(h) / std::max(1u, w)),
                       up = cam.up() * widen(cam.projection_scale);
            const Vec3 cull_eye = eye - forward * shift;
            const Vec3 planes[4] = {forward + right, forward - right, forward + up, forward - up};
            double plane_lengths[4];
            for (unsigned i = 0; i < 4; ++i)
                plane_lengths[i] = length(planes[i]);
            const double max_distance = std::min<double>(
                effects.render_distance, effects.prop_distance > 0 ? effects.prop_distance : effects.render_distance);
            const double pixel_scale = double(cam.projection_scale) * h,
                         min_pixels = std::max(0.f, effects.prop_min_pixels);
            /* Retail fade reach factor: (1+model_fadeRangeFraction 0.1)^2*0.99607843+0.003921569, times the view zoom
             * V^2 (horizontal 1/tan(fov/2), never below 1). */
            static const double fade_test_scale = [] {
                const char *v = rsr::env_setting("RSR_PROP_FADE_SCALE");
                return v && *v ? std::max(.01, std::atof(v)) : 1.;
            }();
            static const bool gather_test = [] {
                const char *v = rsr::env_setting("RSR_PROP_GATHER");
                return !(v && *v == '0');
            }(); /* diagnostics only */
            const double fade_zoom = std::max(1., double(cam.projection_scale) * double(h) / std::max(1u, w)),
                         fade_reach = (1.21 * .99607843 + .003921569) * fade_zoom * fade_zoom * fade_test_scale *
                                      fade_test_scale,
                         gather_scale = gather_test ? 1. / (5. * 2500. * fade_zoom) : 0.;
            const bool displacement = effects.native_shaders && effects.vertex_displacement;
            const double lod_pixels = std::max(1.f, effects.lod_pixels);
            static const bool prop_lod_enabled = [] {
                const char *v = rsr::env_setting("RSR_PROP_LOD");
                return !v || std::atoi(v) != 0;
            }();
            // Returns the LOD level, or -1 when culled.
            auto classify = [&](std::uint32_t index, const PropInstance &prop, const CullModel &gpu,
                                float &squared_out) -> int {
                if (!prop.selected && effects.hide_props)
                    return -1;
                const Vec3 relative{prop.sphere[0] - eye.x, prop.sphere[1] - eye.y,
                                    prop.sphere[2] -
                                        eye.z}; /* vertex displacement moves vertices up to the material's max extent:
                                                   every visibility test uses the inflated sphere */
                const double margin = !prop.selected && displacement && prop.model < prop_margin.size()
                                          ? double(prop_margin[prop.model])
                                          : 0.;
                const double radius = double(prop.sphere[3]) + margin;
                const double squared = dot(relative, relative);
                squared_out = float(squared);
                const double drift = motion ? move_pad + rotation * std::sqrt(squared) + .001 : 0.;
                /* Retail fade reject: distance^2 * 1/(V^2 * ((1+model_fadeRangeFraction)^2*.996+.004))
                 * >= fade^2; V (view zoom) >= 1 here. */
                if (!prop.selected && effects.prop_fade && prop.fade_squared > 0)
                {
                    const double d = std::max(0., std::sqrt(squared) - move_pad);
                    if (d * d > double(prop.fade_squared) * fade_reach)
                        return -1;
                    /* Size-weighted gather reject: d^2 * weight / (staticProp_gather_size_weight 5 *
                     * staticProp_max_scaled_dist 2500 * V) >= 1. */
                    if (d * d * double(prop.gather_inv) * gather_scale >= 1)
                        return -1;
                }
                if (!prop.selected)
                {
                    const double reach = max_distance + radius + move_pad;
                    if (squared > reach * reach)
                        return -1;
                }
                const double z = dot(relative, forward);
                if (!prop.selected)
                {
                    if (effects.culling)
                    {
                        const Vec3 shifted = relative + forward * shift;
                        if (dot(shifted, forward) < -radius - drift)
                            return -1;
                        for (unsigned i = 0; i < 4; ++i)
                            if (dot(shifted, planes[i]) < -(radius + drift) * plane_lengths[i])
                                return -1;
                    }
                    if (const double zc = z - drift;
                        min_pixels > 0 && zc > radius && radius * pixel_scale / zc < min_pixels)
                        return -1;
                    if (prop_occ_view.depth && prop_occ_view.hidden(prop.sphere.data(), radius + move_pad))
                        return -1;
                }
                if (!prop_lod_enabled || !effects.model_lod || gpu.lod_count < 2 || prop.selected)
                    return 0;
                double level;
                if (gpu.lod_by_distance)
                { /* Retail static-prop LOD: distance/scale against 13.8 * max(0.6,r_lod_switch_scale 1)
                   * V * switch, V = view zoom (>= 1) */
                    static const double lod_switch_scale = [] {
                        const char *v = rsr::env_setting("RSR_LOD_SWITCH_SCALE");
                        return std::max(.6, v && *v ? std::atof(v) : 2.);
                    }(); /* r_lod_switch_scale: 2 is the game's highest Model Detail setting (videoconfig
                            setting.r_lod_switch_scale) */
                    const double metric =
                        std::max(0., std::sqrt(squared) - move_pad) /
                        (13.8 * lod_switch_scale * fade_zoom * std::sqrt(std::max(1e-6, double(prop.scale_squared))));
                    unsigned l = 0;
                    while (l + 1 < gpu.lod_count && metric >= gpu.lod_switch[l + 1])
                        ++l;
                    level = double(l) + effects.lod_bias;
                }
                else
                {
                    const double screen = radius * pixel_scale / std::max(.01, z - drift);
                    level = std::floor(std::log2(std::max(1., lod_pixels / std::max(screen, .001)))) + effects.lod_bias;
                }
                return int(std::clamp(level, 0., double(gpu.lod_count - 1)));
            };
            prop_list.clear();
            // Whole grid cells are rejected by distance/frustum (unless they hold a selected prop); surviving cells are
            // classified per instance in parallel, in fixed cell ranges so the merged order is deterministic.
            double margin_max = 0;
            if (displacement)
                for (float m : prop_margin)
                    margin_max = std::max(margin_max, double(m));
            auto cell_visible = [&](std::size_t c) -> bool {
                if (grid_start[c] == grid_start[c + 1])
                    return false;
                if (grid_selected[c])
                    return true;
                if (effects.hide_props)
                    return false;
                const auto &b = grid_bounds[c];
                const Vec3 low{b[0], b[1], b[2]}, high{b[3], b[4], b[5]};
                const Vec3 gap{std::max({low.x - eye.x, eye.x - high.x, 0.}),
                               std::max({low.y - eye.y, eye.y - high.y, 0.}),
                               std::max({low.z - eye.z, eye.z - high.z, 0.})};
                if (const double reach = max_distance + move_pad + margin_max; dot(gap, gap) > reach * reach)
                    return false;
                /* whole cell beyond every member's retail fade reach (members are tested by sphere centre, which is
                 * never nearer than the cell box) */
                if (effects.prop_fade && c < grid_fade.size() && grid_fade[c] > 0)
                {
                    const double d = std::max(0., std::sqrt(dot(gap, gap)) - move_pad);
                    if (d * d > double(grid_fade[c]) * fade_reach)
                        return false;
                }
                if (!effects.culling)
                    return true;
                const Vec3 center = (low + high) * .5 - cull_eye, extent = (high - low) * .5;
                const double pad =
                    margin_max + (motion ? move_pad + rotation * (length(center) + length(extent) + shift) + .001 : 0.);
                auto outside = [&](Vec3 n, double length_n) {
                    return dot(center, n) + extent.x * std::abs(n.x) + extent.y * std::abs(n.y) +
                               extent.z * std::abs(n.z) <
                           -pad * length_n - .001;
                };
                if (outside(forward, 1))
                    return false;
                for (unsigned i = 0; i < 4; ++i)
                    if (outside(planes[i], plane_lengths[i]))
                        return false;
                return true;
            };
            const std::size_t cells = grid_bounds.size();
            const std::size_t parts =
                std::clamp<std::size_t>(geo.props.size() / 16384, 1, std::max(1u, std::thread::hardware_concurrency()));
            std::vector<std::vector<VisibleProp>> part_lists(parts);
            parallel_ranges(parts + solve, 1, [&](std::size_t pb, std::size_t pe) {
                for (std::size_t part = pb; part < pe; ++part)
                {
                    if (part == parts)
                    {
                        pc.mask.compute(geo.portal_data, portal_view(cam, w, h));
                        continue;
                    }
                    auto &out = part_lists[part];
                    const std::size_t cb = cells * part / parts, ce = cells * (part + 1) / parts;
                    for (std::size_t c = cb; c < ce; ++c)
                    {
                        if (!cell_visible(c))
                            continue;
                        for (auto k = grid_start[c]; k < grid_start[c + 1]; ++k)
                        {
                            const std::uint32_t i = grid_items[k];
                            const auto &prop = geo.props[i];
                            if (prop.model >= models || !prop_slots[prop.model])
                                continue;
                            float squared = 0;
                            const int level = classify(i, prop, *prop_slots[prop.model], squared);
                            if (level < 0)
                                continue;
                            out.push_back({i, std::uint32_t(prop.model * kPropLods + unsigned(level)), squared});
                        }
                    }
                }
            });
            cull_t[2] = cull_clock::now();
            {
                std::size_t visible = 0;
                for (const auto &part : part_lists)
                    visible += part.size();
                prop_list.reserve(visible);
                for (const auto &part : part_lists)
                    prop_list.insert(prop_list.end(), part.begin(), part.end());
                /* staticProp_budget: 256 importance bins of sqrt(weight), at most 300 per bin (excess
      spills on), whole bins accepted until the budget is exceeded. Kept: the accepted count with the lowest weights
      (selected props weigh 0). 0 = unlimited (authoring). */
                /* Extra candidates can displace an exact budget winner. Only trim
      an exact view, after applying that view's own depth tests. */
                if (const std::size_t budget =
                        !motion && effects.prop_fade && effects.prop_budget >= 1 ? std::size_t(effects.prop_budget) : 0;
                    budget && prop_list.size() > budget)
                {
                    std::vector<float> weight(prop_list.size());
                    std::array<std::uint32_t, 256> bins{};
                    for (std::size_t k = 0; k < prop_list.size(); ++k)
                    {
                        const auto &prop = geo.props[prop_list[k].prop];
                        weight[k] = prop.selected
                                        ? 0.f
                                        : float(double(prop_list[k].distance) * double(prop.gather_inv) * gather_scale);
                        ++bins[std::min<std::size_t>(255, std::size_t(std::sqrt(std::max(0.f, weight[k])) * 256.f))];
                    }
                    std::size_t accepted = 0, carry = 0;
                    for (std::size_t b = 0; b < 256; ++b)
                    {
                        const std::size_t have = bins[b] + carry, take = std::min<std::size_t>(have, 300);
                        carry = have - take;
                        if (accepted + take > budget)
                            break;
                        accepted += take;
                    }
                    std::vector<float> sorted = weight;
                    std::nth_element(sorted.begin(), sorted.begin() + std::ptrdiff_t(accepted ? accepted - 1 : 0),
                                     sorted.end());
                    const float limit = accepted ? sorted[accepted - 1] : -1.f;
                    std::size_t at_limit = 0;
                    for (std::size_t k = 0; k < accepted; ++k)
                        if (sorted[k] == limit)
                            ++at_limit;
                    std::size_t kept = 0;
                    for (std::size_t k = 0; k < prop_list.size(); ++k)
                    {
                        const auto &prop = geo.props[prop_list[k].prop];
                        bool keep = prop.selected || weight[k] < limit;
                        if (!keep && weight[k] == limit && at_limit)
                        {
                            --at_limit;
                            keep = true;
                        }
                        if (keep)
                            prop_list[kept++] = prop_list[k];
                    }
                    prop_list.resize(kept);
                }
                out.demand.assign(buckets, 0.f);
                for (const auto &item : prop_list)
                {
                    ++prop_counts[item.bucket];
                    if (mirrored_rows(geo.props[item.prop].rows))
                        ++out.mirrored[item.bucket];
                    const double r = geo.props[item.prop].sphere[3];
                    const double v =
                        std::max(4096., 2 * r) / std::max(8., std::sqrt(double(item.distance)) - r - move_pad);
                    out.demand[item.bucket] = std::max(out.demand[item.bucket], float(v));
                }
                out.active_models.clear();
                for (std::size_t b = 0; b < buckets; ++b)
                    if (prop_counts[b] && (out.active_models.empty() || out.active_models.back() != b / kPropLods))
                        out.active_models.push_back(b / kPropLods);
            }
            const std::size_t total = prop_list.size();
            std::uint32_t running = 0;
            for (std::size_t b = 0; b < buckets; ++b)
            {
                prop_offsets[b] = running;
                running += prop_counts[b];
                if (prop_counts[b])
                    prop_triangles +=
                        std::uint64_t(prop_counts[b]) * prop_slots[b / kPropLods]->lod_triangles[b % kPropLods];
            }
            if (static const bool lod_trace = rsr::env_setting("RSR_LOD_TRACE") != nullptr; lod_trace)
            { /* ld: per-level submitted tris; dist=table-driven, pix=pixel heuristic, one=single-LOD models */
                std::uint64_t lv[kPropLods]{}, lod0 = 0, dist = 0, pix = 0, one = 0;
                for (std::size_t b = 0; b < buckets; ++b)
                    if (prop_counts[b])
                    {
                        const auto &g = *prop_slots[b / kPropLods];
                        const auto t = std::uint64_t(prop_counts[b]) * g.lod_triangles[b % kPropLods];
                        lv[b % kPropLods] += t;
                        lod0 += std::uint64_t(prop_counts[b]) * g.lod_triangles[0];
                        (g.lod_count < 2 ? one : g.lod_by_distance ? dist : pix) += t;
                    }
                std::fprintf(stderr,
                             "[lod] tris=%llu lod0eq=%llu L0..3=%llu %llu %llu %llu dist=%llu pix=%llu one=%llu\n",
                             (unsigned long long)prop_triangles, (unsigned long long)lod0, (unsigned long long)lv[0],
                             (unsigned long long)lv[1], (unsigned long long)lv[2], (unsigned long long)lv[3],
                             (unsigned long long)dist, (unsigned long long)pix, (unsigned long long)one);
            }
            cull_t[3] = cull_clock::now();
            prop_upload.resize(total);
            prop_upload_source.resize(total);
            prop_upload_slot.resize(total);
            prop_visible = total;
            if (rsr::env_setting("RSR_PROP_OCCLUSION_TRACE"))
                std::fprintf(stderr, "prop-cull: visible %zu tris %llu occlusion-gen %llu\n", total,
                             (unsigned long long)prop_triangles, (unsigned long long)prop_occ_gen);
            // Stable counting scatter. The GPU and the exact b3 fallback share the same global slot.
            // Transform edits preserve that slot and sync_prop_lighting updates its contents in place.
            // Each bucket holds its normal instances first, then its mirrored ones (mirrored_rows), in list order.
            std::vector<std::uint32_t> position(total), cursor(prop_offsets), mirror_cursor(prop_offsets);
            for (std::size_t b = 0; b < buckets; ++b)
                mirror_cursor[b] += prop_counts[b] - out.mirrored[b];
            for (std::size_t k = 0; k < total; ++k)
                position[k] =
                    (mirrored_rows(geo.props[prop_list[k].prop].rows) ? mirror_cursor : cursor)[prop_list[k].bucket]++;
            parallel_ranges(total, 4096, [&](std::size_t begin, std::size_t end) {
                for (auto k = begin; k < end; ++k)
                {
                    const auto at = position[k], source = prop_list[k].prop;
                    const auto &prop = geo.props[source];
                    const auto slot = probes && prop.lighting < geo.lights ? prop.lighting : 0u;
                    prop_upload_source[at] = source;
                    prop_upload_slot[at] = slot;
                    prop_upload[at] = {prop.rows, {prop.selected ? 1.f : 0.f, std::bit_cast<float>(slot), 0, 0}};
                }
            });
            // Filter after budget selection. Keep the original bucket order and
            // translucent sort keys. Only mixed buckets with holes need a second run.
            if (pc.mask.origin != map::portal::none)
            {
                pc.counts = prop_counts;
                pc.mirrored = out.mirrored;
                pc.offsets = prop_offsets;

                for (std::size_t bucket = 0; bucket < buckets; ++bucket)
                {
                    const auto count = prop_counts[bucket], first = prop_offsets[bucket];
                    if (!count || (displacement && bucket / kPropLods < prop_margin.size() &&
                                   prop_margin[bucket / kPropLods] > 0))
                        continue;
                    std::uint32_t kept = 0, kept_mirrored = 0, begin = first;
                    const auto mirror_first = first + count - out.mirrored[bucket];
                    bool copied = false;
                    for (auto at = first; at < first + count; ++at)
                    {
                        const auto &prop = geo.props[prop_upload_source[at]];
                        if (!prop.selected && pc.mask.hidden(prop.portal_id))
                        {
                            ++pc.rejected;
                            continue;
                        }
                        if (!kept)
                            begin = at;
                        if (!copied && at != begin + kept)
                        {
                            const auto old = begin;
                            begin = std::uint32_t(prop_upload.size());
                            copied = true;
                            for (auto j = old; j < old + kept; ++j)
                            {
                                prop_upload.push_back(prop_upload[j]);
                                prop_upload_slot.push_back(prop_upload_slot[j]);
                            }
                        }
                        if (copied)
                        {
                            prop_upload.push_back(prop_upload[at]);
                            prop_upload_slot.push_back(prop_upload_slot[at]);
                        }
                        ++kept;
                        if (at >= mirror_first)
                            ++kept_mirrored;
                    }
                    pc.counts[bucket] = kept;
                    pc.mirrored[bucket] = kept_mirrored;
                    pc.offsets[bucket] = begin;
                }
            }
            cull_t[4] = cull_clock::now();
        };
        /* A still first view or capture requires its exact image immediately.
     Prepare a separate reserve so the first turn can reveal occluded props. */
        if (bootstrap)
        {
            spare.area = {cam, 0, 0, false, prop_occ_gen != 0};
            spare.generation = cull_generation;
            spare.data.async = false;
            run(spare.data, spare.area);
            publish(spare);
            prop_occ_pending = false;
            if (cam.custom)
                return;
        }
        else if (!covered)
        {
            StallTimer t{"cull:overflow"};
            publish(all_props);
        }
        if (prop_job.valid())
            return;
        if (!widen)
            prop_occ_pending = false;
        spare.area = {cam, travel, angle, false, !widen && prop_occ_gen != 0};
        spare.generation = cull_generation;
        auto task = std::make_shared<std::packaged_task<CullResult()>>(
            [run = std::move(run), result = std::move(spare)]() mutable {
                result.data.async = true;
                run(result.data, result.area);
                return std::move(result);
            });
        prop_job = task->get_future();
        RangePool::get().post([task] { (*task)(); });
    }

auto Canvas::probe_lit(const NativeShaderInfo &info) -> bool
{
        if (!prop_lighting_enabled || !prop_sky_cb || !context1)
        {
            static bool once = false;
            if (!once && rsr::env_setting("RSR_PROBE_DEBUG"))
            {
                once = true;
                std::fprintf(stderr, "probe_lit gate enabled=%d table=%d ctx1=%d\n", int(prop_lighting_enabled),
                             int(bool(prop_sky_cb)), int(bool(context1)));
            }
            return false;
        }
        auto [it, added] = prop_lighting_ps.try_emplace(&info, false);
        if (!added)
            return it->second;
        static const std::pair<const char *, unsigned> expected[] = {
            {"c_modelInst.objectToCameraRelative", 0},
            {"c_modelInst.objectToCameraRelativePrevFrame", 48},
            {"c_modelInst.diffuseModulation", 96},
            {"c_modelInst.foliageIDcubemapID", 112},
            {"c_modelInst.lightmapID", 116},
            {"c_modelInst.materialFrame", 120},
            {"c_modelInst.dualColorMask", 124},
            {"c_modelInst.lighting.ambientSH", 128},
            {"c_modelInst.lighting.skyDir", 176},
            {"c_modelInst.lighting.packedSunData", 188},
            {"c_modelInst.lighting.packedLightData", 192},
            // Older FXC layout: plain cubemapID at 112 (the record packs foliageID 0 in the high bits, so the value is
            // the cubemap ID) and float4 skyDirSunVis at 176 (record sky_dir xyz at 176, packed_sun as float at 188 =
            // .w).
            {"c_modelInst.cubemapID", 112},
            {"c_modelInst.lighting.skyDirSunVis", 176},
            {"c_modelInst.unused", 120}};
        bool ok = false;
        for (const auto &b : info.buffers)
        {
            if (b.slot != 3)
                continue;
            if (b.name != "CBufModelInstance" || b.size > 256)
            {
                ok = false;
                break;
            }
            bool sh = false, valid = true;
            for (const auto &v : b.variables)
            {
                bool known = false;
                for (const auto &[name, offset] : expected)
                    if (v.name == name)
                    {
                        known = v.offset == offset;
                        break;
                    }
                valid &= known;
                sh |= v.name == "c_modelInst.lighting.ambientSH";
            }
            ok = valid && sh;
            if (!ok && rsr::env_setting("RSR_PROBE_DEBUG"))
            {
                std::fprintf(stderr, "probe_lit reject %s size=%u:", b.name.c_str(), unsigned(b.size));
                for (const auto &v : b.variables)
                    std::fprintf(stderr, " %s@%u", v.name.c_str(), unsigned(v.offset));
                std::fprintf(stderr, "\n");
            }
        }
        return it->second = ok;
    }

void Canvas::sync_prop_lighting(const Geometry &geo, const ViewEffects &effects)
{
        StallTimer stall_timer{"prop-lighting"};
        if (!prop_lighting_checked)
        {
            prop_lighting_checked = true;
            D3D11_FEATURE_DATA_D3D11_OPTIONS options{};
            if (SUCCEEDED(device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &options, sizeof options)) &&
                options.ConstantBufferOffsetting)
            {
                context.As(&context1);
                prop_cb_partial = options.ConstantBufferPartialUpdate;
            }
        }
        prop_lighting_enabled =
            context1 && effects.native_shaders && effects.probe_lighting && geo.prop_lighting.size() > 1;
        if (!prop_lighting_enabled)
            return;
        const std::size_t n = geo.prop_lighting.size();
        /* prop_serial / prop_transform_serial are globally unique: equal serials mean identical records. A streamed
      append (prop_append_from_serial) only adds records, so only the partial last page and later ones are dropped. */
        if (prop_pages_serial != geo.prop_serial || prop_pages_tserial != geo.prop_transform_serial ||
            n < prop_pages_records)
        {
            const bool append = prop_pages_tserial == geo.prop_transform_serial && geo.prop_append_from_serial &&
                                geo.prop_append_from_serial == prop_pages_serial && n >= prop_pages_records;
            /* transform-only edit from the serial these pages hold: only the moved props' records changed (map_editor
       transform updates rewrite exactly those), so only their pages are rebuilt */
            const bool moved_only = prop_pages_serial == geo.prop_serial && n == prop_pages_records &&
                                    prop_pages_tserial != geo.prop_transform_serial &&
                                    geo.prop_transform_from == prop_pages_tserial;
            if (append)
            {
                for (std::size_t page = prop_pages_records >> kPropPageShift; page < prop_pages.size(); ++page)
                    prop_pages[page].Reset();
            }
            else if (moved_only)
            { /* indexed record table: rewrite each moved record in resident pages */
                for (const auto slot : geo.prop_moved)
                    if (slot < geo.props.size())
                    {
                        const std::uint32_t record = geo.props[slot].lighting;
                        if (record && record < prop_records_uploaded)
                        {
                            const D3D11_BOX box{UINT(record * sizeof(map::ModelInstanceGpu)),       0, 0,
                                                UINT((record + 1) * sizeof(map::ModelInstanceGpu)), 1, 1};
                            context->UpdateSubresource(prop_records.Get(), 0, &box, &geo.prop_lighting[record], 0, 0);
                        }
                    }
                for (const auto slot : geo.prop_moved)
                    if (slot < geo.props.size())
                    {
                        const std::uint32_t record = geo.props[slot].lighting;
                        const std::size_t page = std::size_t(record) >> kPropPageShift;
                        if (!record || page >= prop_pages.size() || !prop_pages[page])
                            continue;
                        /* D3D11.1 partial constant-buffer update: rewrite just this 256-byte record; otherwise rebuild
                         * the page on next use */
                        if (prop_cb_partial)
                        {
                            const UINT at =
                                UINT((record & ((1u << kPropPageShift) - 1)) * sizeof(map::ModelInstanceGpu));
                            const D3D11_BOX box{at, 0, 0, at + UINT(sizeof(map::ModelInstanceGpu)), 1, 1};
                            context->UpdateSubresource(prop_pages[page].Get(), 0, &box, &geo.prop_lighting[record], 0,
                                                       0);
                        }
                        else
                            prop_pages[page].Reset();
                    }
            }
            else
            {
                prop_pages.clear();
                prop_records_uploaded = 0;
                /* A replaced prop set (another map, a rebuilt scene) is uploaded from scratch, so its record buffer is
                 * sized for it as on a fresh load (a smaller set after a larger one does not keep the larger buffer).
                 * prop_records_ready recreates it before any draw reads it. */
                prop_records.Reset();
                prop_records_srv.Reset();
                prop_records_capacity = 0;
            }
            prop_pages_serial = geo.prop_serial;
            prop_pages_tserial = geo.prop_transform_serial;
        }
        prop_pages_records = n;
        prop_pages.resize((n + (std::size_t(1) << kPropPageShift) - 1) >> kPropPageShift);
        prop_pages_src = &geo;
        if (!prop_sky_cb || prop_lighting_built_sky != prop_lighting_sky)
        {
            map::ModelInstanceGpu d{};
            // Same values the engine's global CBufModelInstance fill uses (map_native_engine.cpp).
            d.rows[0] = d.rows[5] = d.rows[10] = 1;
            std::copy(std::begin(d.rows), std::end(d.rows), d.prev);
            for (auto &c : d.diffuse_modulation)
                c = 1;
            for (unsigned k = 0; k < 3; ++k)
                d.sh[k][3] = prop_lighting_sky[k];
            d.packed_sun = std::bit_cast<std::uint32_t>(1.f);
            d.lightmap_id = -1;
            if (!prop_sky_cb)
            {
                D3D11_BUFFER_DESC desc{};
                desc.ByteWidth = UINT(sizeof(map::ModelInstanceGpu));
                desc.Usage = D3D11_USAGE_DEFAULT;
                desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA init{&d, 0, 0};
                if (FAILED(device->CreateBuffer(&desc, &init, &prop_sky_cb)))
                {
                    prop_sky_cb.Reset();
                    prop_lighting_enabled = false;
                    return;
                }
            }
            else
                context->UpdateSubresource(prop_sky_cb.Get(), 0, nullptr, &d, 0, 0);
            prop_lighting_built_sky = prop_lighting_sky;
            prop_sky_record = d;
            if (prop_records_uploaded)
            {
                const D3D11_BOX sky{0, 0, 0, UINT(sizeof(map::ModelInstanceGpu)), 1, 1};
                context->UpdateSubresource(prop_records.Get(), 0, &sky, &d, 0, 0);
            }
        }
        prop_lighting_records = n;
        prop_cb_dirty = false;
    }

auto Canvas::prop_lighting_page(std::uint32_t slot) -> ID3D11Buffer *
{
        const std::size_t page = slot >> kPropPageShift;
        if (!slot || page >= prop_pages.size() || !prop_pages_src)
            return nullptr;
        auto &cb = prop_pages[page];
        if (!cb)
        {
            StallTimer t{"prop-lighting-page"};
            const std::size_t first = page << kPropPageShift;
            if (first >= prop_pages_src->prop_lighting.size())
                return nullptr;
            const std::size_t count =
                std::min<std::size_t>(std::size_t(1) << kPropPageShift, prop_pages_src->prop_lighting.size() - first);
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth = UINT(count * sizeof(map::ModelInstanceGpu));
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            D3D11_SUBRESOURCE_DATA init{prop_pages_src->prop_lighting.data() + first, 0, 0};
            if (FAILED(device->CreateBuffer(&desc, &init, &cb)))
            {
                cb.Reset();
                return nullptr;
            }
        }
        return cb.Get();
    }

auto Canvas::prop_indexed_enabled() -> bool
{
        static const bool on = [] {
            const char *v = rsr::env_setting("RSR_PROP_INDEXED");
            return !v || *v != '0';
        }();
        return on;
    }

auto Canvas::prop_records_reserve(std::size_t n) -> bool
{
        if (prop_records && n <= prop_records_capacity)
            return true;
        const std::size_t page = std::size_t(1) << kPropPageShift;
        std::size_t cap = std::max(n, prop_records_capacity + prop_records_capacity / 2);
        cap = (cap + page - 1) / page * page;
        if (!cap || cap * sizeof(map::ModelInstanceGpu) > (std::size_t(1) << 31))
            return false;
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = UINT(cap * sizeof(map::ModelInstanceGpu));
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        d.StructureByteStride = sizeof(map::ModelInstanceGpu);
        ComPtr<ID3D11Buffer> b;
        ComPtr<ID3D11ShaderResourceView> v;
        if (FAILED(device->CreateBuffer(&d, nullptr, &b)))
            return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_UNKNOWN;
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        sd.Buffer.FirstElement = 0;
        sd.Buffer.NumElements = UINT(cap);
        if (FAILED(device->CreateShaderResourceView(b.Get(), &sd, &v)))
            return false;
        if (prop_records_uploaded)
        {
            const D3D11_BOX prefix{0, 0, 0, UINT(prop_records_uploaded * sizeof(map::ModelInstanceGpu)), 1, 1};
            context->CopySubresourceRegion(b.Get(), 0, 0, 0, 0, prop_records.Get(), 0, &prefix);
        }
        prop_records = std::move(b);
        prop_records_srv = std::move(v);
        prop_records_capacity = cap;
        return true;
    }

auto Canvas::prop_records_ready() -> bool
{
        if (!prop_indexed_enabled() || !prop_lighting_enabled || !prop_pages_src ||
            !prop_records_reserve(prop_pages_records))
            return false;
        if (prop_records_uploaded == prop_pages_records)
            return true;
        const auto &src = prop_pages_src->prop_lighting;
        if (src.size() != prop_pages_records || src.empty())
            return false;
        constexpr UINT stride = sizeof(map::ModelInstanceGpu);
        if (!prop_records_uploaded)
        {
            const D3D11_BOX sky{0, 0, 0, stride, 1, 1};
            context->UpdateSubresource(prop_records.Get(), 0, &sky, &prop_sky_record, 0, 0);
            prop_records_uploaded = 1;
        }
        if (prop_records_uploaded < src.size())
        {
            const D3D11_BOX tail{UINT(prop_records_uploaded * stride), 0, 0, UINT(src.size() * stride), 1, 1};
            context->UpdateSubresource(prop_records.Get(), 0, &tail, src.data() + prop_records_uploaded, 0, 0);
            prop_records_uploaded = src.size();
        }
        return true;
    }

void Canvas::sun_caster_sphere(const Geometry &geo, std::uint64_t stamp)
{
        if (stamp == sun_sphere_stamp)
            return;
        sun_sphere_stamp = stamp;
        sun_sphere_radius = 0;
        bool any = false;
        Vec3 low{}, high{};
        for (const auto &b : geo.object_bounds)
            for (const Vec3 p : {b.minimum, b.maximum})
            {
                if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                    continue;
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
            }
        if (any)
        {
            sun_sphere_center = (low + high) * .5;
            sun_sphere_radius = length(high - low) * .5;
        }
    }

void Canvas::play_props(const Geometry &geo)
{
        bool any = false;
        for (const auto m : active_models)
            if (const auto *slot = m < prop_slots.size() ? prop_slots[m] : nullptr; slot && slot->rig && slot->vertices)
            {
                any = true;
                prop_player.show(slot->rig, slot->vertices.Get(), slot->tangents.Get());
            }
        prop_player.finish(device.Get(), context.Get());
        if (!any || !prop_player.moved())
            return;
        if (moving_serial != geo.prop_serial)
        {
            moving_serial = geo.prop_serial;
            moving_props.clear();
            std::vector<char> moves(geo.prop_models.size());
            for (std::size_t m = 0; m < moves.size(); ++m)
                moves[m] = map::animated::rig_of(geo.prop_models[m].get()) != nullptr;
            std::mutex gather;
            std::vector<std::size_t> starts;
            constexpr std::size_t batch = 8192;
            for (std::size_t i = 0; i < geo.props.size(); i += batch)
                starts.push_back(i);
            std::for_each(std::execution::par, starts.begin(), starts.end(), [&](std::size_t first) {
                for (auto i = first; i < std::min(geo.props.size(), first + batch); ++i)
                {
                    if (const auto m = geo.props[i].model; m < moves.size() && moves[m])
                    {
                        std::lock_guard lock(gather);
                        moving_props.push_back(std::uint32_t(i));
                    }
                }
            });
        }
        for (const auto i : moving_props)
        {
            const auto &prop = geo.props[i];
            const auto *slot = prop.model < prop_slots.size() ? prop_slots[prop.model] : nullptr;
            if (const float step = slot ? prop_player.step(slot->rig.get()) : 0.f; step > 0)
                sun_movers.push_back({{prop.sphere[0], prop.sphere[1], prop.sphere[2]},
                                      prop.sphere[3],
                                      step * std::sqrt(double(prop.scale_squared))});
        }
    }

auto Canvas::sun_caster_stamp(const Geometry &geo) const -> std::uint64_t
{
        std::uint64_t loaded = 0;
        for (const auto *s : prop_slots)
            loaded += s != nullptr;
        std::uint64_t h = shadow_geometry_stamp;
        for (const std::uint64_t v : {binding_serial, prop_binding_catalog, geo.prop_serial, geo.prop_transform_serial,
                                      loaded, std::uint64_t(geo.props.size())})
            h = (h ^ v) * 0x100000001b3ull + 0x9e3779b97f4a7c15ull;
        return h;
    }

void Canvas::render_sun_cascades(const Geometry &geo, const Camera &cam, const ViewEffects &effects)
{
        if (sun_todo.empty() || !sun_cascades)
            return;
        StallTimer stall_timer{"sun-cascades"};
        const auto t0 = std::chrono::steady_clock::now();
        update_bindings();
        if (sun_ranges_geometry != shadow_geometry_stamp || sun_ranges_material != binding_serial)
        {
            sun_ranges.clear();
            for (std::size_t i = 0; i < chunks.size(); ++i)
                if (chunks[i].draw[3] == 0 && chunks[i].low[3] <= 0 && !chunk_materials[i].decal &&
                    !(chunk_bindings[i] && chunk_bindings[i]->decal))
                {
                    const auto &c = chunks[i];
                    sun_ranges.push_back({chunk_first(c),
                                          c.draw[1],
                                          UINT(chunk_page(c)),
                                          chunk_bindings[i],
                                          {c.low[0], c.low[1], c.low[2]},
                                          {c.high[0], c.high[1], c.high[2]},
                                          true});
                }
            sun_ranges_geometry = shadow_geometry_stamp;
            sun_ranges_material = binding_serial;
        }
        const std::size_t models = prop_slots.size(), buckets = models * kPropLods;
        const double fade_reach = 1.21 * .99607843 + .003921569;
        std::vector<std::uint32_t> counts, mirrored, offsets;
        std::vector<PropInstanceGpu> upload;
        using csm_clock = std::chrono::steady_clock;
        double csm_world_ms = 0, csm_pick_ms = 0, csm_draw_ms = 0;
        std::size_t csm_picked = 0, csm_draws = 0;
        const std::size_t cascade_count = sun_todo.size();
        using CasterPick = std::pair<std::uint32_t, std::uint32_t>; // {model*kPropLods+lod bucket, prop index}
        std::vector<std::vector<CasterPick>> cascade_picks(cascade_count);
        if (!geo.props.empty() && models && !effects.hide_props)
        { /* One pass over every prop for all cascades due this frame (distance, fade and LOD once per prop), split
             across the range pool. Each part keeps its picks in prop order and parts are joined in order, so every
             cascade's list equals the serial scan. */
            const auto tp = csm_clock::now();
            const std::size_t n = geo.props.size();
            const std::size_t parts =
                std::max<std::size_t>(1, std::min<std::size_t>(RangePool::get().workers() + 1, (n + 4095) / 4096));
            std::vector<std::vector<std::vector<CasterPick>>> part_picks(parts,
                                                                         std::vector<std::vector<CasterPick>>(cascade_count));
            parallel_ranges(parts, 1, [&](std::size_t p0, std::size_t p1) {
                for (auto part = p0; part < p1; ++part)
                {
                    auto &out = part_picks[part];
                    const auto end = std::uint32_t(n * (part + 1) / parts);
                    for (auto i = std::uint32_t(n * part / parts); i < end; ++i)
                    {
                        const auto &prop = geo.props[i];
                        if (prop.model >= models || !prop_slots[prop.model])
                            continue;
                        const Vec3 centre{prop.sphere[0], prop.sphere[1], prop.sphere[2]};
                        const Vec3 rel = centre - cam.eye;
                        const double squared = dot(rel, rel);
                        if (!prop.selected && effects.prop_fade && prop.fade_squared > 0 &&
                            squared > double(prop.fade_squared) * fade_reach)
                            continue;
                        std::uint32_t bucket = ~0u;
                        for (std::size_t ci = 0; ci < cascade_count; ++ci)
                        {
                            if (!sun_todo[ci].overlaps(centre, prop.sphere[3]))
                                continue;
                            if (bucket == ~0u)
                            {
                                const auto &gpu = *prop_slots[prop.model];
                                unsigned level = 0;
                                if (effects.model_lod && gpu.lod_count > 1 && gpu.lod_by_distance && !prop.selected)
                                {
                                    const double metric = std::sqrt(squared) /
                                                          (13.8 * std::sqrt(std::max(1e-6, double(prop.scale_squared))));
                                    while (level + 1 < gpu.lod_count && metric >= gpu.lod_switch[level + 1])
                                        ++level;
                                }
                                bucket = std::uint32_t(prop.model * kPropLods + level);
                            }
                            out[ci].push_back({bucket, i});
                        }
                    }
                }
            });
            for (std::size_t ci = 0; ci < cascade_count; ++ci)
            {
                std::size_t total = 0;
                for (const auto &part : part_picks)
                    total += part[ci].size();
                cascade_picks[ci].reserve(total);
                for (const auto &part : part_picks)
                    cascade_picks[ci].insert(cascade_picks[ci].end(), part[ci].begin(), part[ci].end());
                csm_picked += total;
            }
            csm_pick_ms = std::chrono::duration<double, std::milli>(csm_clock::now() - tp).count();
        }
        for (std::size_t ci = 0; ci < cascade_count; ++ci)
        {
            const auto &c = sun_todo[ci];
            const auto tw = csm_clock::now();
            sun_cascades->begin(c);
            if (!world.pages.empty() && !sun_ranges.empty())
                sun_cascades->draw_world(world_shadow_pages(), sizeof(Vertex), sun_ranges, c);
            const auto tp = csm_clock::now();
            csm_world_ms += std::chrono::duration<double, std::milli>(tp - tw).count();
            if (!geo.props.empty() && models && !effects.hide_props)
            {
                const auto &picked = cascade_picks[ci];
                counts.assign(buckets, 0);
                mirrored.assign(buckets, 0);
                for (const auto &[bucket, i] : picked)
                {
                    ++counts[bucket];
                    if (mirrored_rows(geo.props[i].rows))
                        ++mirrored[bucket];
                }
                const auto td = csm_clock::now();
                if (!picked.empty())
                {
                    offsets.assign(buckets + 1, 0);
                    for (std::size_t b = 0; b < buckets; ++b)
                        offsets[b + 1] = offsets[b] + counts[b];
                    upload.resize(picked.size());
                    { /* per bucket: normal casters, then mirrored ones */
                        std::vector<std::uint32_t> cursor(offsets.begin(), offsets.end() - 1), mirror_cursor(cursor);
                        for (std::size_t b = 0; b < buckets; ++b)
                            mirror_cursor[b] += counts[b] - mirrored[b];
                        for (const auto &[b, i] : picked)
                        {
                            auto &o = upload[(mirrored_rows(geo.props[i].rows) ? mirror_cursor : cursor)[b]++];
                            o.rows = geo.props[i].rows;
                            o.extra = {0, 0, 0, 0};
                        }
                    }
                    if (!sun_instances || sun_instances_capacity < upload.size())
                    {
                        sun_instances.Reset();
                        sun_instances_capacity = std::max<std::size_t>(upload.size() + upload.size() / 2, 4096);
                        D3D11_BUFFER_DESC d{};
                        d.ByteWidth = UINT(sun_instances_capacity * sizeof(PropInstanceGpu));
                        d.Usage = D3D11_USAGE_DYNAMIC;
                        d.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                        d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                        if (FAILED(device->CreateBuffer(&d, nullptr, &sun_instances)))
                        {
                            sun_instances.Reset();
                            sun_instances_capacity = 0;
                        }
                    }
                    D3D11_MAPPED_SUBRESOURCE m{};
                    if (sun_instances &&
                        SUCCEEDED(context->Map(sun_instances.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
                    {
                        std::memcpy(m.pData, upload.data(), upload.size() * sizeof(PropInstanceGpu));
                        context->Unmap(sun_instances.Get(), 0);
                        sun_cascades->bind_instanced(sizeof(Vertex));
                        sun_cascades->bind_material(nullptr);
                        const ModelMaterialBinding *bound = nullptr;
                        for (std::size_t b = 0; b < buckets; ++b)
                        {
                            if (!counts[b])
                                continue;
                            const auto *gpu = prop_slots[b / kPropLods];
                            const unsigned level = unsigned(b % kPropLods);
                            if (!gpu || level >= gpu->lod_count)
                                continue;
                            ID3D11Buffer *vb[2] = {gpu->vertices.Get(), sun_instances.Get()};
                            UINT strides[2] = {sizeof(Vertex), sizeof(PropInstanceGpu)}, offs[2] = {0, 0};
                            context->IASetVertexBuffers(0, 2, vb, strides, offs);
                            context->IASetIndexBuffer(gpu->indices.Get(), DXGI_FORMAT_R32_UINT, 0);
                            for (auto mi = gpu->lod_meshes[level]; mi < gpu->lod_meshes[level + 1]; ++mi)
                            {
                                const auto &mesh = gpu->meshes[mi];
                                if (mesh.pass != 0 || mesh.screen)
                                    continue;
                                const auto *mb = mesh.binding;
                                if (mb && (mb->transparent || mb->decal || mb->additive))
                                    continue;
                                const ModelMaterialBinding *want = mb && *mb && mb->alpha_tested ? mb : nullptr;
                                if (want != bound)
                                {
                                    sun_cascades->bind_material(want);
                                    bound = want;
                                }
                                for (unsigned side = 0; side < 2; ++side)
                                {
                                    const auto normal = counts[b] - mirrored[b], n = side ? mirrored[b] : normal;
                                    if (!n)
                                        continue;
                                    sun_cascades->set_cull(mb ? mb->cull : D3D11_CULL_BACK, side != 0);
                                    ++csm_draws;
                                    context->DrawIndexedInstanced(mesh.index_count, n, mesh.first_index, 0,
                                                                  offsets[b] + (side ? normal : 0u));
                                }
                            }
                        }
                    }
                }
                csm_draw_ms += std::chrono::duration<double, std::milli>(csm_clock::now() - td).count();
            }
        }
        sun_cascades->end();
        const std::size_t cascades_drawn = sun_todo.size();
        sun_todo.clear();
        if (static const bool log = rsr::env_setting("RSR_CSM_LOG") != nullptr; log)
        {
            const auto &s = sun_cascades->stats();
            std::uint64_t loaded = 0;
            for (const auto *ps : prop_slots)
                loaded += ps != nullptr;
            std::fprintf(
                stderr,
                "csm: geo %llu bind %llu cat %llx props %llu/%llu loaded %llu renders %llu/%llu/%llu cpu %.3f ms "
                "| cascades %zu world %.3f pick %.3f (%zu/%zu) draw %.3f (%zu calls)\n",
                (unsigned long long)shadow_geometry_stamp, (unsigned long long)binding_serial,
                (unsigned long long)prop_binding_catalog, (unsigned long long)geo.prop_serial,
                (unsigned long long)geo.prop_transform_serial, (unsigned long long)loaded,
                (unsigned long long)s.renders[0], (unsigned long long)s.renders[1], (unsigned long long)s.renders[2],
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), cascades_drawn,
                csm_world_ms, csm_pick_ms, csm_picked, geo.props.size(), csm_draw_ms, csm_draws);
        }
    }

auto Canvas::prop_probe_runs(std::size_t bucket, std::size_t first, std::uint32_t count) -> std::pair<std::uint32_t, std::uint32_t>
{
        if (prop_runs_serial != prop_list_serial)
        {
            prop_runs_serial = prop_list_serial;
            prop_runs.clear();
            prop_run_stamp.assign(prop_counts.size(), ~std::uint64_t{0});
            prop_run_range.resize(prop_counts.size());
        }
        if (bucket >= prop_run_stamp.size())
        {
            prop_run_stamp.resize(bucket + 1, ~std::uint64_t{0});
            prop_run_range.resize(bucket + 1);
        }
        if (prop_run_stamp[bucket] == prop_list_serial)
            return prop_run_range[bucket];
        const auto begin = std::uint32_t(prop_runs.size());
        for (std::uint32_t k = 0; k < count;)
        {
            const auto slot = prop_upload_slot[first + k];
            std::uint32_t e = k + 1;
            while (e < count && prop_upload_slot[first + e] == slot)
                ++e;
            prop_runs.push_back({slot, k, e});
            k = e;
        }
        prop_run_stamp[bucket] = prop_list_serial;
        return prop_run_range[bucket] = {begin, std::uint32_t(prop_runs.size())};
    }

void Canvas::set_partial_upload(const std::vector<std::pair<std::size_t, std::size_t>> *ranges)
{ partial_ranges = ranges; }

void Canvas::set_props_unchanged(bool unchanged)
{ props_unchanged = unchanged; }

auto Canvas::props_pending() const -> bool
{ /* only while still rendered: a hidden canvas (sky off / map without sky) never re-culls */
        const auto now = std::chrono::steady_clock::now();
        if (now - last_render > std::chrono::seconds(1))
            return false;
        return prop_job.valid() || prop_async_last ||
               prop_sync_partial && now - prop_sync_time < std::chrono::seconds(1);
    }

auto Canvas::native_pending() const -> bool
{
        return prop_job.valid() || prop_async_last || prop_sync_partial || (native_stages && native_stages->pending());
    }

auto Canvas::shaders_pending() const -> bool
{ return native_stages && native_stages->pending(); }

void Canvas::set_blend_overlay(MapBlendOverlay overlay)
{
    std::sort(overlay.ranges.begin(), overlay.ranges.end(),
              [](const auto &a, const auto &b) { return a.first < b.first; });
    blend_overlay = std::move(overlay);
}

void Canvas::set_gizmo_transform(const GizmoTransform &transform)
{ gizmo_transform = transform; }

auto Canvas::active_point_lights() const -> std::size_t
{ return light_active; }

auto Canvas::visible_props() const -> std::size_t
{ return prop_visible; }

auto Canvas::visible_prop_triangles() const -> std::uint64_t
{ return prop_triangles; }

auto Canvas::visible_chunk(const RenderChunk &chunk, const Camera &cam, unsigned height, Vec3 forward, Vec3 right, Vec3 up,
                       Vec3 drag, const ViewEffects &effects) const -> bool
{
        Vec3 low{chunk.low[0], chunk.low[1], chunk.low[2]}, high{chunk.high[0], chunk.high[1], chunk.high[2]};
        if (chunk.draw[2])
        {
            low = low + Vec3{std::min(drag.x, 0.), std::min(drag.y, 0.), std::min(drag.z, 0.)};
            high = high + Vec3{std::max(drag.x, 0.), std::max(drag.y, 0.), std::max(drag.z, 0.)};
        }
        Vec3 gap{std::max({low.x - cam.eye.x, cam.eye.x - high.x, 0.}),
                 std::max({low.y - cam.eye.y, cam.eye.y - high.y, 0.}),
                 std::max({low.z - cam.eye.z, cam.eye.z - high.z, 0.})};
        if (dot(gap, gap) > double(effects.render_distance) * effects.render_distance)
            return false;
        if (chunk.draw[2] && gizmo_transform.active)
        {
            double radius = 0;
            for (unsigned i = 0; i < 8; ++i)
            {
                Vec3 p{i & 1 ? high.x : low.x, i & 2 ? high.y : low.y, i & 4 ? high.z : low.z};
                radius = std::max(radius, length(p - gizmo_transform.pivot));
            }
            radius *= std::max({gizmo_transform.scale.x, gizmo_transform.scale.y, gizmo_transform.scale.z});
            auto center = gizmo_transform.pivot;
            low = {std::min(low.x, center.x - radius), std::min(low.y, center.y - radius),
                   std::min(low.z, center.z - radius)};
            high = {std::max(high.x, center.x + radius), std::max(high.y, center.y + radius),
                    std::max(high.z, center.z + radius)};
        }
        auto center = (low + high) * .5, extent = (high - low) * .5, relative = center - cam.eye;
        auto outside = [&](Vec3 n, double offset) {
            return dot(relative, n) + extent.x * std::abs(n.x) + extent.y * std::abs(n.y) + extent.z * std::abs(n.z) <
                   offset - .001;
        };
        if (effects.culling && (outside(forward, cam.near_plane) || outside(forward * -1, -effects.render_distance) ||
                                outside(forward + right, 0) || outside(forward - right, 0) ||
                                outside(forward + up, 0) || outside(forward - up, 0)))
            return false;
        // Point-marker chunk: marker_distance from the live eye (same rule as the GPU cull).
        if (chunk.low[3] < 0 && chunk.lod_center_radius[3] < 0 && effects.marker_distance > 0 && !chunk.draw[2] &&
            dot(gap, gap) > double(effects.marker_distance) * effects.marker_distance)
            return false;
        if (chunk.low[3] >= 0)
        {
            const double z = std::max(
                .01,
                dot(Vec3{chunk.lod_center_radius[0], chunk.lod_center_radius[1], chunk.lod_center_radius[2]} - cam.eye,
                    forward));
            const double diameter = chunk.lod_center_radius[3] * cam.projection_scale * height / z;
            const float level =
                effects.model_lod && !chunk.draw[2]
                    ? std::clamp(float(std::floor(
                                     std::log2(std::max(1., double(effects.lod_pixels) / std::max(diameter, .001))))) +
                                     effects.lod_bias,
                                 0.f, chunk.high[3])
                    : 0;
            return std::abs(chunk.low[3] - level) <= 1;
        }
        return true;
    }

auto Canvas::camera_moved(const std::array<float, 24> &old, const float (&p)[24]) -> bool
{
        for (int i : {3, 16, 17, 18, 19, 20, 21, 22})
            if (old[i] != p[i])
                return true;
        const float dx = old[0] - p[0], dy = old[1] - p[1], dz = old[2] - p[2];
        if (dx * dx + dy * dy + dz * dz > 64)
            return true;
        for (int base : {4, 8, 12})
            if (old[base] * p[base] + old[base + 1] * p[base + 1] + old[base + 2] * p[base + 2] < .9985f)
                return true;
        return false;
    }

void Canvas::update_bindings()
{
        const auto revision = map_assets_material_revision();
        if (binding_revision == revision && chunk_bindings.size() == chunks.size())
            return;
        const auto catalog = map_assets_catalog_revision();
        const bool reset = binding_revision == ~std::uint64_t{0} || binding_catalog != catalog ||
                           chunk_bindings.size() != chunks.size();
        // Build the reverse lookup once per chunk layout or provider change. A
        // resolved binding is immutable for the lifetime of its catalog.
        if (reset)
        {
            unresolved_materials.clear();
            unresolved_blends.clear();
            chunk_blend_ready.assign(chunks.size(), 0);
            chunk_bindings.assign(chunks.size(), nullptr);
            chunk_layer_bindings.assign(chunks.size(), {});
            for (std::size_t i = 0; i < chunks.size(); ++i)
            {
                if (chunks[i].draw[3])
                    continue;
                const auto &key = chunk_materials[i];
                if (key.guid || !key.name.empty())
                    unresolved_materials[{key.guid, key.guid ? std::string{} : key.name}].push_back({i, 0});
                for (unsigned layer = 0; layer < 3; ++layer)
                    if (!key.layers[layer].empty())
                        unresolved_materials[{0, key.layers[layer]}].push_back({i, layer + 1});
                if (key.blend)
                    unresolved_blends[{key.layers[0], key.name}].push_back(i);
            }
        }
        bool changed = reset;
        // The game's blend material replaces the layers of its chunks, which then draw like any other game material.
        for (auto it = unresolved_blends.begin(); it != unresolved_blends.end();)
        {
            const auto &[base, top] = it->first;
            const auto *binding = map_assets_get_material_blend(base, top);
            if (!binding)
            {
                if (reset)
                    map_assets_request_material_blend(base, top);
                ++it;
                continue;
            }
            if (native_stages && *binding && binding->native)
                native_stages->prepare(*binding->native, true, 0);
            for (const auto chunk : it->second)
            {
                chunk_bindings[chunk] = binding;
                chunk_layer_bindings[chunk] = {};
                chunk_blend_ready[chunk] = 1;
            }
            changed = true;
            it = unresolved_blends.erase(it);
        }
        for (auto it = unresolved_materials.begin(); it != unresolved_materials.end();)
        {
            const auto &[guid, name] = it->first;
            const auto *binding = guid ? map_assets_get_material_guid(guid) : map_assets_get_material(name);
            if (!binding)
            {
                if (reset)
                {
                    if (guid)
                        map_assets_request_material_guid(guid);
                    else
                        map_assets_request_material(name);
                }
                ++it;
                continue;
            }
            if (native_stages && *binding && binding->native)
                native_stages->prepare(*binding->native, true, 0);
            for (const auto &target : it->second)
            {
                if (chunk_blend_ready[target.chunk])
                    continue;
                if (target.layer)
                    chunk_layer_bindings[target.chunk][target.layer - 1] = binding;
                else
                    chunk_bindings[target.chunk] = binding;
            }
            changed = true;
            it = unresolved_materials.erase(it);
        }
        binding_revision = revision;
        binding_catalog = catalog;
        if (!changed)
            return;
        ++binding_epoch;
        ++binding_serial;
        chunk_binding_groups.resize(chunks.size());
        std::map<std::array<std::uintptr_t, 4>, std::uint32_t> groups;
        for (std::size_t i = 0; i < chunks.size(); ++i)
        {
            std::array<std::uintptr_t, 4> key{reinterpret_cast<std::uintptr_t>(chunk_bindings[i]),
                                              reinterpret_cast<std::uintptr_t>(chunk_layer_bindings[i][0]),
                                              reinterpret_cast<std::uintptr_t>(chunk_layer_bindings[i][1]),
                                              reinterpret_cast<std::uintptr_t>(chunk_layer_bindings[i][2])};
            auto [found, added] = groups.try_emplace(key, static_cast<std::uint32_t>(groups.size()));
            chunk_binding_groups[i] = found->second;
        }
    }

void Canvas::poll_counters()
{
        for (auto &read : counter_reads)
            if (read.pending && context->GetData(read.query.Get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK)
            {
                D3D11_MAPPED_SUBRESOURCE mapped{};
                if (SUCCEEDED(context->Map(read.buffer.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped)))
                {
                    const auto *values = static_cast<const std::uint32_t *>(mapped.pData);
                    if (read.serial > read_serial)
                    {
                        read_serial = read.serial;
                        last_culling = {std::size_t(values[0]) + values[1], read.chunks, values[2], read.triangles,
                                        true};
                    }
                    context->Unmap(read.buffer.Get(), 0);
                    read.pending = false;
                }
            }
    }

auto Canvas::stage_counters(std::size_t triangle_count) -> bool
{
        for (auto &read : counter_reads)
            if (!read.pending)
            {
                context->CopyResource(read.buffer.Get(), counters.Get());
                context->End(read.query.Get());
                read.pending = true;
                read.chunks = chunks.size();
                read.triangles = triangle_count;
                read.serial = ++submitted_serial;
                return true;
            }
        // Both readbacks still pending: skip this statistic rather than stall the UI.
        return false;
    }

void Canvas::upload_chunk_tables(std::size_t solid, bool arguments)
{
        const auto gpu = gpu_chunks(solid);
        if (arguments)
        {
            chunk_table_size =
                std::max<std::size_t>(1, std::size_t(viewport_buffer_bytes.load() /
                                                     std::max<std::size_t>(sizeof(RenderChunk), argument_stride)));
            chunk_tables.clear();
            chunk_tables.resize((chunks.size() + chunk_table_size - 1) / chunk_table_size);
        }
        for (std::size_t t = 0; t < chunk_tables.size(); ++t)
        {
            auto &table = chunk_tables[t];
            table.first = t * chunk_table_size;
            table.count = std::min(chunk_table_size, chunks.size() - table.first);
            table.chunk_view.Reset();
            table.chunks.Reset();
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth = static_cast<UINT>(table.count * sizeof(RenderChunk));
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            desc.StructureByteStride = sizeof(RenderChunk);
            D3D11_SUBRESOURCE_DATA data{};
            data.pSysMem = gpu.data() + table.first;
            check(device->CreateBuffer(&desc, &data, &table.chunks), "Upload GPU frustum chunks");
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format = DXGI_FORMAT_UNKNOWN;
            view.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            view.Buffer.NumElements = static_cast<UINT>(table.count);
            check(device->CreateShaderResourceView(table.chunks.Get(), &view, &table.chunk_view),
                  "Create GPU chunk view");
            if (!arguments)
                continue;
            desc = {};
            desc.ByteWidth = static_cast<UINT>(table.count * argument_stride);
            desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
            desc.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS | D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
            check(device->CreateBuffer(&desc, nullptr, &table.indirect), "Create GPU indirect arguments");
            D3D11_UNORDERED_ACCESS_VIEW_DESC args{};
            args.Format = DXGI_FORMAT_R32_TYPELESS;
            args.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
            args.Buffer.NumElements = desc.ByteWidth / 4;
            args.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
            check(device->CreateUnorderedAccessView(table.indirect.Get(), &args, &table.indirect_view),
                  "Create GPU indirect view");
        }
    }

void Canvas::upload_chunks(const Geometry &geometry)
{
        StallTimer stall_timer{"upload-chunks"};
        splice_chunks_taken = geometry.splice_chunks.size(); // the layout below covers every spliced range
        splice_vertex_serial = geometry.vertex_serial;
        splice_serial_seen = geometry.splice_serial;
        visibility_ready = false;
        cull_ready = false;
        auto previous_chunks = std::move(chunks);
        auto previous_materials = std::move(chunk_materials);
        chunks.clear();
        chunk_materials.clear();
        chunk_water_kind.clear();
        binding_revision = ~std::uint64_t{0};
        struct SameChunks
        {
            Canvas &c;
            std::vector<RenderChunk> &chunks;
            std::vector<MaterialKey> &materials;
            ~SameChunks()
            {
                c.chunks_unchanged = chunks.size() == c.chunks.size() &&
                                     (chunks.empty() || std::memcmp(chunks.data(), c.chunks.data(),
                                                                    chunks.size() * sizeof(RenderChunk)) == 0) &&
                                     materials == c.chunk_materials;
            }
        } same_chunks{*this, previous_chunks, previous_materials};
        if (geometry.vertex_serial && geometry.pre_chunks_serial == geometry.vertex_serial &&
            geometry.vertex_block_hashes_serial == geometry.vertex_serial &&
            geometry.pre_chunks_hidden == hidden_signature(geometry) &&
            render_chunks_paged(geometry.pre_chunks, geometry.solid.size(), world_page_corners()))
        {
            chunks = geometry.pre_chunks;
            chunk_materials = geometry.pre_chunk_materials;
            portal_chunks = geometry.pre_portals;
        } /* worker-computed (BuildJob) */
        else
            compute_render_chunks(geometry, chunks, chunk_materials, portal_chunks);
        if (chunks.empty())
        {
            chunk_tables.clear();
            return;
        }
        upload_chunk_tables(geometry.solid.size(), true);
    }

void Canvas::set_test_material(ID3D11ShaderResourceView *texture /* = nullptr */, ID3D11Buffer *parameters /* = nullptr */,
                           ID3D11SamplerState *sampler /* = nullptr */)
{
        test_albedo = texture;
        test_material = parameters;
        test_sampler = sampler;
    }

auto Canvas::studio_shadow_error() const -> const std::string &
{ return shadow_error; }

auto Canvas::studio_shadow_status() const -> const MapViewportShadowStatus *
{
        return studio_shadow ? &studio_shadow->status() : nullptr;
    }

auto Canvas::current_image() const -> ID3D11ShaderResourceView *
{ return image.Get(); }

auto Canvas::linear_image() const -> ID3D11ShaderResourceView *
{ return hdr_resolved ? hdr_resolved : hdr_view.Get(); }

auto Canvas::antialias_samples() const -> unsigned
{ return msaa_samples; }

auto Canvas::temporal_active() const -> bool
{ return taa_last_active && taa_valid; }

auto Canvas::temporal_error() const -> const std::string &
{ return taa_error; }

auto Canvas::culling_stats() -> const CullingStats &
{
        poll_counters();
        return last_culling;
    }

Canvas::Canvas(ID3D11Device *d)
: device(d)
    {
        ui_create_trace::install(d);
        water_preview.prepare(d);
        d->GetImmediateContext(&context);
        const float fallback[12] = {1, 1, 1, 1, 0, 0, 0, 0, 0, -1, 0, 1};
        D3D11_BUFFER_DESC material_desc{};
        material_desc.ByteWidth = sizeof(fallback);
        material_desc.Usage = D3D11_USAGE_IMMUTABLE;
        material_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA material_data{fallback, 0, 0};
        check(d->CreateBuffer(&material_desc, &material_data, &fallback_material), "Create map material fallback");
        create_screen_face(d);
        const std::string &shader = map_viewport_shader_source();
        ComPtr<ID3DBlob> vb, pb, error;
        // Bytecode is device independent: every canvas (viewport, sky, captures) reuses one compile per
        // source/entry/profile.
        auto compile = [&](const char *source, std::size_t size, const char *unit, const char *entry,
                           const char *profile, ComPtr<ID3DBlob> &output, const char *operation) {
            static std::mutex cache_mutex;
            static std::map<std::string, ComPtr<ID3DBlob>> cache;
            std::string cache_key = std::string(entry) + '\n' + profile + '\n' + std::string(source, size);
            {
                std::lock_guard lock(cache_mutex);
                if (auto hit = cache.find(cache_key); hit != cache.end())
                {
                    output = hit->second;
                    return;
                }
            }
            struct Store
            {
                ComPtr<ID3DBlob> &output;
                std::string &key;
                bool armed = true;
                ~Store()
                {
                    if (armed && output)
                    {
                        std::lock_guard lock(cache_mutex);
                        cache.emplace(std::move(key), output);
                    }
                }
            } store{output, cache_key};
            error.Reset();
            auto result = rsr::compile_shader_cached(source, size, unit, nullptr, nullptr, entry, profile,
                                                     D3DCOMPILE_ENABLE_STRICTNESS, 0, &output, &error);
            if (FAILED(result))
            {
                std::string detail;
                if (error && error->GetBufferPointer())
                    detail.assign(static_cast<const char *>(error->GetBufferPointer()),
                                  std::min<std::size_t>(2048, error->GetBufferSize()));
                throw std::runtime_error(std::string(operation) + " (HRESULT " + std::to_string(unsigned(result)) +
                                         "): " + detail);
            }
        };
        compile(shader.data(), shader.size(), "ReSource map viewport", "vs", "vs_4_0", vb, "Compile map vertex shader");
        compile(shader.data(), shader.size(), "ReSource map viewport", "ps", "ps_4_0", pb, "Compile map pixel shader");
        check(d->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &vs),
              "Create map vertex shader");
        check(d->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &ps),
              "Create map pixel shader");
        add_editor_ps_reads(pb.Get());
        native_editor_reads |= native_editor_material_slots;
        // MapWaterPreview's pswater/psocean registers beyond the viewport PS (b12, t25-28, s7); it runs on editor state
        // after native_restore().
        native_editor_reads.cb.set(12);
        for (unsigned t = 25; t < 29; ++t)
            native_editor_reads.srv.set(t);
        native_editor_reads.sampler.set(7);
        {
            ComPtr<ID3DBlob> hb;
            compile(shader.data(), shader.size(), "ReSource map viewport", "selecthighlight", "ps_4_0", hb,
                    "Compile map selection highlight");
            check(d->CreatePixelShader(hb->GetBufferPointer(), hb->GetBufferSize(), nullptr, &highlight_ps),
                  "Create map selection highlight");
            add_editor_ps_reads(hb.Get());
            compile(shader.data(), shader.size(), "ReSource map viewport", "volumefill", "ps_4_0", hb,
                    "Compile map volume fill");
            check(d->CreatePixelShader(hb->GetBufferPointer(), hb->GetBufferSize(), nullptr, &volume_fill_ps),
                  "Create map volume fill");
            D3D11_BLEND_DESC hd{};
            auto &r = hd.RenderTarget[0];
            r.BlendEnable = TRUE;
            r.SrcBlend = D3D11_BLEND_SRC_ALPHA;
            r.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
            r.BlendOp = D3D11_BLEND_OP_ADD;
            r.SrcBlendAlpha = D3D11_BLEND_ZERO;
            r.DestBlendAlpha = D3D11_BLEND_ONE;
            r.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            r.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            check(d->CreateBlendState(&hd, &highlight_blend), "Create map selection highlight blend");
            for (const auto &[entry, target] :
                 {std::pair{"blendghost", std::addressof(blend_ghost_ps)}, std::pair{"blendamounts", std::addressof(blend_amounts_ps)}})
            {
                ComPtr<ID3DBlob> blob;
                compile(shader.data(), shader.size(), "ReSource map viewport", entry, "ps_4_0", blob,
                        "Compile blend paint overlay");
                check(d->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr,
                                           target->ReleaseAndGetAddressOf()),
                      "Create blend paint overlay");
                add_editor_ps_reads(blob.Get());
            }
            D3D11_BUFFER_DESC overlay{};
            overlay.ByteWidth = sizeof(BlendOverlayConstants);
            overlay.Usage = D3D11_USAGE_DEFAULT;
            overlay.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            check(d->CreateBuffer(&overlay, nullptr, &blend_overlay_constants), "Create blend paint overlay constants");
        }
        constexpr char post_source[] = R"HLSL(
cbuffer Effects:register(b3){float4 reflectionOptions;float4 postOptions;float4 gridOptions;float4 sunDirection;
float4 sunColor;float4 ambientSky;float4 ground;float4 correctionWeights;};
float postExposure(){return sunDirection.w>.5?max(ambientSky.w,0):1;}
Texture2D<float4> sourceTexture:register(t0);Texture2D<float4> bloomTexture:register(t1);
SamplerState linearClamp:register(s0);
)HLSL"
#include "map_environment_hdr.inl"
                                       R"HLSL(
struct PostOut{float4 position:SV_POSITION;float2 uv:TEXCOORD0;};
PostOut postvs(uint id:SV_VertexID){PostOut o;o.uv=float2((id<<1)&2,id&2);
o.position=float4(o.uv*float2(2,-2)+float2(-1,1),0,1);return o;}
float4 skycopy(PostOut v):SV_Target{return sourceTexture.Sample(linearClamp,v.uv);}
// Editor ground grid: one full-screen pass that intersects each pixel's view ray with the grid plane, so it covers
// the whole plane out to the far plane (render distance). gridPlane: x snap step, y plane height, z far plane.
// Line coverage is filtered by the pixel footprint; spacing climbs in powers of 8 (minor/major ratio) as cells shrink
// on screen, crossfading between levels, so density stays constant at every distance and step.
cbuffer Camera:register(b0){float4 eye;float4 right;float4 up;float4 forward;float4 projection;float4 preview;};
cbuffer Grid:register(b11){float4 gridPlane;};
float2 gridLines(float2 p,float spacing,float2 footprint){float2 d=abs(frac(p/spacing+.5)-.5)*spacing/footprint;
return saturate(1-d);}
float4 groundgrid(PostOut v):SV_Target{
 const float2 ndc=v.uv*float2(2,-2)+float2(-1,1);
 const float3 dir=forward.xyz+right.xyz*((ndc.x-right.w)/projection.x)+up.xyz*((ndc.y-up.w)/projection.y);
 const float t=(gridPlane.y-eye.z)/dir.z;
 if(!(t>eye.w)||t>=gridPlane.z)discard;
 const float2 world=eye.xy+dir.xy*t;const float2 footprint=max(fwidth(world),1e-6);
 const float snap=max(gridPlane.x,1e-3);
 const float lod=max(log2(max(footprint.x,footprint.y)*16/snap)/3,0);const float level=floor(lod),blend=lod-level;
 const float s0=snap*exp2(3*level),s1=s0*8,s2=s1*8;
 const float3 minorColor=float3(.27,.33,.40),majorColor=float3(.42,.49,.58);
 float3 c=0;float a=0;
 float2 l0=gridLines(world,s0,footprint)*(1-blend),l1=gridLines(world,s1,footprint),l2=gridLines(world,s2,footprint);
 float k=max(l0.x,l0.y);c=c*(1-k)+minorColor*k;a=a*(1-k)+k;
 k=max(l1.x,l1.y);c=c*(1-k)+lerp(majorColor,minorColor,blend)*k;a=a*(1-k)+k;
 k=max(l2.x,l2.y);c=c*(1-k)+majorColor*k;a=a*(1-k)+k;
 const float2 axis=saturate(1.5-abs(world)/footprint);
 k=axis.x;c=c*(1-k)+float3(.22,.48,.29)*k;a=a*(1-k)+k;
 k=axis.y;c=c*(1-k)+float3(.55,.22,.22)*k;a=a*(1-k)+k;
 if(a<=1e-4)discard;
 const float fade=1-smoothstep(gridPlane.z*.35,gridPlane.z,t);
 return float4(pow(saturate(c/a),2.2),a*fade);}
float3 finite3(float3 s){uint3 u=asuint(s)&0x7fffffffu;return u>=0x7f800000u?0:s;}
float4 bright(PostOut v):SV_Target{uint w,h;sourceTexture.GetDimensions(w,h);float2 texel=1.0/float2(w,h);float3 c=0;
[unroll]for(int y=-1;y<=1;y+=2)[unroll]for(int x=-1;x<=1;x+=2)c+=finite3(sourceTexture.Sample(linearClamp,v.uv+float2(x,
  y)*texel).rgb)*.25;
c*=postExposure();float luminance=dot(c,float3(.2126,.7152,.0722));
return float4(c*max(luminance-postOptions.y,0)/max(luminance,1e-5),1);}
float4 blur(PostOut v):SV_Target{float2 d=postOptions.zw;float3 c=sourceTexture.Sample(linearClamp,v.uv).rgb*.227027;
c+=(sourceTexture.Sample(linearClamp,v.uv+d*1.384615).rgb+sourceTexture.Sample(linearClamp,
  v.uv-d*1.384615).rgb)*.316216;
c+=(sourceTexture.Sample(linearClamp,v.uv+d*3.230769).rgb+sourceTexture.Sample(linearClamp,
  v.uv-d*3.230769).rgb)*.070270;
return float4(c,1);}
float3 tonemap(float3 c){c=max(c,0);return saturate((c*(2.51*c+.03))/(c*(2.43*c+.59)+.14));}
float4 composite(PostOut v):SV_Target{
 if(postOptions.w>.5){const float3 raw=sourceTexture.Load(int3(v.position.xy,0)).rgb;
 if(any((asuint(raw)&0x7fffffffu)>=0x7f800000u))return float4(1,0,1,1);
 if(postOptions.w>1.5&&all(raw<=0))return float4(0,1,1,1);}
 const float3 bloom=finite3(bloomTexture.Sample(linearClamp,v.uv).rgb)*postOptions.x;const float e=postExposure();
 float3 scene=finite3(sourceTexture.Sample(linearClamp,v.uv).rgb);
 // Retail S3 sharpen (shaders/fxc/engine_post_ps50.vcs, applied to the linear HDR frame before bloom and tone map):
 // four diagonal taps at mat_sharpen_width (1) texels, only where min/max luma of the five taps exceeds
 // mat_sharpen_threshold (.5); luma pushed away from the diagonal mean by mat_sharpen_amount (gridOptions.w,
 // retail 1) and the colour rescaled by the luma ratio.
 if(gridOptions.w>0){
  uint w,h;sourceTexture.GetDimensions(w,h);const float2 texel=1.0/float2(w,h);
  const float3 luma=float3(.2126,.7152,.0722);
  const float l=dot(scene,luma);
  const float a=dot(finite3(sourceTexture.Sample(linearClamp,v.uv+texel*float2(1,1)).rgb),luma),b=dot(finite3(
    sourceTexture.Sample(linearClamp,v.uv+texel*float2(-1,1)).rgb),luma);
  const float c=dot(finite3(sourceTexture.Sample(linearClamp,v.uv+texel*float2(1,-1)).rgb),luma),d=dot(finite3(
    sourceTexture.Sample(linearClamp,v.uv+texel*float2(-1,-1)).rgb),luma);
  const float lo=min(l,min(min(a,b),min(c,d))),hi=max(l,max(max(a,b),max(c,d)));
  if(lo/(hi+1e-5)>.5)scene*=max(l-gridOptions.w*((a+b+c+d)*.25-l),0)/(l+1e-5);
 }
 float3 t=tonemap(environmentGrade(scene*e+bloom));
 return float4(pow(t,1.0/2.2),1);}
)HLSL";
        ComPtr<ID3DBlob> post_blob;
        compile(post_source, sizeof(post_source) - 1, "ReSource HDR postprocess", "postvs", "vs_4_0", post_blob,
                "Compile HDR fullscreen vertex shader");
        check(d->CreateVertexShader(post_blob->GetBufferPointer(), post_blob->GetBufferSize(), nullptr, &post_vs),
              "Create HDR fullscreen shader");
        auto post_pixel = [&](const char *entry, ComPtr<ID3D11PixelShader> &output) {
            compile(post_source, sizeof(post_source) - 1, "ReSource HDR postprocess", entry, "ps_4_0", post_blob,
                    "Compile HDR postprocess pixel shader");
            check(d->CreatePixelShader(post_blob->GetBufferPointer(), post_blob->GetBufferSize(), nullptr, &output),
                  "Create HDR postprocess shader");
        };
        post_pixel("bright", bright_ps);
        post_pixel("blur", blur_ps);
        post_pixel("composite", composite_ps);
        post_pixel("skycopy", sky_copy_ps);
        post_pixel("groundgrid", ground_grid_ps);
        {
            D3D11_BUFFER_DESC description{};
            description.ByteWidth = 16;
            description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            check(d->CreateBuffer(&description, nullptr, &ground_grid_constants), "Create ground grid constants");
        }
        // Temporal AA resolve plus the post-resolve line shader. A failure here only disables temporal AA.
        try
        {
            constexpr char taa_source[] = R"HLSL(
cbuffer Effects:register(b3){float4 reflectionOptions;float4 postOptions;float4 gridOptions;float4 sunDirection;
float4 sunColor;float4 ambientSky;};
// jitterInfo.xy: this frame's jitter in pixels (+x right, +y down); temporalOptions: history valid, sample cap, minimum
// current weight; projections/bases: current and previous unjittered cameras; eyeDelta: current eye - previous eye.
cbuffer Temporal:register(b10){float4 jitterInfo;float4 temporalOptions;float4 currentProjection;
float4 previousProjection;float4 currentRight;float4 currentUp;float4 currentForward;float4 previousRight;
float4 previousUp;float4 previousForward;float4 eyeDelta;};
Texture2D<float4> currentColor:register(t0);Texture2D<float4> historyColor:register(t1);
Texture2D<float> sceneDepth:register(t2);SamplerState linearClamp:register(s0);
struct PostOut{float4 position:SV_POSITION;float2 uv:TEXCOORD0;};
float exposure(){return max(sunDirection.w>.5?ambientSky.w:1,1e-4);}
float3 finite3(float3 s){uint3 u=asuint(s)&0x7fffffffu;return u>=0x7f800000u?0:s;}
bool valid3(float3 c){return all((asuint(c)&0x7fffffffu)<0x7f800000u);}
bool valid1(float c){return (asuint(c)&0x7fffffffu)<0x7f800000u;}
float maxOf(float3 c){return max(c.r,max(c.g,c.b));}
// Reversible tone map on exposed colour: blending here weights every sample by 1/(1+luminance), which keeps HDR
// specular highlights from dominating the average and flickering.
float3 toWeighted(float3 c){c=max(finite3(c),0)*exposure();return c/(1+maxOf(c));}
float3 fromWeighted(float3 c){return c/max(1-maxOf(c),1e-4)/exposure();}
float3 toYCoCg(float3 c){return float3(dot(c,float3(.25,.5,.25)),dot(c,float3(.5,0,-.5)),dot(c,float3(-.25,.5,-.25)));}
float3 fromYCoCg(float3 c){return float3(c.x+c.y-c.z,c.x+c.z,c.x-c.y-c.z);}
// Port of retail S3 shaders/fxc/tsaa_ps50.vcs (shipping combo, englishclient_frontend VPK) with the
// retail convar defaults from r5apex.exe: tsaa_curframeblendamount .05, tsaa_blendfactorincreasewhenunoccluded 5,
// tsaa_blendfactormaxesoutatvelocity .25 (shader takes its inverse), tsaa_blendfactorincreaseatmaxvelocity 4.
static const float curFrameBlendAmount=.05,blendFactorIncreaseWhenUnoccluded=5,blendFactorMaxesOutAtVelocityInv=4,
  blendFactorIncreaseAtMaxVelocity=4;
// Five-tap bilinear Catmull-Rom (corner taps dropped).
float4 historyCatmullRom(float2 uv,float2 size){
 float2 position=uv*size;float2 center=floor(position-.5)+.5;float2 f=position-center;
 float2 w0=f*(-.5+f*(1-.5*f));float2 w1=1+f*f*(-2.5+1.5*f);float2 w2=f*(.5+f*(2-1.5*f));float2 w3=f*f*(-.5+.5*f);
 float2 w12=w1+w2;float2 t0=(center-1)/size;float2 t3=(center+2)/size;float2 t12=(center+w2/w12)/size;
 float4 c=historyColor.SampleLevel(linearClamp,float2(t12.x,t0.y),0)*(w12.x*w0.y)+historyColor.SampleLevel(linearClamp,
   float2(t0.x,t12.y),0)*(w0.x*w12.y)+historyColor.SampleLevel(linearClamp,t12,0)*(
   w12.x*w12.y)+historyColor.SampleLevel(linearClamp,float2(t3.x,t12.y),0)*(w3.x*w12.y)+historyColor.SampleLevel(
   linearClamp,float2(t12.x,t3.y),0)*(w12.x*w3.y);
 return c/(w12.x*w0.y+w0.x*w12.y+w12.x*w12.y+w3.x*w12.y+w12.x*w3.y);
}
// Retail colour space: YCoCg weighted by 1/(1+exposed luma), stored unexposed.
float3 tsaaIn(float3 c){c=toYCoCg(max(finite3(c),0));return c/(1+c.x*exposure());}
float3 tsaaOut(float3 c){return fromYCoCg(c)/max(1-c.x*exposure(),1e-4);}
float4 resolve(PostOut v):SV_Target{
 uint w,h;currentColor.GetDimensions(w,h);const float2 size=float2(w,h);const int2 pixel=int2(v.position.xy);
 const int2 last=int2(w,h)-1;
 // RSR_NAN_VIEW debug: magenta = non-finite scene colour, cyan (mode 2) = exact black; alpha 0 restarts history.
 if(temporalOptions.w>.5){const float3 raw=currentColor.Load(int3(pixel,0)).rgb;
 if(!valid3(raw))return float4(65504,0,65504,0);if(temporalOptions.w>1.5&&all(raw<=0))return float4(0,65504,65504,0);}
 // Retail: nearest depth of the centre and four taps two pixels away (cross).
 float closest=sceneDepth.Load(int3(pixel,0));
 closest=max(closest,sceneDepth.Load(int3(clamp(pixel+int2(2,0),0,last),0)));
 closest=max(closest,sceneDepth.Load(int3(clamp(pixel+int2(-2,0),0,last),0)));
 closest=max(closest,sceneDepth.Load(int3(clamp(pixel+int2(0,2),0,last),0)));
 closest=max(closest,sceneDepth.Load(int3(clamp(pixel+int2(0,-2),0,last),0)));
 // Retail neighbourhood: the pixel's 2x2 quad is sampled bilinearly at the unjittered position (retail reads these
 // through ddx_fine/ddy_fine of its own unjittered sample), the other five 3x3 pixels at their raw centres. Box 3x3
 // and box cross (centre + 4 edge neighbours). Non-finite samples are skipped.
 const int2 quad=int2((pixel.x&1)?-1:1,(pixel.y&1)?-1:1);
 float3 lo9=1e9,hi9=-1e9,loX=1e9,hiX=-1e9,current=0;bool centerValid=false;float validCount=0;
 [unroll]for(int y=-1;y<=1;++y)[unroll]for(int x=-1;x<=1;++x){
  const int2 at=clamp(pixel+int2(x,y),0,last);const bool inQuad=(x==0||x==quad.x)&&(y==0||y==quad.y);
  const float3 raw=inQuad?currentColor.SampleLevel(linearClamp,(float2(at)+.5+jitterInfo.xy)/size,
    0).rgb:currentColor.Load(int3(at,0)).rgb;
  if(!valid3(raw))continue;const float3 c=tsaaIn(raw);validCount+=1;lo9=min(lo9,c);hi9=max(hi9,c);
  if(x==0||y==0){loX=min(loX,c);hiX=max(hiX,c);}
  if(x==0&&y==0){current=c;centerValid=true;}
 }
 // Reverse-Z device depth d=A+B/z (A=projection.z, B=projection.w): camera reprojection (RUT has no velocity buffer).
 const float z=currentProjection.w/max(closest-currentProjection.z,1e-9);
 const float2 ndc=float2(v.uv.x*2-1,1-v.uv.y*2);
 const float3 offset=(currentForward.xyz+currentRight.xyz*(ndc.x/currentProjection.x)+currentUp.xyz*(
   ndc.y/currentProjection.y))*z+eyeDelta.xyz;
 const float previousZ=dot(offset,previousForward.xyz);
 const float2 previousNdc=float2(dot(offset,previousRight.xyz)*previousProjection.x,dot(offset,
   previousUp.xyz)*previousProjection.y)/max(previousZ,1e-6);
 const float2 previousUv=float2(previousNdc.x*.5+.5,.5-previousNdc.y*.5);
 const float2 motion=(previousUv-v.uv)*size;
 const bool reprojected=temporalOptions.x>.5&&previousZ>1e-4&&all(abs(previousUv-.5)<=.5);
 // RUT deviation: 5-tap Catmull-Rom history fetch (retail fetches bilinearly, which softens the image a little more on
 // every reprojected frame while the camera moves).
 const float4 history=reprojected?historyCatmullRom(previousUv,size):0;
 const bool historyValid=reprojected&&valid3(history.rgb);
 if(validCount<1){
  // Whole 3x3 neighbourhood invalid: keep valid reprojected history instead of writing black.
  if(historyValid)return float4(history.rgb,1);
  return float4(0,0,0,0);
 }
 if(!centerValid)current=(lo9+hi9)*.5;
 float3 result=current;float count=1;
 if(historyValid){
  const float3 past=tsaaIn(history.rgb);
  // Retail clamp: average of the 3x3-clamped history and that value clamped again to the cross box. RUT deviation for a
  // still camera: 3x3 clamp only, since the cross box swings with the jitter phase next to edges and made static edges flicker.
  const bool still=abs(motion.x)+abs(motion.y)<.01;const float3 inBox=clamp(past,lo9,hi9);
  const float3 clamped=still?inBox:.5*(inBox+clamp(inBox,loX,hiX));
  // Retail blend: luma distance of the unclamped history to the nearer 3x3 bound relative to the luma range, scaled
  // by the convars and raised with pixel motion (|dx|+|dy|).
  const float distance=min(abs(lo9.x-past.x),abs(hi9.x-past.x));const float range=hi9.x-lo9.x+distance;
  const float ratio=range>0?saturate(distance/range):0;
  const float speed=saturate((abs(motion.x)+abs(motion.y))*blendFactorMaxesOutAtVelocityInv);
  float blend=ratio*blendFactorIncreaseWhenUnoccluded*curFrameBlendAmount*lerp(1,blendFactorIncreaseAtMaxVelocity,
    speed);
  // RUT deviation for a still camera only: the retail exponential weight (~.08 on edges) leaves visible frame-to-frame
  // edge flicker, so a static pixel uses an exact running average instead (history alpha counts samples, up to
  // temporalOptions.y). Any motion uses the retail weight unchanged.
  if(still){count=min(clamp(history.a,0,64)+1,temporalOptions.y);blend=1/count;}
  result=lerp(clamped,current,max(blend,temporalOptions.z));
 }
 float3 hdr=tsaaOut(result);
 if(!valid3(hdr)){hdr=tsaaOut(current);count=1;}
 return float4(min(finite3(hdr),65504),count);
}
)HLSL";
            ComPtr<ID3DBlob> taa_blob;
            compile(taa_source, sizeof(taa_source) - 1, "ReSource temporal AA", "resolve", "ps_4_0", taa_blob,
                    "Compile temporal AA resolve");
            check(d->CreatePixelShader(taa_blob->GetBufferPointer(), taa_blob->GetBufferSize(), nullptr, &taa_ps),
                  "Create temporal AA resolve");
            compile(shader.data(), shader.size(), "ReSource map viewport", "psoverlay", "ps_4_0", taa_blob,
                    "Compile map overlay shader");
            check(d->CreatePixelShader(taa_blob->GetBufferPointer(), taa_blob->GetBufferSize(), nullptr, &overlay_ps),
                  "Create map overlay shader");
            add_editor_ps_reads(taa_blob.Get());
            D3D11_DEPTH_STENCIL_DESC overlay{};
            overlay.DepthEnable = FALSE;
            overlay.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
            overlay.DepthFunc = D3D11_COMPARISON_ALWAYS;
            check(d->CreateDepthStencilState(&overlay, &overlay_depth_state), "Create map overlay depth state");
        }
        catch (const std::exception &e)
        {
            taa_ps.Reset();
            overlay_ps.Reset();
            overlay_depth_state.Reset();
            taa_error = e.what();
            taa_failed = true;
        }
        D3D11_BUFFER_DESC effect_desc{};
        effect_desc.ByteWidth = 128;
        effect_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        check(d->CreateBuffer(&effect_desc, nullptr, &effects_buffer), "Create viewport effects constants");
        D3D11_SAMPLER_DESC sampler{};
        sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.MaxLOD = D3D11_FLOAT32_MAX;
        check(d->CreateSamplerState(&sampler, &sample_state), "Create viewport linear sampler");
        D3D11_INPUT_ELEMENT_DESC elements[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 2, DXGI_FORMAT_R32G32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TANGENT", 0, DXGI_FORMAT_R16G16B16A16_SNORM, map::kNativeTangentSlot, 0, D3D11_INPUT_PER_VERTEX_DATA, 0}};
        check(d->CreateInputLayout(elements, 7, vb->GetBufferPointer(), vb->GetBufferSize(), &layout),
              "Create map input layout");
        {
            ComPtr<ID3DBlob> ib;
            compile(shader.data(), shader.size(), "ReSource map viewport", "vsinstanced", "vs_4_0", ib,
                    "Compile map instanced vertex shader");
            check(d->CreateVertexShader(ib->GetBufferPointer(), ib->GetBufferSize(), nullptr, &instanced_vs),
                  "Create map instanced vertex shader");
            try
            {
                native_stages = std::make_unique<map::NativeVertexStages>(d, shader);
                native_engine = std::make_unique<map::NativeEngineState>(d);
            }
            catch (const std::exception &e)
            {
                native_stages.reset();
                native_engine.reset();
                native_status = e.what();
            }
            D3D11_INPUT_ELEMENT_DESC instanced[12];
            std::copy(std::begin(elements), std::begin(elements) + 6, instanced);
            instanced[10] = elements[6];
            instanced[11] = {
                "TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, map::kNativeTangentSlot, 8, D3D11_INPUT_PER_VERTEX_DATA,
                0}; /* NativePropTangent.uv2 */
            for (unsigned i = 0; i < 4; ++i)
                instanced[6 + i] = {
                    "TEXCOORD", 4 + i, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, i * 16, D3D11_INPUT_PER_INSTANCE_DATA, 1};
            check(d->CreateInputLayout(instanced, 12, ib->GetBufferPointer(), ib->GetBufferSize(), &instanced_layout),
                  "Create map instanced input layout");
        }
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth = 96;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        check(d->CreateBuffer(&cb, nullptr, &constants), "Create map camera buffer");
        cb.ByteWidth = sizeof(LightConstants);
        check(d->CreateBuffer(&cb, nullptr, &lighting), "Create GPU map lighting constants");
        D3D11_RASTERIZER_DESC rs{};
        rs.FillMode = D3D11_FILL_SOLID;
        rs.CullMode = D3D11_CULL_NONE;
        rs.DepthClipEnable = TRUE;
        rs.MultisampleEnable = TRUE;
        check(d->CreateRasterizerState(&rs, &raster), "Create map rasterizer");
        rs.FrontCounterClockwise = TRUE;
        check(d->CreateRasterizerState(&rs, &raster_ccw), "Create map native rasterizer");
        rs.FrontCounterClockwise = FALSE;
        // Authored coplanar overlays retain their native decal intent. Reversed-Z
        // pulls the preview toward the viewer with positive bias, without moving
        // stored vertices or writing a replacement surface into the depth buffer.
        rs.DepthBias = 16;
        rs.SlopeScaledDepthBias = 1;
        rs.DepthBiasClamp = .0001f;
        check(d->CreateRasterizerState(&rs, &decal_raster), "Create map decal rasterizer");
        rs.FrontCounterClockwise = TRUE;
        check(d->CreateRasterizerState(&rs, &decal_raster_ccw), "Create map native decal rasterizer");
        rs.FrontCounterClockwise = FALSE;
        {
            const auto bases = raster_bases();
            for (std::size_t b = 0; b < bases.size(); ++b)
                for (unsigned side = 0; side < 2; ++side)
                {
                    D3D11_RASTERIZER_DESC twin{};
                    bases[b]->GetDesc(&twin);
                    twin.FrontCounterClockwise = TRUE;
                    twin.CullMode = side ? D3D11_CULL_FRONT : D3D11_CULL_BACK;
                    check(d->CreateRasterizerState(&twin, raster_culled[b][side].ReleaseAndGetAddressOf()),
                          "Create map face-culling rasterizer");
                }
        }
        for (std::size_t f = 0; f < 2; ++f)
            for (unsigned m = 0; m < 2; ++m)
                for (unsigned side = 0; side < 2; ++side)
                {
                    D3D11_RASTERIZER_DESC twin{};
                    raster_bases()[f]->GetDesc(&twin);
                    twin.FrontCounterClockwise = twin.FrontCounterClockwise != (m != 0);
                    twin.CullMode = side ? D3D11_CULL_FRONT : D3D11_CULL_BACK;
                    check(d->CreateRasterizerState(&twin, prop_culled[f][m][side].ReleaseAndGetAddressOf()),
                          "Create prop face-culling rasterizer");
                }
        D3D11_DEPTH_STENCIL_DESC ds{};
        ds.DepthEnable = TRUE;
        ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        ds.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
        check(d->CreateDepthStencilState(&ds, &depth_state), "Create map depth state");
        ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        check(d->CreateDepthStencilState(&ds, &grid_depth_state), "Create nonwriting grid depth state");
        ds.DepthFunc = D3D11_COMPARISON_EQUAL;
        check(d->CreateDepthStencilState(&ds, &depth_equal_state), "Create equal-depth colour state");
        {
            D3D11_BLEND_DESC bd{}; // RenderTargetWriteMask 0: depth-prepass cut draws write depth only
            check(d->CreateBlendState(&bd, &depth_only_blend), "Create depth-only blend");
        }
        if (d->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0)
            throw std::runtime_error("Map viewport requires hardware feature-level11 for GPU culling");
        constexpr char cull_source[] = R"HLSL(
cbuffer Camera:register(b0){float4 eye;float4 right;float4 up;float4 forward;float4 projection;float4 preview;};
cbuffer Gizmo:register(b6){float4 transformX,transformY,transformZ,normalX,normalY,normalZ,pivotActive;};
cbuffer Limits:register(b2){uint4 chunkCount;float4 quality;float4 occlusionInfo;
float4 oldEye,oldRight,oldUp,oldForward,oldProjection;uint4 dispatchGrid;};
Texture2D<float> depthPyramid:register(t1);
struct Chunk {float4 low,high,lodCenterRadius;uint4 draw;};
StructuredBuffer<Chunk> chunks:register(t0);
RWByteAddressBuffer indirectArgs:register(u0);
RWByteAddressBuffer statistics:register(u1);
[numthreads(64,1,1)]void main(uint3 dispatch:SV_DispatchThreadID){
 uint index=dispatch.y*dispatchGrid.x+dispatch.x;if(index>=chunkCount.x)return;Chunk chunk=chunks[index];
 float3 low=chunk.low.xyz,high=chunk.high.xyz;
 // A mixed selected/nonselected batch uses the union of original and translated
 // bounds, so dragging never removes still-visible vertices from either group.
 if(chunk.draw.z!=0){low+=min(preview.xyz,0);high+=max(preview.xyz,0);}
 if(chunk.draw.z!=0&&pivotActive.w>0){float radius=0;[unroll]for(uint c=0;c<8;++c){
 float3 p=float3((c&1)?high.x:low.x,(c&2)?high.y:low.y,(c&4)?high.z:low.z);radius=max(radius,length(p-pivotActive.xyz));
 }
 float maxScale=max(length(float3(transformX.x,transformY.x,transformZ.x)),max(length(float3(transformX.y,transformY.y,
   transformZ.y)),length(float3(transformX.z,transformY.z,transformZ.z))));
 radius*=maxScale;low=min(low,pivotActive.xyz-radius);high=max(high,pivotActive.xyz+radius);}
 bool left=true,rightPlane=true,bottom=true,top=true,nearPlane=true,farPlane=true;
 [unroll]for(uint corner=0;corner<8;++corner){
 float3 corner_point=float3((corner&1)?high.x:low.x,(corner&2)?high.y:low.y,(corner&4)?high.z:low.z)-eye.xyz;
 float z=dot(corner_point,forward.xyz),x=dot(corner_point,right.xyz)*projection.x,y=dot(corner_point,
   up.xyz)*projection.y;
  left=left&&(x < -z-.001);rightPlane=rightPlane&&(x > z+.001);bottom=bottom&&(y < -z-.001);top=top&&(y > z+.001);
  nearPlane=nearPlane&&(z < eye.w-.000001);farPlane=farPlane&&(z > quality.x+.01);
 }
 float3 gap=max(max(low-eye.xyz,eye.xyz-high),0);
 bool visible=dot(gap,gap)<=quality.x*quality.x&&(chunkCount.y==0||!(
   left||rightPlane||bottom||top||nearPlane||farPlane));
 // Point-marker chunk (lodCenterRadius.w<0, never a LOD chunk): marker_distance (dispatchGrid.y) from the live eye.
 float markerReach=asfloat(dispatchGrid.y);
 if(chunk.low.w<0&&chunk.lodCenterRadius.w<0&&markerReach>0&&chunk.draw.z==0)
  visible=visible&&dot(gap,gap)<=markerReach*markerReach;
 if(chunk.low.w>=0){float z=max(.01,dot(chunk.lodCenterRadius.xyz-eye.xyz,forward.xyz));
 float diameter=chunk.lodCenterRadius.w*projection.y*quality.w/z;
 float level=chunkCount.z!=0&&chunk.draw.z==0?clamp(floor(log2(max(1,quality.y/max(diameter,.001))))+quality.z,0,
   chunk.high.w):0;
 visible=visible&&chunk.low.w==level;} if(visible&&chunkCount.w!=0&&chunk.draw.w==0){
  // nearest is the box's largest reversed-Z depth (closest corner), kept in reversed space: near-1 standard depth
  // has no precision for distant chunks, and a fixed standard-depth epsilon there never rejected anything.
  float2 minimum=1,maximum=0;float nearest=0;bool inFront=true;
  // The pyramid holds the previous frame's depth, so project into the camera
  // that produced it (oldEye.w pads the box by eye travel); anything off-screen
  // or behind the near plane in that old view stays visible.
  const bool moved=occlusionInfo.w>0;const float pad=moved?oldEye.w:0;const float3 olow=low-pad,ohigh=high+pad;
  [unroll]for(uint c=0;c<8;++c){
  float3 p=float3((c&1)?ohigh.x:olow.x,(c&2)?ohigh.y:olow.y,(c&4)?ohigh.z:olow.z)-oldEye.xyz;
  float z=dot(p,oldForward.xyz);if(z<=max(.01,eye.w))inFront=false;
  float2 uv=float2(dot(p,oldRight.xyz)*oldProjection.x,-dot(p,oldUp.xyz)*oldProjection.y)/max(z,.0001)*.5+.5;
  minimum=min(minimum,uv);maximum=max(maximum,uv);nearest=max(nearest,oldProjection.z+oldProjection.w/max(z,.0001));}
  if(moved&&(any(minimum<0)||any(maximum>1)))inFront=false;
  if(inFront){minimum=saturate(minimum-2/occlusionInfo.xy);maximum=saturate(maximum+2/occlusionInfo.xy);
   float footprint=max((maximum.x-minimum.x)*occlusionInfo.x,(maximum.y-minimum.y)*occlusionInfo.y);
   uint level=(uint)clamp(floor(log2(max(footprint/4,1))),0,occlusionInfo.z-1);
   /* 4-8 texels across: a 1-2 texel level mixes in far background around the box */
   uint width,height,levels;depthPyramid.GetDimensions(level,width,height,levels);
   int2 first=clamp(int2(floor(minimum*float2(width,height))),0,int2(width-1,height-1)),
     last=clamp(int2(ceil(maximum*float2(width,height))),0,int2(width-1,height-1));
   if(all(last-first<=10)){float furthest=0;
    for(int y=first.y;y<=last.y;++y)for(int x=first.x;x<=last.x;++x)
     furthest=max(furthest,depthPyramid.Load(int3(x,y,level)));
    /* hierarchy keeps max(1-reversed): occluder is the smallest reversed depth over the footprint; hidden only behind
       it by a 0.2% relative margin plus an absolute guard for its float storage near 1 (as OcclusionCpuView) */
    float occluder=1-furthest;visible=!(furthest<1)||!(nearest<occluder*(1-2e-3)-4e-7);}}
 }
 indirectArgs.Store4(index*20,uint4(visible?chunk.draw.y:0,1,chunk.draw.x,0));
 indirectArgs.Store(index*20+16,0); // StartInstanceLocation, ignored by non-indexed lines
 if(visible){uint previous;statistics.InterlockedAdd(chunk.draw.w?4:0,1,previous);
 statistics.InterlockedAdd(chunk.draw.w?12:8,chunk.draw.y/(chunk.draw.w?2:3),previous);}
}
)HLSL";
        ComPtr<ID3DBlob> compiled_cull;
        compile(cull_source, sizeof(cull_source) - 1, "ReSource GPU map frustum", "main", "cs_5_0", compiled_cull,
                "Compile GPU frustum culling shader");
        check(d->CreateComputeShader(compiled_cull->GetBufferPointer(), compiled_cull->GetBufferSize(), nullptr,
                                     &cull_shader),
              "Create GPU frustum shader");
        D3D11_BUFFER_DESC cull_desc{};
        cull_desc.ByteWidth = UINT(sizeof(cull_state));
        cull_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        check(d->CreateBuffer(&cull_desc, nullptr, &cull_limits), "Create GPU frustum limits");
        cull_desc.ByteWidth = 16;
        cull_desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        cull_desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        check(d->CreateBuffer(&cull_desc, nullptr, &counters), "Create GPU culling statistics");
        D3D11_UNORDERED_ACCESS_VIEW_DESC counter_desc{};
        counter_desc.Format = DXGI_FORMAT_R32_TYPELESS;
        counter_desc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        counter_desc.Buffer.NumElements = 4;
        counter_desc.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        check(d->CreateUnorderedAccessView(counters.Get(), &counter_desc, &counter_view), "Create GPU statistics view");
        cull_desc = {};
        cull_desc.ByteWidth = 16;
        cull_desc.Usage = D3D11_USAGE_STAGING;
        cull_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        D3D11_QUERY_DESC query_desc{D3D11_QUERY_EVENT, 0};
        for (auto &read : counter_reads)
        {
            check(d->CreateBuffer(&cull_desc, nullptr, &read.buffer), "Create asynchronous GPU statistics readback");
            check(d->CreateQuery(&query_desc, &read.query), "Create GPU statistics completion query");
        }
    }

const std::vector<std::string> *Canvas::effect_problems() const
{
    return placed_effects ? &placed_effects->problems() : nullptr;
}
map::ParticleViewFrame Canvas::effect_view(unsigned w, unsigned h, const Camera &cam, const float (&p)[24],
                                           float far_plane)
{
    map::ParticleViewFrame view;
    view.device = device.Get();
    view.context = context.Get();
    view.width = w;
    view.height = h;
    view.eye = cam.eye;
    view.right = cam.right();
    view.up = cam.up();
    view.forward = cam.forward();
    view.projection_x = p[16];
    view.projection_y = p[17];
    view.projection33 = p[18];
    view.projection43 = p[19];
    view.near_plane = p[3];
    view.far_plane = far_plane;
    return view;
}
// After the scene, tested against its depth without writing any, so what a volume holds and stands behind stays visible.
void Canvas::draw_volume_fills(const Geometry &geo)
{
    if (!volume_fill_ps || geo.volume_fills.empty())
        return;
    if (volume_fill_seen != geo.volume_fill_serial)
    {
        std::vector<Vertex> upload;
        for (const auto &fill : geo.volume_fills)
            for (const auto &p : fill.corners)
            {
                auto v = vertex(p, fill.color, fill.selected ? 1.f : 0.f);
                v.weights[0] = fill.opacity;
                upload.push_back(v);
            }
        volume_fill_count = 0;
        volume_fill_seen = geo.volume_fill_serial;
        if (upload.empty())
            return;
        if (!volume_fill_vertices || volume_fill_capacity < upload.size())
        {
            volume_fill_vertices.Reset();
            volume_fill_capacity = 0;
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = UINT(upload.size() * sizeof(Vertex));
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            check(device->CreateBuffer(&d, nullptr, &volume_fill_vertices), "Create map volume fill vertices");
            volume_fill_capacity = upload.size();
        }
        D3D11_MAPPED_SUBRESOURCE m{};
        check(context->Map(volume_fill_vertices.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m),
              "Write map volume fill vertices");
        std::memcpy(m.pData, upload.data(), upload.size() * sizeof(Vertex));
        context->Unmap(volume_fill_vertices.Get(), 0);
        volume_fill_count = upload.size();
    }
    if (!volume_fill_count)
        return;
    const UINT stride = sizeof(Vertex), offset = 0;
    auto *vertices = volume_fill_vertices.Get();
    context->IASetInputLayout(layout.Get());
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->IASetVertexBuffers(0, 1, &vertices, &stride, &offset);
    context->VSSetShader(vs.Get(), nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0);
    context->PSSetShader(volume_fill_ps.Get(), nullptr, 0);
    context->OMSetBlendState(highlight_blend.Get(), nullptr, 0xffffffff);
    context->OMSetDepthStencilState(transparent_depth_state.Get(), 0);
    context->RSSetState(decal_raster.Get());
    context->Draw(UINT(volume_fill_count), 0);
    context->RSSetState(raster.Get());
    context->OMSetDepthStencilState(depth_state.Get(), 0);
    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    context->PSSetShader(ps.Get(), nullptr, 0);
    bind_world_streams();
}
void Canvas::step_placed_effects(const map::ParticleViewFrame &view, const Geometry &geo, Vec3 drag)
{
    if (!placed_effects)
    {
        if (geo.placed_effects.items.empty())
            return;
        placed_effects = std::make_unique<map::MapParticleViewport>();
    }
    placed_effects->update(geo.placed_effects, device.Get());
    map::MapParticleViewport::Transform transform;
    if (gizmo_transform.active || drag != Vec3{})
        transform = [t = gizmo_transform, drag](Vec3 &position, std::array<Vec3, 3> &basis) {
            const auto turn = [&](Vec3 v) {
                constexpr double k = .017453292519943295;
                const double rx = t.rotation.x * k, ry = t.rotation.y * k, rz = t.rotation.z * k;
                v = {v.x, std::cos(rx) * v.y - std::sin(rx) * v.z, std::sin(rx) * v.y + std::cos(rx) * v.z};
                v = {std::cos(ry) * v.x + std::sin(ry) * v.z, v.y, -std::sin(ry) * v.x + std::cos(ry) * v.z};
                return Vec3{std::cos(rz) * v.x - std::sin(rz) * v.y, std::sin(rz) * v.x + std::cos(rz) * v.y, v.z};
            };
            if (t.active)
            {
                const Vec3 d{(position.x - t.pivot.x) * t.scale.x, (position.y - t.pivot.y) * t.scale.y,
                             (position.z - t.pivot.z) * t.scale.z};
                position = t.pivot + turn(d);
                for (auto &axis : basis)
                    axis = turn(axis);
            }
            position = position + drag;
        };
    placed_effects->set_preview(geo.selection_applied, transform);
    placed_effects->step(
        view,
        [&](Vec3 at) -> std::optional<double> {
            // From just above, so an effect placed on a surface finds that surface.
            const Vec3 down{0, 0, -1};
            const auto hit = pick_surface(geo, at + Vec3{0, 0, 1}, down, down, nullptr, true, &geo.placed_effects.ids);
            return hit.id ? std::optional<double>(hit.position.z) : std::nullopt;
        },
        map_assets_geometry_revision() + shadow_geometry_stamp);
}
void Canvas::draw_placed_effects(map::ParticleViewFrame view, const Geometry &geo, const ViewEffects &effects,
                                 ID3D11ShaderResourceView *cube, ID3D11RenderTargetView *rt)
{
    const bool multisampled = msaa_samples > 1;
    if (!effect_depth_read)
    {
        effect_depth.Reset();
        effect_depth_write.Reset();
        effect_depth_srv.Reset();
        if (multisampled)
        {
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = width;
            desc.Height = height;
            desc.MipLevels = desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R32_TYPELESS;
            desc.SampleDesc.Count = 1;
            desc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
            check(device->CreateTexture2D(&desc, nullptr, &effect_depth), "Create effect depth");
            D3D11_SHADER_RESOURCE_VIEW_DESC sampled{};
            sampled.Format = DXGI_FORMAT_R32_FLOAT;
            sampled.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            sampled.Texture2D.MipLevels = 1;
            check(device->CreateShaderResourceView(effect_depth.Get(), &sampled, &effect_depth_srv),
                  "Create effect depth input");
        }
        auto *source = multisampled ? effect_depth.Get() : depth.Get();
        D3D11_DEPTH_STENCIL_VIEW_DESC desc{};
        desc.Format = DXGI_FORMAT_D32_FLOAT;
        desc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        if (multisampled)
            check(device->CreateDepthStencilView(source, &desc, &effect_depth_write), "Create effect depth target");
        desc.Flags = D3D11_DSV_READ_ONLY_DEPTH;
        check(device->CreateDepthStencilView(source, &desc, &effect_depth_read), "Create read-only effect depth");
    }
    if (multisampled)
    {
        if (!copy_scene_depth(rt, depth_view.Get(), width, height))
            return;
        context->OMSetRenderTargets(0, nullptr, nullptr);
        context->CopyResource(effect_depth.Get(), water_depth.Get());
    }
    view.color = hdr_target.Get();
    view.depth_write = multisampled ? effect_depth_write.Get() : depth_view.Get();
    view.depth_read = effect_depth_read.Get();
    view.depth = multisampled ? effect_depth_srv.Get() : scene_depth_view.Get();
    auto &nf = view.native;
    static const auto start = std::chrono::steady_clock::now();
    nf.time = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
    nf.environment_cube = effects.reflections ? cube : nullptr;
    const auto &L = geo.map_light;
    const float to_sun[3] = {float(L.to_sun.x), float(L.to_sun.y), float(L.to_sun.z)};
    const float eye[3] = {float(view.eye.x), float(view.eye.y), float(view.eye.z)};
    for (int k = 0; k < 3; ++k)
    {
        nf.camera_origin[k] = eye[k];
        nf.sun_direction[k] = L.valid ? to_sun[k] : map::kNativeDefaultToSun[k];
        nf.sun_color[k] = L.valid ? L.sun[k] : map::kNativeDefaultSun;
        nf.sky_color[k] = L.valid ? L.ambient_sky[k] : map::kNativeDefaultSky;
    }
    nf.render_target_size[0] = float(view.width);
    nf.render_target_size[1] = float(view.height);
    nf.z_near = view.near_plane;
    nf.z_far = view.far_plane;
    if (effects.fog && L.fog.valid)
        std::memcpy(nf.fog, L.fog.k, sizeof nf.fog);
    nf.vertex_displacement = effects.vertex_displacement;
    placed_effects->draw(view);
}
auto Canvas::render(unsigned w, unsigned h, const Camera &cam, const Geometry &geo, Vec3 preview /* = {} */,
                                     bool upload /* = true */, const ViewEffects &effects /* = {} */,
                                     ID3D11ShaderResourceView *cube /* = nullptr */, unsigned mip_levels /* = 1 */,
                                     const MapCubemapFace *capture /* = nullptr */,
                                     ID3D11ShaderResourceView *sky_background /* = nullptr */) -> ID3D11ShaderResourceView *
{
        last_render = std::chrono::steady_clock::now();
        check(device->GetDeviceRemovedReason(), "Map GPU availability");
        poll_counters();
        w = std::clamp(w, 1u, 8192u);
        h = std::clamp(h, 1u, 8192u);
        if (std::uint64_t(w) * h > 16777216)
        {
            double scale = std::sqrt(16777216.0 / (double(w) * h));
            w = std::max(1u, unsigned(w * scale));
            h = std::max(1u, unsigned(h * scale));
        }
        // Match other shared host canvases: render before the host's ImGui pass.
        prof("setup");
        ID3D11ShaderResourceView *empty[20] = {};
        context->PSSetShaderResources(0, 20, empty);
        context->OMSetRenderTargets(0, nullptr, nullptr);
        // Temporal AA replaces MSAA (it renders single-sample): a multisampled scene would need a depth resolve for
        // reprojection and would still leave alpha-tested foliage and specular aliased. RSR_TAA=0 forces it off.
        const bool taa_wanted = !capture && effects.temporal_aa &&
                                !(rsr::env_setting("RSR_TAA") && rsr::env_setting("RSR_TAA")[0] == '0') &&
                                !taa_failed && taa_ps;
        const bool want_msaa = effects.antialias && !taa_wanted;
        if (!capture && (w != width || h != height || want_msaa != antialias_requested))
        {
            image.Reset();
            target.Reset();
            color.Reset();
            depth_view.Reset();
            scene_depth_view.Reset();
            effect_depth_read.Reset();
            depth.Reset();
            water_depth_srv.Reset();
            water_depth_uav.Reset();
            water_depth.Reset();
            water_depth_w = water_depth_h = 0;
            occlusion_ready = false;
            if (occlusion)
                occlusion->reset();
            msaa_target.Reset();
            msaa_texture.Reset();
            width = height = 0;
            D3D11_TEXTURE2D_DESC td{};
            td.Width = w;
            td.Height = h;
            td.MipLevels = td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            check(device->CreateTexture2D(&td, nullptr, &color), "Create map render target");
            check(device->CreateRenderTargetView(color.Get(), nullptr, &target), "Create map target view");
            check(device->CreateShaderResourceView(color.Get(), nullptr, &image), "Create map image");
            auto make_hdr = [&](unsigned tw, unsigned th, ComPtr<ID3D11Texture2D> &texture,
                                ComPtr<ID3D11RenderTargetView> &rtv, ComPtr<ID3D11ShaderResourceView> &srv) {
                D3D11_TEXTURE2D_DESC desc = td;
                desc.Width = tw;
                desc.Height = th;
                desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
                texture.Reset();
                rtv.Reset();
                srv.Reset();
                check(device->CreateTexture2D(&desc, nullptr, &texture), "Create HDR viewport texture");
                check(device->CreateRenderTargetView(texture.Get(), nullptr, &rtv), "Create HDR viewport target");
                check(device->CreateShaderResourceView(texture.Get(), nullptr, &srv), "Create HDR viewport resource");
            };
            make_hdr(w, h, hdr_texture, hdr_target, hdr_view);
            make_hdr(std::max(1u, w / 4), std::max(1u, h / 4), bloom_a, bloom_a_target, bloom_a_view);
            make_hdr(std::max(1u, w / 4), std::max(1u, h / 4), bloom_b, bloom_b_target, bloom_b_view);
            // Only the scene color/depth are multisampled. Resolve linear HDR before
            // bloom and tone mapping; ImGui text and panels remain single-sample/crisp.
            // Bound additional scene target storage to256MiB and degrade4x->2x->1x.
            msaa_samples = 1;
            UINT support = 0, depth_support = 0;
            device->CheckFormatSupport(DXGI_FORMAT_R16G16B16A16_FLOAT, &support);
            device->CheckFormatSupport(DXGI_FORMAT_D32_FLOAT, &depth_support);
            constexpr UINT msaa_support =
                D3D11_FORMAT_SUPPORT_MULTISAMPLE_RESOLVE | D3D11_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET;
            for (unsigned samples : {4u, 2u, 1u})
            {
                if (samples > 1)
                {
                    UINT color_quality = 0, depth_quality = 0;
                    if (!want_msaa || std::uint64_t(w) * h * samples * 12 > 256ull * 1024 * 1024 ||
                        (support & msaa_support) != msaa_support ||
                        !(depth_support & D3D11_FORMAT_SUPPORT_DEPTH_STENCIL) ||
                        FAILED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_R16G16B16A16_FLOAT, samples,
                                                                     &color_quality)) ||
                        !color_quality ||
                        FAILED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_D32_FLOAT, samples, &depth_quality)) ||
                        !depth_quality)
                        continue;
                }
                ComPtr<ID3D11Texture2D> scene_color, scene_depth;
                ComPtr<ID3D11RenderTargetView> scene_target;
                ComPtr<ID3D11DepthStencilView> scene_depth_view;
                auto scene = td;
                scene.SampleDesc.Count = samples;
                scene.SampleDesc.Quality = 0;
                scene.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
                scene.BindFlags = D3D11_BIND_RENDER_TARGET;
                if (samples > 1 && (FAILED(device->CreateTexture2D(&scene, nullptr, &scene_color)) ||
                                    FAILED(device->CreateRenderTargetView(scene_color.Get(), nullptr, &scene_target))))
                    continue;
                scene.Format = DXGI_FORMAT_R32_TYPELESS;
                scene.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
                auto result = device->CreateTexture2D(&scene, nullptr, &scene_depth);
                if (SUCCEEDED(result))
                {
                    D3D11_DEPTH_STENCIL_VIEW_DESC dv{};
                    dv.Format = DXGI_FORMAT_D32_FLOAT;
                    dv.ViewDimension = samples > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
                    result = device->CreateDepthStencilView(scene_depth.Get(), &dv, &scene_depth_view);
                }
                if (FAILED(result))
                {
                    if (samples == 1)
                        check(result, "Create map depth buffer");
                    continue;
                }
                msaa_texture = std::move(scene_color);
                msaa_target = std::move(scene_target);
                depth = std::move(scene_depth);
                depth_view = std::move(scene_depth_view);
                msaa_samples = samples;
                D3D11_SHADER_RESOURCE_VIEW_DESC view{};
                view.Format = DXGI_FORMAT_R32_FLOAT;
                view.ViewDimension = samples > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
                if (samples == 1)
                    view.Texture2D.MipLevels = 1;
                check(device->CreateShaderResourceView(depth.Get(), &view, &this->scene_depth_view),
                      "Create viewport depth input");
                break;
            }
            antialias_requested = want_msaa;
            width = w;
            height = h;
        }
        auto *rt = capture ? capture->target : (msaa_samples > 1 ? msaa_target.Get() : hdr_target.Get());
        auto *active_depth = capture ? capture->depth : depth_view.Get();
        context->OMSetRenderTargets(1, &rt, active_depth);
        float bg[] = {.014f, .019f, .027f, 1};
        context->ClearRenderTargetView(rt, bg);
        context->ClearDepthStencilView(active_depth, D3D11_CLEAR_DEPTH, 0, 0);
        D3D11_VIEWPORT viewport{0, 0, float(w), float(h), 0, 1};
        context->RSSetViewports(1, &viewport);
        context->RSSetState(raster.Get());
        context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        context->OMSetDepthStencilState(depth_state.Get(), 0);
        auto r = cam.right(), u = cam.up(), f = cam.forward();
        view_mirrored = dot(cross(r, u), f) > 0;
        const float n = std::clamp(cam.near_plane, .000001f, 1.f);
        const float far_plane = std::max(effects.render_distance, n * 2);
        if (!capture)
            viewport_clip = {n, far_plane, std::max(effects.marker_distance, 0.f)};
        float p[24] = {float(cam.eye.x),
                       float(cam.eye.y),
                       float(cam.eye.z),
                       n,
                       float(r.x),
                       float(r.y),
                       float(r.z),
                       0,
                       float(u.x),
                       float(u.y),
                       float(u.z),
                       0,
                       float(f.x),
                       float(f.y),
                       float(f.z),
                       0,
                       cam.projection_scale * float(h) / float(w),
                       cam.projection_scale,
                       -n / (far_plane - n),
                       n * far_plane / (far_plane - n),
                       float(preview.x),
                       float(preview.y),
                       float(preview.z),
                       0};
        const bool shows_effects =
            !capture && !*profile_tag && !linear_output_only && !effects.albedo_only && !effects.lighting_only;
        if (shows_effects)
            step_placed_effects(effect_view(w, h, cam, p, far_plane), geo, preview);
        const bool effects_drawn = shows_effects && placed_effects && placed_effects->draws();
        if (!transform_constants)
        {
            D3D11_BUFFER_DESC description{};
            description.ByteWidth = 112;
            description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            check(device->CreateBuffer(&description, nullptr, &transform_constants),
                  "Create transform preview constants");
        }
        const auto &t = gizmo_transform;
        const double rx = t.rotation.x * .017453292519943295, ry = t.rotation.y * .017453292519943295,
                     rz = t.rotation.z * .017453292519943295;
        auto rotate = [&](Vec3 p) {
            p = {p.x, std::cos(rx) * p.y - std::sin(rx) * p.z, std::sin(rx) * p.y + std::cos(rx) * p.z};
            p = {std::cos(ry) * p.x + std::sin(ry) * p.z, p.y, -std::sin(ry) * p.x + std::cos(ry) * p.z};
            return Vec3{std::cos(rz) * p.x - std::sin(rz) * p.y, std::sin(rz) * p.x + std::cos(rz) * p.y, p.z};
        };
        auto x = rotate({1, 0, 0}), y = rotate({0, 1, 0}), z = rotate({0, 0, 1});
        const float sx = float(t.scale.x), sy = float(t.scale.y), sz = float(t.scale.z);
        const float parameters[28] = {
            float(x.x) * sx,  float(y.x) * sy,  float(z.x) * sz,  0,
            float(x.y) * sx,  float(y.y) * sy,  float(z.y) * sz,  0,
            float(x.z) * sx,  float(y.z) * sy,  float(z.z) * sz,  0,
            float(x.x) / sx,  float(y.x) / sy,  float(z.x) / sz,  0,
            float(x.y) / sx,  float(y.y) / sy,  float(z.y) / sz,  0,
            float(x.z) / sx,  float(y.z) / sy,  float(z.z) / sz,  0,
            float(t.pivot.x), float(t.pivot.y), float(t.pivot.z), t.active && !capture ? 1.f : 0.f};
        context->UpdateSubresource(transform_constants.Get(), 0, nullptr, parameters, 0, 0);
        auto *transform = transform_constants.Get();
        context->VSSetConstantBuffers(6, 1, &transform);
        context->CSSetConstantBuffers(6, 1, &transform);
        // Temporal AA jitter: 64-phase Halton(2,3) sub-pixel offset added to clip xy (camera right.w/up.w, NDC units)
        // for every scene pass of the main viewport. p stays unjittered: culling, occlusion and visibility caches
        // compare it and the resolve reprojects with it. Shadow maps and cubemap captures use their own cameras and
        // never see the jitter.
        const bool taa_active =
            taa_wanted && msaa_samples == 1 && depth && scene_depth_view && ensure_temporal_targets(w, h);
        bool taa_done = false;
        hdr_resolved = nullptr;
        float taa_jitter[2]{}, taa_cap = 10, taa_min_weight = 0;
        std::array<float, 24> taa_previous{};
        Vec3 taa_previous_eye{};
        if (taa_active)
        {
            const bool camera_changed = std::memcmp(taa_last_camera.data(), p, 20 * sizeof(float)) != 0,
                       scene_changed = upload ||
                                       std::memcmp(taa_last_camera.data() + 20, p + 20, 4 * sizeof(float)) != 0 ||
                                       std::memcmp(taa_last_gizmo.data(), parameters, sizeof(parameters)) != 0;
            // First frame, teleport/focus jump or snapped view: restart the history instead of reprojecting garbage.
            const Vec3 eye_step = cam.eye - taa_last_eye;
            const double turn = double(p[12]) * taa_last_camera[12] + double(p[13]) * taa_last_camera[13] +
                                double(p[14]) * taa_last_camera[14];
            if (!taa_last_active || dot(eye_step, eye_step) > 2048. * 2048. || turn < .7)
                taa_valid = false;
            // Moving: feedback ~0.9 (cap 10). Settled: the running average keeps growing to 32 samples for a stable
            // image.
            taa_static_frames =
                (camera_changed || scene_changed || !taa_valid) ? 0u : std::min(taa_static_frames + 1, 64u);
            taa_cap = float(
                std::min(10u + taa_static_frames, 64u)); /* static history averages one full 64-phase jitter cycle */
            taa_min_weight = scene_changed ? .5f : 0.f;
            taa_previous = taa_last_camera;
            taa_previous_eye = taa_last_eye;
            std::copy(std::begin(p), std::end(p), taa_last_camera.begin());
            std::copy(std::begin(parameters), std::end(parameters), taa_last_gizmo.begin());
            taa_last_eye = cam.eye;
            const unsigned phase =
                taa_frame++ % 64u + 1u; /* retail S3: 64-entry Halton(2,3) table, tsaa_numsamples 64 */
            taa_jitter[0] = halton(phase, 2) - .5f;
            taa_jitter[1] = halton(phase, 3) - .5f;
        }
        else if (!capture)
            taa_valid = false;
        if (!capture)
            taa_last_active = taa_active;
        float camera_constants[24];
        std::copy(std::begin(p), std::end(p), camera_constants);
        camera_constants[7] = 2 * taa_jitter[0] / float(w);
        camera_constants[11] = -2 * taa_jitter[1] / float(h);
        { // preview.w: viewport seconds for game-time material animation (c_uv1Translate * c_gameTime)
            static const auto viewport_start = std::chrono::steady_clock::now();
            camera_constants[23] =
                std::chrono::duration<float>(std::chrono::steady_clock::now() - viewport_start).count();
        }
        context->UpdateSubresource(constants.Get(), 0, nullptr, camera_constants, 0, 0);
        auto *cb = constants.Get();
        context->VSSetConstantBuffers(0, 1, &cb);
        context->PSSetConstantBuffers(0, 1, &cb);
        if (upload || effects.point_lights != light_enabled || length(cam.eye - light_eye) > 64)
        {
            light_eye = cam.eye;
            light_enabled = effects.point_lights;
            LightConstants lights;
            light_order.clear();
            if (effects.point_lights)
            {
                const auto total = geo.lights.size();
                light_order.resize(total);
                for (std::size_t i = 0; i < total; ++i)
                    light_order[i] = std::uint32_t(i);
                auto score = [&](std::uint32_t i) {
                    return environment_lights::priority(geo.lights[i], cam.eye);
                };
                const auto keep = std::min<std::size_t>(viewport_light_limit, total);
                if (total > keep)
                    std::nth_element(light_order.begin(), light_order.begin() + keep, light_order.end(),
                                     [&](std::uint32_t a, std::uint32_t b) { return score(a) < score(b); });
                light_order.resize(keep);
            }
            const auto count = light_order.size();
            light_active = count;
            lights.count[0] = static_cast<std::uint32_t>(count);
            for (std::size_t index = 0; index < count; ++index)
            {
                const auto &source = geo.lights[light_order[index]];
                lights.axes[index] = source.axis_outer;
                lights.shapes[index] = source.shape;
                lights.position_intensity[index] = {float(source.position.x), float(source.position.y),
                                                    float(source.position.z), source.intensity};
                lights.colors[index] = {source.color[0], source.color[1], source.color[2], source.selected ? 1.f : 0.f};
            }
            context->UpdateSubresource(lighting.Get(), 0, nullptr, &lights, 0, 0);
        }
        auto *light_buffer = lighting.Get();
        context->PSSetConstantBuffers(1, 1, &light_buffer);
        float effect_data[32] = {(!capture && effects.reflections && cube) ? 1.f : 0.f,
                                 effects.reflection_strength,
                                 effects.roughness,
                                 float(mip_levels ? mip_levels - 1 : 0),
                                 effects.bloom ? effects.bloom_strength : 0.f,
                                 effects.bloom_threshold,
                                 capture || !effects.selection_tint ? 1.f : 0.f,
                                 0,
                                 (!capture && effects.surface_grid) ? 1.f : 0.f,
                                 std::clamp(effects.grid_spacing, 1.f, 65536.f),
                                 rsr::env_setting("RSR_VIEW_UV")
                                     ? (rsr::env_setting("RSR_VIEW_UV")[0] == '2' ? 4.f : 3.f)
                                 : effects.lighting_only ? 1.f
                                 : effects.albedo_only   ? 2.f
                                                         : 0.f,
                                 0};
        if (const auto &L = geo.map_light; effects.map_lighting && L.valid)
        {
            const float e[16] = {float(L.to_sun.x),
                                 float(L.to_sun.y),
                                 float(L.to_sun.z),
                                 1,
                                 L.sun[0],
                                 L.sun[1],
                                 L.sun[2],
                                 effects.vertex_tint ? 1.f : 0.f,
                                 L.ambient_sky[0],
                                 L.ambient_sky[1],
                                 L.ambient_sky[2],
                                 L.exposure * std::clamp(effects.map_exposure, .05f, 16.f),
                                 L.ambient_ground[0],
                                 L.ambient_ground[1],
                                 L.ambient_ground[2],
                                 0};
            std::copy(e, e + 16, effect_data + 12);
        }
        ID3D11ShaderResourceView *baked_lightmap =
            effects.lightmaps ? imported_lightmap(context.Get(), geo.lightmap_path, true) : nullptr;
        effect_data[27] = baked_lightmap ? std::clamp(effects.lightmap_scale, .1f, 256.f) : 0.f;
        context->PSSetShaderResources(22, 1, &baked_lightmap);
        prof("setup-native");
        // A capture is 1 still view of its own: no blend, and the camera's blend goes on undisturbed.
        const map::NativeFogParams &fog =
            capture ? map::fog_at(geo.map_light, cam.eye)
                    : map::view_fog(geo.map_light, cam.eye,
                                    std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch())
                                        .count(),
                                    fog_view);
        if (native_stages && native_engine && effects.native_shaders)
        {
            map::NativeFrame nf;
            nf.lighting = geo.probes;
            {
                static const auto native_start = std::chrono::steady_clock::now();
                nf.time = std::chrono::duration<float>(std::chrono::steady_clock::now() - native_start).count();
            }
            nf.environment_cube = (!capture && effects.reflections) ? cube : nullptr;
            nf.camera_origin[0] = float(cam.eye.x);
            nf.camera_origin[1] = float(cam.eye.y);
            nf.camera_origin[2] = float(cam.eye.z);
            nf.render_target_size[0] = float(w);
            nf.render_target_size[1] = float(h);
            nf.z_near = n;
            nf.z_far = far_plane;
            if (effects.fog && fog.valid)
                std::memcpy(nf.fog, fog.k, sizeof nf.fog);
            if (const auto &L = geo.map_light; L.valid)
            {
                nf.sun_direction[0] = float(L.to_sun.x);
                nf.sun_direction[1] = float(L.to_sun.y);
                nf.sun_direction[2] = float(L.to_sun.z);
                for (int k = 0; k < 3; ++k)
                {
                    nf.sun_color[k] = L.sun[k];
                    nf.sky_color[k] = L.ambient_sky[k];
                }
            }
            else
            {
                for (int k = 0; k < 3; ++k)
                {
                    nf.sun_direction[k] = map::kNativeDefaultToSun[k];
                    nf.sun_color[k] = map::kNativeDefaultSun;
                    nf.sky_color[k] = map::kNativeDefaultSky;
                }
            }
            for (int k = 0; k < 3; ++k)
                prop_lighting_sky[k] = nf.sky_color[k];
            nf.vertex_displacement = effects.vertex_displacement;
            if (effects.lightmaps && !geo.lightmap_path.empty())
            {
                nf.lightmap0 = imported_lightmap(context.Get(), geo.lightmap_path, true);
                std::string second = geo.lightmap_path;
                if (const auto at = second.rfind(".lightmap.rgba"); at != std::string::npos)
                    second.replace(at, 14, ".lightmap1.rgba");
                nf.lightmap1 = imported_lightmap(context.Get(), second, false);
                if (nf.lightmap0)
                {
                    ComPtr<ID3D11Resource> res;
                    nf.lightmap0->GetResource(&res);
                    ComPtr<ID3D11Texture2D> tex;
                    if (SUCCEEDED(res.As(&tex)))
                    {
                        D3D11_TEXTURE2D_DESC td{};
                        tex->GetDesc(&td);
                        nf.lightmap_width = td.Width;
                        nf.lightmap_height = td.Height;
                    }
                }
            } /* retail CSM: place cascades for this eye (constants now, redrawn cascades in the shadow pass) */
            static const bool csm_on = [] {
                const char *v = rsr::env_setting("RSR_CSM");
                return !v || *v != '0';
            }();
            sun_todo.clear();
            if (csm_on && !capture && geo.map_light.valid)
            {
                try
                {
                    if (!sun_cascades)
                        sun_cascades = std::make_unique<MapSunCascades>(device.Get());
                    SunCascadeRequest rq;
                    rq.eye = cam.eye;
                    rq.to_sun = geo.map_light.to_sun;
                    rq.caster_stamp = sun_caster_stamp(geo);
                    sun_caster_sphere(geo, rq.caster_stamp);
                    rq.caster_center = sun_sphere_center;
                    rq.caster_radius = sun_sphere_radius;
                    rq.movers = sun_movers;
                    sun_todo = sun_cascades->plan(rq, nf.sun_shadows);
                    sun_movers.clear();
                }
                catch (const std::exception &e)
                {
                    sun_error = e.what();
                    sun_cascades.reset();
                    nf.sun_shadows = {};
                }
            }
            native_stages->update(context.Get(), nf);
            native_engine->set_texture_lod_bias(device.Get(), taa_active ? -.5f : 0.f);
            native_engine->update(context.Get(), nf);
        }
        context->UpdateSubresource(effects_buffer.Get(), 0, nullptr, effect_data, 0, 0);
        auto *effect_cb = effects_buffer.Get();
        context->PSSetConstantBuffers(3, 1, &effect_cb);
        context->PSSetShaderResources(4, 1, &cube);
        auto *sampler = sample_state.Get();
        context->PSSetSamplers(1, 1, &sampler);
        // Editor water fallback: same game height fog; with a projected sky behind, the synthesized ocean
        // fades out before the far plane so the 3D skybox continues it instead of a clipped edge.
        prof("setup-water");
        { // Ocean hand-over to the skybox ocean: retail sky blend 55000..62464 units; inside a nearer far plane the
          // band widens
            // (60..97% of it) so the fogged world ocean grades into the vista ocean instead of meeting it at a seam.
            const float sky_blend_end = std::min(62464.f, far_plane * .97f),
                        sky_blend_start = far_plane * .97f >= 62464.f ? 55000.f : sky_blend_end * .6f;
            water_preview.set_environment(effects.fog && fog.valid ? fog.k : nullptr,
                                          (sky_background && !capture) ? sky_blend_start : 0.f, sky_blend_end);
            // Ocean texture source: the map's most used surface-water material (its BSP sea), chosen from the loaded
            // chunks. Refresh first: a provider reset destroys material records, leaving last frame's chunk_bindings
            // dangling.
            update_bindings();
            const auto ocean_serial = map::map_water_detection_serial();
            if (ocean_epoch != binding_epoch || ocean_detection != ocean_serial)
            {
                std::unordered_map<const ModelMaterialBinding *, unsigned> water_votes;
                const ModelMaterialBinding *water_source = nullptr;
                unsigned water_most = 0;
                for (const auto *b : chunk_bindings)
                    if (map::map_water_texture_source(b))
                    {
                        const unsigned n = ++water_votes[b];
                        if (n > water_most || (n == water_most && water_source && b->guid < water_source->guid))
                        {
                            water_most = n;
                            water_source = b;
                        }
                    }
                ocean_source = water_source;
                ocean_epoch = binding_epoch;
                ocean_detection = ocean_serial;
            }
            const ModelMaterialBinding *water_source = ocean_source;
            water_preview.set_ocean(water_source ? water_source->texture_view(1) : nullptr,
                                    (!capture && cube) ? cube : nullptr, float(mip_levels ? mip_levels - 1 : 0));
            water_preview.set_scene_depth(nullptr);
        }
        prof("sky-copy");
        if (sky_background && !capture)
        {
            context->OMSetDepthStencilState(grid_depth_state.Get(), 0);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(post_vs.Get(), nullptr, 0);
            context->PSSetShader(sky_copy_ps.Get(), nullptr, 0);
            context->PSSetSamplers(0, 1, &sampler);
            context->PSSetShaderResources(0, 1, &sky_background);
            context->Draw(3, 0);
            context->PSSetShaderResources(0, 1, empty);
            context->OMSetDepthStencilState(depth_state.Get(), 0);
        }
        prof("ground-grid");
        if (geo.background_grid > 0 && !capture)
        {
            // Background layer: drawn before the scene without depth writes, so every surface covers it.
            const float grid_plane[4] = {geo.background_grid, float(Geometry::background_grid_height), far_plane, 0};
            context->UpdateSubresource(ground_grid_constants.Get(), 0, nullptr, grid_plane, 0, 0);
            auto *grid_cb = ground_grid_constants.Get();
            context->PSSetConstantBuffers(11, 1, &grid_cb);
            context->OMSetDepthStencilState(grid_depth_state.Get(), 0);
            context->OMSetBlendState(highlight_blend.Get(), nullptr, 0xffffffff);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(post_vs.Get(), nullptr, 0);
            context->PSSetShader(ground_grid_ps.Get(), nullptr, 0);
            context->Draw(3, 0);
            ID3D11Buffer *no_cb = nullptr;
            context->PSSetConstantBuffers(11, 1, &no_cb);
            context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
            context->OMSetDepthStencilState(depth_state.Get(), 0);
        }
        context->VSSetShader(vs.Get(), nullptr, 0);
        context->PSSetShader(ps.Get(), nullptr, 0);
        context->GSSetShader(nullptr, nullptr, 0);
        context->HSSetShader(nullptr, nullptr, 0);
        context->DSSetShader(nullptr, nullptr, 0);
        context->IASetInputLayout(layout.Get());
        prof("cull-props");
        const auto count = geo.solid.size() + geo.lines.size();
        sync_props(geo, cam, p);
        bind_props();
        if (upload && !props_unchanged && !prop_install_async)
        {
            prop_dirty = true;
            stall_note("dirty:upload");
        }
        cull_props(geo, cam, w, h, p, effects);
        play_props(geo);
        // A drag keeps portal culling: the dragged selection is never portal-hidden (selected props and chunks are
        // exempt below), and everything else stays where the camera's portal view put it.
        const bool use_portals = portals.margin_epoch == margin_epoch && effects.culling && !capture && !cam.custom &&
                                 portals.mask.accepts(geo.portal_data.get(), portal_view(cam, w, h));
        if (use_portals != portal_active)
        {
            portal_active = use_portals;
            prop_runs_serial = ~std::uint64_t{0};
        }
        sync_prop_lighting(geo, effects);
        prop_lighting_draws = 0;
        // Models and volume faces draw from their own buffers: a map without 1 brush or line still shows them.
        const bool own_buffers = !geo.props.empty() || !geo.volume_fills.empty();
        if (count || own_buffers)
        {
            update_viewport_buffer_bytes(device.Get());
            upload = upload || !world.valid || world.page_corners != world_page_corners() ||
                     world.solid != geo.solid.size() || world.line_count != geo.lines.size() || (count && chunk_tables.empty());
            if (geo.solid.size() % 3 || geo.lines.size() % 2)
                throw std::runtime_error("Map GPU primitive stream is misaligned");
            // Selection-only change or per-object splice: rewrite just the dirty vertex ranges and the affected chunk
            // flags; a splice also appends the chunks of its new ranges (only over chunk tables of this geometry).
            const bool spliced = geo.splice_serial != splice_serial_seen;
            if (upload && partial_ranges && world.valid && !chunk_tables.empty() && uploaded_vertex_count == count &&
                world.solid == geo.solid.size() && world.line_count == geo.lines.size() &&
                (!spliced || (splice_vertex_serial == geo.vertex_serial && splice_chunks_taken <= geo.splice_chunks.size())))
            {
                upload = false;
                ++selection_stamp; // shadows do not depend on selection
                if (!partial_ranges->empty())
                {
                    auto source = [&](std::size_t i) -> const Vertex & {
                        return i < geo.solid.size() ? geo.solid[i] : geo.lines[i - geo.solid.size()];
                    };
                    auto ranges = *partial_ranges;
                    std::sort(ranges.begin(), ranges.end());
                    std::vector<std::pair<std::size_t, std::size_t>> merged;
                    for (const auto &[first, n] : ranges)
                    {
                        const auto end = first + n;
                        if (!merged.empty() && first <= merged.back().second)
                            merged.back().second = std::max(merged.back().second, end);
                        else
                            merged.push_back({first, end});
                    }
                    upload_world(geo, &merged);
                    bool flags = false;
                    for (auto &chunk : chunks)
                    {
                        const std::size_t begin = chunk.draw[0], end = begin + chunk.draw[1];
                        auto it = std::lower_bound(
                            merged.begin(), merged.end(), end,
                            [](const auto &interval, std::size_t value) { return interval.first < value; });
                        const bool touched = it != merged.begin() && std::prev(it)->second > begin;
                        if (!touched)
                            continue;
                        bool selected = false;
                        for (std::size_t i = begin; i < end && i < count && !selected; ++i)
                            selected = source(i).selected != 0;
                        const std::uint32_t flag = selected ? 1u : 0u;
                        if (chunk.draw[2] != flag)
                        {
                            chunk.draw[2] = flag;
                            flags = true;
                        }
                    }
                    if (flags && !spliced)
                    {
                        upload_chunk_tables(geo.solid.size(), false);
                        visibility_ready = false;
                        cull_ready = false;
                    }
                }
                if (spliced)
                {
                    chunks.insert(chunks.end(), geo.splice_chunks.begin() + std::ptrdiff_t(splice_chunks_taken),
                                  geo.splice_chunks.end());
                    chunk_materials.insert(chunk_materials.end(),
                                           geo.splice_chunk_materials.begin() + std::ptrdiff_t(splice_chunks_taken),
                                           geo.splice_chunk_materials.end());
                    splice_chunks_taken = geo.splice_chunks.size();
                    splice_serial_seen = geo.splice_serial;
                    chunk_water_kind.clear();
                    binding_revision = ~std::uint64_t{0};
                    upload_chunk_tables(geo.solid.size(), true);
                    visibility_ready = false;
                    cull_ready = false;
                    ++shadow_geometry_stamp; // positions changed: shadows and occlusion follow
                }
            }
            partial_ranges = nullptr;
            prof("upload");
            if (upload)
            {
                uploaded_vertex_count = count;
                upload_chunks(geo);
                upload_world(geo);
            }
            // A re-upload that changed no vertex block and no chunk (e.g. a property edit on an instanced prop) keeps
            // shadows/occlusion.
            if (upload && (last_upload_blocks || !chunks_unchanged))
                ++shadow_geometry_stamp;
            prof("shadow");
            if ((effects.studio_shadows || (effects.map_lighting && effects.map_sun_shadows && geo.map_light.valid)) &&
                !capture && !geo.solid.empty())
            {
                try
                {
                    if (!studio_shadow)
                        studio_shadow = std::make_unique<MapViewportShadow>(device.Get());
                    update_bindings();
                    if (shadow_ranges_geometry != shadow_geometry_stamp || shadow_ranges_material != binding_serial)
                    {
                        shadow_ranges.clear();
                        shadow_ranges.reserve(chunks.size());
                        for (std::size_t i = 0; i < chunks.size(); ++i)
                            if (chunks[i].draw[3] == 0 && chunks[i].low[3] <= 0 && !chunk_materials[i].decal &&
                                !(chunk_bindings[i] && chunk_bindings[i]->decal))
                            {
                                const auto &c = chunks[i];
                                shadow_ranges.push_back({chunk_first(c),
                                                         c.draw[1],
                                                         UINT(chunk_page(c)),
                                                         chunk_bindings[i],
                                                         {c.low[0], c.low[1], c.low[2]},
                                                         {c.high[0], c.high[1], c.high[2]},
                                                         true});
                            }
                        shadow_ranges_geometry = shadow_geometry_stamp;
                        shadow_ranges_material = binding_serial;
                    }
                    MapViewportShadowRequest request;
                    if (effects.map_lighting && geo.map_light.valid)
                        request.light = geo.map_light.to_sun;
                    request.half_extent = std::clamp(double(effects.shadow_extent), 128., 8192.);
                    request.center = cam.eye + cam.forward() * (request.half_extent * .4);
                    const double snap = request.half_extent / 512.;
                    request.center = {std::round(request.center.x / snap) * snap,
                                      std::round(request.center.y / snap) * snap,
                                      std::round(request.center.z / snap) * snap};
                    request.vertex_stride = sizeof(Vertex);
                    request.resolution = effects.shadow_resolution;
                    request.update_hz = unsigned(effects.shadow_update_hz);
                    request.drag = preview;
                    request.geometry_stamp = shadow_geometry_stamp;
                    request.material_stamp = binding_serial;
                    request.frame_serial = ++shadow_frame_serial;
                    studio_shadow->update(world_shadow_pages(), shadow_ranges, request, shadow_error);
                }
                catch (const std::exception &e)
                {
                    shadow_error = e.what();
                    studio_shadow.reset();
                }
            }
            else
                shadow_error.clear();
            if (studio_shadow)
                studio_shadow->bind_receiver(
                    (effects.studio_shadows ||
                     (effects.map_lighting && effects.map_sun_shadows && geo.map_light.valid)) &&
                    !capture && !gizmo_transform.active && shadow_error.empty());
            else
            {
                ID3D11Buffer *none = nullptr;
                context->PSSetConstantBuffers(5, 1, &none);
                ID3D11ShaderResourceView *no_depth = nullptr;
                context->PSSetShaderResources(5, 1, &no_depth);
            }
            if (!sun_todo.empty())
            {
                prof("sun-cascades");
                render_sun_cascades(geo, cam, effects);
                if (native_engine)
                    native_engine->invalidate();
            }
            // The optional depth pass owns its pipeline. Restore the scene target,
            // camera viewport and all geometry stages before drawing the main image.
            context->OMSetRenderTargets(1, &rt, active_depth);
            context->RSSetViewports(1, &viewport);
            context->RSSetState(raster.Get());
            context->OMSetDepthStencilState(depth_state.Get(), 0);
            context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
            context->VSSetShader(vs.Get(), nullptr, 0);
            context->PSSetShader(ps.Get(), nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            context->IASetInputLayout(layout.Get());
            // Bind the packed world after the background grid has used its own stream.
            update_bindings();
            prof("chunk-cull");
            if (!chunks.empty() || own_buffers)
            {
                const std::array<float, 4> qualityKey{effects.model_lod ? effects.lod_pixels : -effects.lod_pixels,
                                                      effects.lod_bias, effects.mip_bias, float(w + h)};
                const float occlusion_travel = std::sqrt((p[0] - occlusion_camera[0]) * (p[0] - occlusion_camera[0]) +
                                                         (p[1] - occlusion_camera[1]) * (p[1] - occlusion_camera[1]) +
                                                         (p[2] - occlusion_camera[2]) * (p[2] - occlusion_camera[2]));
                const bool occlusion_moved = std::memcmp(occlusion_camera.data(), p, sizeof(p)) != 0;
                // While moving, test against the previous frame's pyramid in its own (old) view, padded by eye travel.
                const bool useOcclusion = !capture && !gizmo_transform.active && effects.occlusion && occlusion_ready &&
                                          occlusion && occlusion->width() == w && occlusion->height() == h &&
                                          occlusion_geometry == shadow_geometry_stamp &&
                                          occlusion_material == binding_serial && occlusion_quality == qualityKey &&
                                          std::memcmp(occlusion_camera.data() + 20, p + 20, 4 * sizeof(float)) == 0 &&
                                          occlusion_travel <= 1024.f;
                struct
                {
                    std::array<UINT, 4> flags;
                    std::array<float, 4> quality, occlusion;
                    std::array<float, 20> old;
                    std::array<UINT, 4> grid;
                } visibility{{UINT(chunks.size()), effects.culling ? 1u : 0u, effects.model_lod ? 1u : 0u,
                              useOcclusion ? 1u : 0u},
                             {far_plane, effects.lod_pixels, effects.lod_bias, float(h)},
                             {float(w), float(h), occlusion ? float(occlusion->mips()) : 0.f,
                              useOcclusion && occlusion_moved ? 1.f : 0.f},
                             {},
                             {}};
                if (useOcclusion)
                {
                    std::copy_n(occlusion_camera.begin(), 20, visibility.old.begin());
                    visibility.old[3] = occlusion_moved ? occlusion_travel + 8.f : 0.f;
                }
                visibility.grid[1] = std::bit_cast<UINT>(std::max(effects.marker_distance, 0.f));
                static_assert(sizeof(visibility) == sizeof(cull_state));
                const bool refresh_culling =
                    !cull_ready || gizmo_transform.active || cull_geometry != shadow_geometry_stamp ||
                    cull_material != binding_serial || std::memcmp(cull_camera.data(), p, sizeof(p)) != 0 ||
                    std::memcmp(cull_state.data(), &visibility, sizeof(visibility)) != 0;
                if (refresh_culling)
                {
                    const UINT zero[] = {0, 0, 0, 0};
                    context->ClearUnorderedAccessViewUint(counter_view.Get(), zero);
                    auto *camera = constants.Get();
                    auto *limits = cull_limits.Get();
                    context->CSSetShader(cull_shader.Get(), nullptr, 0);
                    context->CSSetConstantBuffers(0, 1, &camera);
                    context->CSSetConstantBuffers(2, 1, &limits);
                    // One dispatch per chunk table; its groups fill rows of the device's per-dimension dispatch limit.
                    for (const auto &table : chunk_tables)
                    {
                        auto local = visibility;
                        local.flags[0] = UINT(table.count);
                        const UINT groups = UINT((table.count + 63) / 64),
                                   row = std::min<UINT>(groups, D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION);
                        local.grid = {row * 64, visibility.grid[1], 0, 0};
                        context->UpdateSubresource(cull_limits.Get(), 0, nullptr, &local, 0, 0);
                        ID3D11ShaderResourceView *cullResources[] = {table.chunk_view.Get(),
                                                                     useOcclusion ? occlusion->texture() : nullptr};
                        context->CSSetShaderResources(0, 2, cullResources);
                        ID3D11UnorderedAccessView *outputs[] = {table.indirect_view.Get(), counter_view.Get()};
                        context->CSSetUnorderedAccessViews(0, 2, outputs, nullptr);
                        context->Dispatch(row, (groups + row - 1) / row, 1);
                    }
                    ID3D11UnorderedAccessView *no_outputs[] = {nullptr, nullptr};
                    context->CSSetUnorderedAccessViews(0, 2, no_outputs, nullptr);
                    ID3D11ShaderResourceView *no_chunks[2] = {};
                    context->CSSetShaderResources(0, 2, no_chunks);
                    context->CSSetShader(nullptr, nullptr, 0);
                    std::copy(std::begin(p), std::end(p), cull_camera.begin());
                    std::memcpy(cull_state.data(), &visibility, sizeof(visibility));
                    cull_geometry = shadow_geometry_stamp;
                    cull_material = binding_serial;
                    cull_ready = !gizmo_transform.active;
                    cull_counters_dirty = true;
                }
                // Editor grid is background decoration, not scene geometry. Draw it before
                // opaque surfaces and NEVER write depth: coplanar grid cannot win a depth
                // precision tie or prevent an opaque floor from covering its pixels.
                update_bindings();
                // Temporal AA resolves jittered sub-pixel samples, so textures take a small negative LOD bias while it
                // runs.
                const float texture_bias = effects.mip_bias + (taa_active ? -.5f : 0.f);
                if (!quality_sampler || sampler_bias != texture_bias || sampler_anisotropy != effects.anisotropy)
                {
                    D3D11_SAMPLER_DESC description{};
                    description.Filter = D3D11_FILTER_ANISOTROPIC;
                    description.AddressU = description.AddressV = description.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
                    description.MaxAnisotropy = std::clamp(effects.anisotropy, 1u, 16u);
                    description.MaxLOD = D3D11_FLOAT32_MAX;
                    description.MipLODBias = std::clamp(texture_bias, -2.f, 4.f);
                    quality_sampler.Reset();
                    check(device->CreateSamplerState(&description, &quality_sampler),
                          "Create viewport texture quality sampler");
                    sampler_bias = texture_bias;
                    sampler_anisotropy = effects.anisotropy;
                }
                const ModelMaterialBinding *bound_material = nullptr;
                std::array<const ModelMaterialBinding *, 3> bound_layers{};
                bool material_bound = false;
                auto bind_material = [&](const ModelMaterialBinding *binding,
                                         const std::array<const ModelMaterialBinding *, 3> *layers = nullptr) {
                    const auto incoming = layers ? *layers : std::array<const ModelMaterialBinding *, 3>{};
                    if (material_bound && binding == bound_material && incoming == bound_layers)
                        return;
                    if (!material_bound || incoming != bound_layers)
                    {
                        bound_layers = incoming;
                        for (unsigned layer = 0; layer < 3; ++layer)
                        {
                            if (incoming[layer] && *incoming[layer])
                                incoming[layer]->bind_map_layer(context.Get(), layer + 1, layer + 7);
                            else
                            {
                                ID3D11ShaderResourceView *empty[4] = {};
                                context->PSSetShaderResources(8 + layer * 4, 4, empty);
                                auto *fallback = fallback_material.Get();
                                context->PSSetConstantBuffers(layer + 7, 1, &fallback);
                            }
                            auto *sampler = quality_sampler.Get();
                            context->PSSetSamplers(layer + 3, 1, &sampler);
                        }
                    }
                    material_bound = true;
                    bound_material = binding;
                    if (test_albedo && test_material && test_sampler)
                    {
                        ID3D11ShaderResourceView *views[4] = {test_albedo.Get(), nullptr, nullptr, nullptr};
                        context->PSSetShaderResources(0, 4, views);
                        auto *parameters = test_material.Get();
                        context->PSSetConstantBuffers(4, 1, &parameters);
                        auto *sampler = test_sampler.Get();
                        context->PSSetSamplers(0, 1, &sampler);
                        context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
                        return;
                    }
                    if (binding && *binding)
                        binding->bind_map(context.Get(), 4);
                    else
                    {
                        ID3D11ShaderResourceView *none[4] = {};
                        context->PSSetShaderResources(0, 4, none);
                        auto *material = fallback_material.Get();
                        context->PSSetConstantBuffers(4, 1, &material);
                        context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
                    }
                    auto *sampler = quality_sampler.Get();
                    context->PSSetSamplers(0, 1, &sampler);
                };
                bind_material(nullptr);
                prof("vis-sort");
                const std::array<float, 5> cpuQuality{effects.culling ? 1.f : 0.f, effects.model_lod ? 1.f : 0.f,
                                                      effects.lod_pixels, effects.lod_bias, effects.render_distance};
                const bool native_grouping = native_stages && native_engine && effects.native_shaders;
                const unsigned water_revision = map::map_water_detection_serial();
                const bool classify_chunks =
                    !visibility_ready || visible_binding_epoch != binding_epoch || visible_material != binding_serial ||
                    visible_geometry != shadow_geometry_stamp + selection_stamp ||
                    visible_native_grouping != native_grouping || visible_water_serial != water_revision ||
                    visible_pass.size() != chunks.size();
                if (classify_chunks || gizmo_transform.active || visible_sky != geo.sky_props_serial ||
                    visible_capture != bool(capture) || visible_quality != cpuQuality ||
                    visible_size != std::array<unsigned, 2>{w, h} || camera_moved(visible_camera, p))
                {
                    visible_solids.clear();
                    visible_lines.clear();
                    visible_grid.clear();
                    visible_depth.resize(chunks.size());
                    visible_depth_bins.resize(chunks.size());
                    visible_pass.resize(chunks.size());
                    const auto camera_forward = cam.forward(),
                               camera_right = cam.right() * (.85 * cam.projection_scale * double(h) / std::max(1u, w)),
                               camera_up = cam.up() * (.85 * cam.projection_scale);
                    Camera relaxed_cam = cam;
                    relaxed_cam.eye = cam.eye - camera_forward * 16.;
                    auto native_chunk = [&](std::size_t i) {
                        const auto *b = chunk_bindings[i];
                        return native_grouping && b && *b && b->native && !map::map_water_preview_kind(b) &&
                               !chunk_unblended(i);
                    };
                    const auto vis_t0 = std::chrono::steady_clock::now();
                    if (classify_chunks)
                    {
                        visible_binding_epoch = binding_epoch;
                        visible_native_grouping = native_grouping;
                        visible_water_serial = water_revision;
                        visible_native.resize(chunks.size());
                        chunk_water_kind.assign(chunks.size(), 0);
                        chunk_water_serial = water_revision;
                        for (std::size_t index = 0; index < chunks.size(); ++index)
                        {
                            if (chunks[index].draw[3])
                                continue;
                            visible_native[index] = native_chunk(index) ? 1 : 0;
                            const auto *binding = chunk_bindings[index];
                            if (!(binding && *binding))
                                chunk_water_kind[index] = static_cast<signed char>(
                                    map::map_water_preview_kind_for_name(chunk_materials[index].name));
                            visible_pass[index] = chunk_materials[index].decal || (binding && binding->decal) ? 1
                                                  : binding && binding->additive                              ? 3
                                                  : binding && binding->transparent                           ? 2
                                                  : (map::map_water_preview_kind(binding) || chunk_water_kind[index])
                                                      ? 2
                                                      : 0;
                        }
                    }
                    const auto vis_t1 = std::chrono::steady_clock::now();
                    for (std::size_t index = 0; index < chunks.size(); ++index)
                    {
                        if (!visible_chunk(chunks[index], relaxed_cam, h, camera_forward, camera_right, camera_up,
                                           preview, effects))
                            continue;
                        if (capture && chunk_materials[index].name.empty() && !chunk_materials[index].guid)
                            continue;
                        if (chunks[index].draw[3] == 2)
                        {
                            if (!capture)
                                visible_grid.push_back(index);
                        }
                        else if (chunks[index].draw[3])
                        {
                            if (!capture)
                                visible_lines.push_back(index);
                        }
                        else if (const auto *only = chunk_bindings[index]; !(only && only->shadow_only))
                        {
                            visible_solids.push_back(index);
                            const auto &c = chunks[index];
                            Vec3 center{(c.low[0] + c.high[0]) * .5, (c.low[1] + c.high[1]) * .5,
                                        (c.low[2] + c.high[2]) * .5};
                            visible_depth[index] = float(dot(center - cam.eye, camera_forward));
                            visible_depth_bins[index] = int(std::floor(visible_depth[index] / 4096.f));
                        }
                    }
                    const auto vis_t2 = std::chrono::steady_clock::now();
                    // Opaque chunks: game-shader (native) chunks first, then editor-shader ones, so the 78-slot
                    // native_restore() runs once per pass instead of on every native/editor switch.
                    std::sort(visible_solids.begin(), visible_solids.end(), [&](auto a, auto b) {
                        if (visible_pass[a] != visible_pass[b])
                            return visible_pass[a] < visible_pass[b];
                        if (visible_pass[a])
                            return visible_depth[a] == visible_depth[b] ? a < b : visible_depth[a] > visible_depth[b];
                        if (const bool na = visible_native[a] != 0, nb = visible_native[b] != 0; na != nb)
                            return na;
                        if (visible_depth_bins[a] != visible_depth_bins[b])
                            return visible_depth_bins[a] < visible_depth_bins[b];
                        if (chunk_binding_groups[a] != chunk_binding_groups[b])
                            return chunk_binding_groups[a] < chunk_binding_groups[b];
                        return visible_depth[a] == visible_depth[b] ? a < b : visible_depth[a] < visible_depth[b];
                    });
                    if (static const bool trace = rsr::env_setting("RSR_STALL_TRACE") != nullptr; trace)
                    {
                        const auto vis_t3 = std::chrono::steady_clock::now();
                        auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
                        if (ms(vis_t0, vis_t3) > 1)
                        {
                            char line[200];
                            std::snprintf(line, sizeof line,
                                          "vis-sort: classify %d %.2f ms visible %.2f ms sort %.2f ms chunks %zu solids %zu",
                                          int(classify_chunks), ms(vis_t0, vis_t1), ms(vis_t1, vis_t2), ms(vis_t2, vis_t3),
                                          chunks.size(), visible_solids.size());
                            rsr::load_trace(line);
                        }
                    }
                    std::copy(std::begin(p), std::end(p), visible_camera.begin());
                    visible_geometry = shadow_geometry_stamp + selection_stamp;
                    visible_sky = geo.sky_props_serial;
                    visible_material = binding_serial;
                    visible_capture = bool(capture);
                    visible_quality = cpuQuality;
                    visible_size = {w, h};
                    visibility_ready = !gizmo_transform.active;
                }
                // Never cache a portal rejection in the wider camera-tolerant list.
                const bool filter_world = portal_active && !portal_chunks.start.empty();
                if (filter_world)
                {
                    portal_solids.clear();
                    for (auto index : visible_solids)
                    {
                        const auto *binding = chunk_bindings[index];
                        if (!chunks[index].draw[2] && portal_chunks.hidden(index, portals.mask) &&
                            !(effects.vertex_displacement && binding && binding->native &&
                              binding->native->displacement.enabled))
                            continue;
                        portal_solids.push_back(index);
                    }
                }
                const auto &draw_solids = filter_world ? portal_solids : visible_solids;
                if (static const bool trace = rsr::env_setting("RSR_STALL_TRACE") != nullptr;
                    trace && (geo.portal_data || rsr::env_setting("RSR_PORTAL_VIS")))
                {
                    char line[180];
                    std::snprintf(line, sizeof line,
                                  "portal: active=%d cells=%u/%zu props=%zu rejected=%zu chunks=%zu rejected=%zu",
                                  int(portal_active), portal_active ? portals.mask.visible : 0u,
                                  geo.portal_data ? geo.portal_data->cells.size() : std::size_t{},
                                  prop_visible - (portal_active ? portals.rejected : 0),
                                  portal_active ? portals.rejected : 0, draw_solids.size(),
                                  visible_solids.size() - draw_solids.size());
                    rsr::load_trace(line);
                }
                context->OMSetDepthStencilState(grid_depth_state.Get(), 0);
                context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
                if (!visible_grid.empty())
                {
                    bind_line_vertices();
                    for (auto index : visible_grid)
                    {
                        bind_chunk(index);
                        context->DrawInstancedIndirect(chunk_indirect(index), chunk_argument(index));
                    }
                }
                bind_world_streams();
                context->OMSetDepthStencilState(depth_state.Get(), 0);
                context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                if (!transparent_depth_state)
                {
                    D3D11_DEPTH_STENCIL_DESC description{};
                    description.DepthEnable = TRUE;
                    description.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
                    description.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
                    check(device->CreateDepthStencilState(&description, &transparent_depth_state),
                          "Create transparent depth state");
                } // Native game shaders: a material with an original game PS runs it unchanged with a signature-matched
                  // generated VS/GS
                // and engine bindings; the editor's own PS state is captured before the first native draw and restored
                // after.
                auto native_layout_instanced = [&] {
                    return props_layout;
                }; /* tracked; was an IAGetInputLayout query per material bind */
                // Imported BSP triangles are re-wound to CCW, so native world draws flip the front-face convention back
                // for SV_IsFrontFace (CULL_NONE: nothing is culled differently).
                const ModelMaterialBinding *native_last = nullptr;
                bool native_last_instanced = false, native_last_indexed = false;
                auto native_winding = [&](bool world) {
                    ID3D11RasterizerState *cur = nullptr;
                    context->RSGetState(&cur);
                    const auto culled = cull_of(cur);
                    auto *open = cull_twin(cur, D3D11_CULL_NONE);
                    ID3D11RasterizerState *want = open;
                    if (open == raster.Get() || open == raster_ccw.Get())
                        want = world ? raster_ccw.Get() : raster.Get();
                    else if (open == decal_raster.Get() || open == decal_raster_ccw.Get())
                        want = world ? decal_raster_ccw.Get() : decal_raster.Get();
                    want = cull_twin(want, culled);
                    if (want != cur)
                        context->RSSetState(want);
                    if (cur)
                        cur->Release();
                };
                auto native_restore = [&] {
                    if (!native_drawing)
                        return;
                    native_drawing = false;
                    native_last = nullptr;
                    context->PSSetShader(ps.Get(), nullptr, 0);
                    native_winding(false);
                    material_bound = false;
                    native_engine->invalidate();
                    context->VSSetShader(native_layout_instanced() ? instanced_vs.Get() : vs.Get(), nullptr, 0);
                    context->GSSetShader(nullptr, nullptr, 0);
                    // Restore only the saved editor slots some editor PS reads (native_editor_reads), batched per
                    // contiguous run.
                    auto restore_runs = [&](const auto &saved, const auto &mask, auto set) {
                        std::array<std::remove_cvref_t<decltype(saved[0].Get())>, 48> v{};
                        for (std::size_t k = 0; k < saved.size();)
                        {
                            if (!mask[k])
                            {
                                ++k;
                                continue;
                            }
                            std::size_t e = k;
                            while (e < saved.size() && mask[e])
                            {
                                v[e - k] = saved[e].Get();
                                ++e;
                            }
                            set(UINT(k), UINT(e - k), v.data());
                            k = e;
                        }
                    };
                    restore_runs(native_saved_cb, native_editor_reads.cb,
                                 [&](UINT f, UINT n, auto *p) { context->PSSetConstantBuffers(f, n, p); });
                    restore_runs(native_saved_samplers, native_editor_reads.sampler,
                                 [&](UINT f, UINT n, auto *p) { context->PSSetSamplers(f, n, p); });
                    restore_runs(native_saved_srv, native_editor_reads.srv,
                                 [&](UINT f, UINT n, auto *p) { context->PSSetShaderResources(f, n, p); });
                };
                // Debug views live in the editor shader, so they bypass the game shaders.
                const bool native_debug_view = effects.lighting_only || effects.albedo_only || effects.surface_grid ||
                                               rsr::env_setting("RSR_VIEW_UV") != nullptr;
                auto native_eligible = [&](const ModelMaterialBinding *binding, int unresolved_water) {
                    return native_stages && native_engine && effects.native_shaders && !native_debug_view && binding &&
                           *binding && binding->native && !map::map_water_preview_kind(binding) && !unresolved_water;
                };
                std::vector<std::size_t> highlight_chunks;
                auto bind_surface = [&](const ModelMaterialBinding *binding,
                                        const std::array<const ModelMaterialBinding *, 3> *layers = nullptr,
                                        int unresolved_water = 0, bool unblended = false) {
                    if (!unblended && native_eligible(binding, unresolved_water))
                    {
                        native_instanced = native_layout_instanced();
                        if (!native_drawing)
                        {
                            std::array<ID3D11Buffer *, 14> b{};
                            context->PSGetConstantBuffers(0, UINT(b.size()), b.data());
                            for (std::size_t k = 0; k < b.size(); ++k)
                                native_saved_cb[k].Attach(b[k]);
                            std::array<ID3D11SamplerState *, 16> s{};
                            context->PSGetSamplers(0, UINT(s.size()), s.data());
                            for (std::size_t k = 0; k < s.size(); ++k)
                                native_saved_samplers[k].Attach(s[k]);
                            std::array<ID3D11ShaderResourceView *, 48> t{};
                            context->PSGetShaderResources(0, UINT(t.size()), t.data());
                            for (std::size_t k = 0; k < t.size(); ++k)
                                native_saved_srv[k].Attach(t[k]);
                        }
                        const bool want_indexed = prop_indexed_bind && native_instanced && binding->native_indexed;
                        if (native_drawing && binding == native_last && native_instanced == native_last_instanced &&
                            want_indexed == native_last_indexed)
                        {
                            native_indexed_live = want_indexed;
                            native_winding(!native_instanced);
                            return;
                        }
                        const auto &native_info = want_indexed ? *binding->native_indexed : *binding->native;
                        static const bool editor_bind = [] {
                            const char *v = rsr::env_setting("RSR_NATIVE_EDITOR_BIND");
                            return v && *v == '1';
                        }();
                        if (editor_bind)
                            bind_material(binding, layers);
                        if (native_stages->bind(context.Get(), native_info, native_instanced, true))
                        {
                            if (!editor_bind)
                                binding->bind_blend(context.Get());
                            binding->bind_native(context.Get(), want_indexed);
                            // Entering from editor shading: arbitrary editor PS writes happened, forget everything.
                            // Native-to-native: only bind_material() wrote PS slots since the engine's last bind, so
                            // forget exactly those.
                            if (!native_drawing)
                                native_engine->invalidate();
                            else if (editor_bind)
                                native_engine->forget_ps_slots(native_editor_material_slots);
                            native_engine->bind(context.Get(), native_info);
                            native_winding(!native_instanced);
                            native_drawing = true;
                            native_last = binding;
                            native_last_instanced = native_instanced;
                            native_last_indexed = want_indexed;
                            native_indexed_live = want_indexed;
                            return;
                        }
                        native_indexed_live = false;
                        if (native_drawing)
                            native_restore();
                        else
                        {
                            context->GSSetShader(nullptr, nullptr, 0);
                        }
                    }
                    else
                        native_restore();
                    bind_material(binding, layers);
                    water_preview.apply(context.Get(), binding, ps.Get(), unresolved_water);
                };
                prop_native_split = native_stages && native_engine && effects.native_shaders && !native_debug_view;
                if (!capture)
                {
                    prof("tex-demand");
                    stream_demand(cam, h);
                }
                prof("props-opaque");
                auto f3all = std::chrono::steady_clock::now();
                static const void *f3main = this;
                const bool f3m = f3main == this;
                double f3sp[6], f3sc[6];
                std::copy(g_f3p, g_f3p + 6, f3sp);
                std::copy(g_f3c, g_f3c + 6, f3sc);
                prop_lighting_pass = true;
                prop_prepass_cut = true;
                draw_props(false, bind_surface);
                prop_prepass_cut = false;
                prop_lighting_pass = false;
                if (!f3m)
                {
                    std::copy(f3sp, f3sp + 6, g_f3p);
                    std::copy(f3sc, f3sc + 6, g_f3c);
                }
                else
                    g_f3p[5] +=
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - f3all).count();
                if (static const bool f3s = rsr::env_setting("RSR_F3_STATS") != nullptr; f3s && f3m)
                {
                    static int fr = 0;
                    if (++fr % 100 == 0)
                    {
                        std::fprintf(
                            stderr,
                            "F3P binds=%.0f near=%.0f far=%.0f plain=%.0f  bind=%.3f near=%.3f far=%.3f eng=%.3f "
                            "plain=%.3f total=%.3f ms\n",
                            g_f3c[0] / 100, g_f3c[1] / 100, g_f3c[2] / 100, g_f3c[3] / 100, g_f3p[0] / 100,
                            g_f3p[1] / 100, g_f3p[2] / 100, g_f3p[3] / 100, g_f3p[4] / 100, g_f3p[5] / 100);
                        for (auto &v : g_f3p)
                            v = 0;
                        for (auto &v : g_f3c)
                            v = 0;
                    }
                }
                prof("world");
                bool depth_copied = false;
                auto copy_depth = [&] {
                    depth_copied = true;
                    if (capture)
                        return;
                    prof("depth-copy");
                    auto *opaque_depth = copy_scene_depth(rt, active_depth, w, h);
                    water_preview.set_scene_depth(opaque_depth);
                    if (!native_stages || !native_engine || !effects.native_shaders || native_debug_view)
                        return;
                    native_engine->set_depth_buffer(opaque_depth);
                };
                unsigned pass = 0;
                std::size_t world_draws = 0;
                // Kind-by-name water lookups (string key + mutex) cached per chunk; chunks with the binding the
                // game-shader path just bound skip bind_surface (it would only re-query layout/rasterizer state and
                // return), so runs of a material cost one bind.
                if (const unsigned ws = map::map_water_detection_serial();
                    ws != chunk_water_serial || chunk_water_kind.size() != chunks.size())
                {
                    chunk_water_serial = ws;
                    chunk_water_kind.assign(chunks.size(), -1);
                }
                static const bool f3off = [] {
                    const char *v = rsr::env_setting("RSR_WORLD_BIND_SKIP");
                    return v && *v == '0';
                }(); /* A/B: RSR_WORLD_BIND_SKIP=0 restores per-chunk lookups and binds */
                auto chunk_water = [&](std::size_t i) {
                    // Name hints apply only to unresolved materials, just as in visible_pass.
                    // A resolved BSP or vista shader owns its blend state and native inputs.
                    if (!f3off && i < chunk_water_kind.size() && chunk_water_kind[i] >= 0)
                        return int(chunk_water_kind[i]);
                    if (const auto *b = chunk_bindings[i]; b && *b)
                        return 0;
                    if (f3off)
                        return map::map_water_preview_kind_for_name(chunk_materials[i].name);
                    if (i >= chunk_water_kind.size() || i >= chunk_materials.size())
                        return 0;
                    auto &k = chunk_water_kind[i];
                    if (k < 0)
                        k = static_cast<signed char>(map::map_water_preview_kind_for_name(chunk_materials[i].name));
                    return int(k);
                };
                for (std::size_t vi = 0; vi < draw_solids.size(); ++vi)
                {
                    const auto index = draw_solids[vi];
                    const unsigned next = visible_pass[index];
                    if (next >= 2 && !depth_copied)
                        copy_depth();
                    bool same_state = vi > 0;
                    if (next != pass)
                    {
                        same_state = false;
                        pass = next;
                        prof(pass == 1   ? "world-decal"
                             : pass == 2 ? "world-transp"
                             : pass == 3 ? "world-additive"
                                         : "world");
                        context->OMSetDepthStencilState(pass ? transparent_depth_state.Get() : depth_state.Get(), 0);
                        context->RSSetState(pass == 1 ? decal_raster.Get() : raster.Get());
                    }
                    {
                        const int water = chunk_water(index);
                        if (!(!f3off && same_state && native_drawing && !water && native_last == chunk_bindings[index] &&
                              !chunk_unblended(index)))
                        {
                            bind_surface(chunk_bindings[index], &chunk_layer_bindings[index], water,
                                         chunk_unblended(index));
                            world_cull(index);
                        }
                    }
                    if (effects.selection_tint && native_drawing && index < chunks.size() && chunks[index].draw[2])
                        highlight_chunks.push_back(index);
                    static const bool world_direct = rsr::env_setting("RSR_WORLD_DIRECT") != nullptr, skip_world = [] {
                        const char *v = rsr::env_setting("RSR_PROFILE_SKIP");
                        return v && std::strstr(v, "world");
                    }();
                    if (skip_world)
                    {
                    }
                    else if (world_direct)
                        context->DrawIndexed(chunks[index].draw[1], chunks[index].draw[0], 0);
                    else
                    {
                        // Merge runs of adjacent opaque, non-LOD, unselected chunks that share a binding group and a
                        // contiguous index range into one direct DrawIndexed (KC: ~2.8k indirect draws).
                        // Off-screen/Hi-Z-occluded members of a run are drawn anyway, which is image-identical for
                        // depth-tested opaque geometry. RSR_WORLD_MERGE=0 disables.
                        static const bool world_merge = [] {
                            const char *v = rsr::env_setting("RSR_WORLD_MERGE");
                            return v && *v == '1';
                        }(); // off by default: measured slower on KC (skips GPU chunk cull) and changed the image
                        auto mergeable = [&](std::size_t i) {
                            return visible_pass[i] == 0 && chunks[i].low[3] < 0 && chunks[i].draw[2] == 0;
                        };
                        std::uint32_t count = chunks[index].draw[1];
                        if (world_merge && mergeable(index))
                        {
                            const auto group = chunk_binding_groups[index];
                            const auto water = chunk_water(index);
                            while (vi + 1 < draw_solids.size())
                            {
                                const auto j = draw_solids[vi + 1];
                                if (!mergeable(j) || chunk_binding_groups[j] != group ||
                                    chunks[j].draw[0] != chunks[index].draw[0] + count ||
                                    chunk_page(chunks[j]) != chunk_page(chunks[index]) || chunk_water(j) != water)
                                    break;
                                count += chunks[j].draw[1];
                                ++vi;
                            }
                        }
                        ++world_draws;
                        auto issue = [&] {
                            bind_chunk(index);
                            if (count != chunks[index].draw[1])
                                context->DrawIndexed(count, chunk_first(chunks[index]), 0);
                            else
                                context->DrawIndexedInstancedIndirect(chunk_indirect(index), chunk_argument(index));
                        };
                        // Retail alpha test in the depth prepass (ModelMaterialBinding::prepass): depth from the cut
                        // material's game PS, then the colour PS at equal depth. Opaque game-shader draws of such
                        // materials only; every other chunk keeps its single draw.
                        const auto *cut = pass == 0 ? chunk_bindings[index] : nullptr;
                        if (cut && depth_equal_state && depth_only_blend && *cut && cut->prepass && *cut->prepass &&
                            native_eligible(cut, chunk_water(index)) && !chunk_unblended(index))
                        {
                            ID3D11DepthStencilState *held = nullptr;
                            UINT held_ref = 0;
                            context->OMGetDepthStencilState(&held, &held_ref);
                            bind_surface(cut->prepass.get());
                            world_cull(index);
                            context->OMSetBlendState(depth_only_blend.Get(), nullptr, 0xffffffff);
                            issue();
                            bind_surface(cut, &chunk_layer_bindings[index], chunk_water(index));
                            world_cull(index);
                            context->OMSetDepthStencilState(depth_equal_state.Get(), 0);
                            issue();
                            context->OMSetDepthStencilState(held, held_ref);
                            if (held)
                                held->Release();
                        }
                        else
                            issue();
                    }
                }
                if (static const bool merge_stats = rsr::env_setting("RSR_WORLD_MERGE_STATS") != nullptr; merge_stats)
                    std::fprintf(stderr, "world-draws %zu of %zu solids\n", world_draws, draw_solids.size());
                if (!depth_copied)
                    copy_depth();
                context->RSSetState(raster.Get());
                prof("props-translucent");
                prop_lighting_pass = true;
                prop_sort_eye = cam.eye;
                draw_props(true, bind_surface);
                prop_lighting_pass = false;
                native_restore();
                water_preview.apply(context.Get(), nullptr, ps.Get());
                // Selected game-shaded surfaces: redraw with an equal-depth orange overlay (biased like decals so it
                // wins the depth test).
                prof("highlight");
                if (highlight_ps && !capture && effects.selection_tint && native_stages && native_engine &&
                    effects.native_shaders &&
                    !native_debug_view)
                {
                    bool any_prop = false;
                    prop_highlight_models.assign(prop_slots.size(), 0);
                    if (prop_visible && instance_buffer)
                        for (std::size_t b = 0; b < prop_counts.size() && b < prop_offsets.size(); ++b)
                        {
                            const std::size_t m = b / kPropLods;
                            if (prop_highlight_models[m])
                                continue;
                            const std::size_t first = prop_offsets[b],
                                              end = std::min<std::size_t>(first + prop_counts[b], prop_upload.size());
                            for (std::size_t i = first; i < end; ++i)
                                if (prop_upload[i].extra[0] > 0)
                                {
                                    prop_highlight_models[m] = 1;
                                    any_prop = true;
                                    break;
                                }
                        }
                    if (any_prop || !highlight_chunks.empty())
                    {
                        context->OMSetBlendState(highlight_blend.Get(), nullptr, 0xffffffff);
                        context->OMSetDepthStencilState(transparent_depth_state.Get(), 0);
                        context->RSSetState(decal_raster.Get());
                        context->PSSetShader(highlight_ps.Get(), nullptr, 0);
                        context->GSSetShader(nullptr, nullptr, 0);
                        if (any_prop)
                        {
                            prop_model_filter = &prop_highlight_models;
                            auto bind_highlight = [&](const ModelMaterialBinding *b,
                                                      const std::array<const ModelMaterialBinding *, 3> *) {
                                return native_eligible(b, 0);
                            };
                            draw_props(false, bind_highlight);
                            context->OMSetDepthStencilState(transparent_depth_state.Get(), 0);
                            draw_props(true, bind_highlight);
                            prop_model_filter = nullptr;
                            context->OMSetDepthStencilState(transparent_depth_state.Get(), 0);
                        }
                        context->RSSetState(decal_raster.Get());
                        for (auto index : highlight_chunks)
                        {
                            bind_chunk(index);
                            context->DrawIndexedInstancedIndirect(chunk_indirect(index), chunk_argument(index));
                        }
                        context->RSSetState(raster.Get());
                        context->OMSetDepthStencilState(depth_state.Get(), 0);
                        context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
                        context->PSSetShader(ps.Get(), nullptr, 0);
                    }
                }
                // Blend painting: layer amounts, then the brush material inside the brush, over the visible terrain.
                if (blend_overlay && !capture)
                {
                    const auto overlay = std::move(*blend_overlay);
                    blend_overlay.reset();
                    BlendOverlayConstants values{};
                    for (int i = 0; i < 3; ++i)
                    {
                        values.centre[i] = overlay.centre[std::size_t(i)];
                        values.normal[i] = overlay.normal[std::size_t(i)];
                        values.tangent[i] = overlay.tangent[std::size_t(i)];
                        values.bitangent[i] = overlay.bitangent[std::size_t(i)];
                    }
                    values.centre[3] = overlay.radius;
                    values.normal[3] = overlay.hardness;
                    values.tangent[3] = float(overlay.falloff);
                    values.bitangent[3] = overlay.square ? 1.f : 0.f;
                    values.options[2] = overlay.projected ? 1.f : 0.f;
                    std::array<std::size_t, 4> colour_layers{0, 1, 2, 3};
                    auto set_colours = [&](const std::array<std::size_t, 4> &layers) {
                        for (std::size_t i = 0; i < layers.size(); ++i)
                            if (layers[i] < overlay.colours.size())
                                std::copy(overlay.colours[layers[i]].begin(), overlay.colours[layers[i]].end(),
                                          values.colours[i]);
                        colour_layers = layers;
                    };
                    set_colours(colour_layers);
                    auto begin_overlay = [&](ID3D11PixelShader *shader) {
                        context->UpdateSubresource(blend_overlay_constants.Get(), 0, nullptr, &values, 0, 0);
                        auto *buffer = blend_overlay_constants.Get();
                        context->PSSetConstantBuffers(13, 1, &buffer);
                        context->PSSetShader(shader, nullptr, 0);
                        context->GSSetShader(nullptr, nullptr, 0);
                        context->OMSetBlendState(highlight_blend.Get(), nullptr, 0xffffffff);
                        context->OMSetDepthStencilState(transparent_depth_state.Get(), 0);
                        context->RSSetState(decal_raster.Get());
                    };
                    // The parts of the visible chunks inside the wanted terrains (ranges are sorted, never overlap).
                    auto draw_terrain = [&](bool brush_only) {
                        for (const auto index : visible_solids)
                        {
                            const auto &chunk = chunks[index];
                            const std::size_t first = chunk.draw[0], end = first + chunk.draw[1];
                            auto range = std::upper_bound(
                                overlay.ranges.begin(), overlay.ranges.end(), first,
                                [](std::size_t at, const MapBlendOverlay::Range &r) { return at < r.first + r.count; });
                            bool bound = false;
                            for (; range != overlay.ranges.end() && range->first < end; ++range)
                            {
                                if (brush_only && !range->brush)
                                    continue;
                                if (!std::exchange(bound, true))
                                    bind_chunk(index);
                                if (overlay.amounts && range->layers != colour_layers)
                                {
                                    set_colours(range->layers);
                                    context->UpdateSubresource(blend_overlay_constants.Get(), 0, nullptr, &values, 0, 0);
                                }
                                const auto low = std::max(first, range->first),
                                           high = std::min(end, range->first + range->count);
                                if (low == first && high == end)
                                    context->DrawIndexedInstancedIndirect(chunk_indirect(index), chunk_argument(index));
                                else
                                    context->DrawIndexed(UINT(high - low), UINT(chunk_first(chunk) + (low - first)), 0);
                            }
                        }
                    };
                    if (overlay.amounts)
                    {
                        begin_overlay(blend_amounts_ps.Get());
                        draw_terrain(false);
                    }
                    if (!overlay.ghosts.empty())
                    {
                        std::lock_guard lock(map_assets_mutex());
                        for (const auto &ghost : overlay.ghosts)
                        {
                            const auto *binding = map_assets_get_material(ghost.material);
                            if (!binding || !*binding)
                            {
                                map_assets_request_material_visible(ghost.material);
                                continue;
                            }
                            bind_material(binding);
                            values.options[0] = ghost.amount;
                            values.options[1] = ghost.later;
                            begin_overlay(blend_ghost_ps.Get());
                            draw_terrain(true);
                        }
                    }
                    bind_material(nullptr);
                    material_bound = false;
                    context->RSSetState(raster.Get());
                    context->OMSetDepthStencilState(depth_state.Get(), 0);
                    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
                    context->PSSetShader(ps.Get(), nullptr, 0);
                }
                if (!capture)
                    draw_volume_fills(geo);
                // Temporal AA resolve: after every scene pass (opaque, decal, transparent, props, water) and the
                // selection tint, which stays in the scene so it is antialiased and reprojected with its surface.
                // Editor lines (wireframe, outlines, markers) then draw unjittered on the resolved HDR image without a
                // depth target: their pixel shader tests against the jittered depth copy with a 3x3 tolerance, so they
                // stay crisp and never enter (or fade/smear through) the history.
                prof("taa");
                if (taa_active && temporal_resolve(w, h, rt, active_depth, p, taa_previous, cam.eye - taa_previous_eye,
                                                   taa_jitter, taa_cap, taa_min_weight,
                                                   !visible_lines.empty() || effects_drawn))
                {
                    taa_done = true;
                    context->UpdateSubresource(constants.Get(), 0, nullptr, p, 0, 0);
                    auto *camera_cb = constants.Get();
                    context->VSSetConstantBuffers(0, 1, &camera_cb);
                    context->PSSetConstantBuffers(0, 1, &camera_cb);
                    context->OMSetRenderTargets(1, &rt, nullptr);
                    context->RSSetViewports(1, &viewport);
                    context->RSSetState(raster.Get());
                    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
                    context->OMSetDepthStencilState(overlay_depth_state.Get(), 0);
                    context->VSSetShader(vs.Get(), nullptr, 0);
                    context->GSSetShader(nullptr, nullptr, 0);
                    context->IASetInputLayout(layout.Get());
                    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                    auto *overlay_depth =
                        rsr::env_setting("RSR_FP_LEGACY_COPIES")
                            ? water_depth_srv.Get()
                            : scene_depth_view
                                  .Get(); /* DSV detached above: sample the live single-sample depth (TEMP gate) */
                    context->PSSetShaderResources(24, 1, &overlay_depth);
                    context->PSSetShader(ps.Get(), nullptr, 0);
                    material_bound = false;
                }
                prof("lines");
                if (!visible_lines.empty())
                {
                    context->OMSetDepthStencilState(taa_done ? overlay_depth_state.Get() : depth_state.Get(), 0);
                    bind_material(nullptr);
                    if (taa_done)
                        context->PSSetShader(overlay_ps.Get(), nullptr, 0);
                    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
                    bind_line_vertices();
                    for (auto index : visible_lines)
                    {
                        bind_chunk(index);
                        context->DrawInstancedIndirect(chunk_indirect(index), chunk_argument(index));
                    }
                }
                if (taa_done)
                {
                    ID3D11ShaderResourceView *no_depth = nullptr;
                    context->PSSetShaderResources(24, 1, &no_depth);
                    context->PSSetShader(ps.Get(), nullptr, 0);
                    context->OMSetRenderTargets(1, &rt, active_depth);
                    context->OMSetDepthStencilState(depth_state.Get(), 0);
                }
                if (!capture && cull_counters_dirty && stage_counters(geo.solid.size() / 3))
                    cull_counters_dirty = false;
            }
        }
        if (!count && !own_buffers && world.valid)
            world = {};
        if (!count || chunks.empty())
        {
            chunks.clear();
            last_culling = {0, 0, 0, 0, true};
            read_serial = ++submitted_serial;
        }
        context->OMSetRenderTargets(0, nullptr, nullptr);
        context->PSSetShaderResources(0, 20, empty);
        if (capture)
            return nullptr;
        // Nothing drawable (empty map / no chunks): still resolve, so background and sky keep a consistent history.
        if (taa_active && !taa_done)
        {
            taa_done = temporal_resolve(w, h, rt, active_depth, p, taa_previous, cam.eye - taa_previous_eye, taa_jitter,
                                        taa_cap, taa_min_weight, effects_drawn);
            context->OMSetRenderTargets(0, nullptr, nullptr);
        }
        prof("hiz");
        if (!capture && !gizmo_transform.active && effects.occlusion && scene_depth_view && !chunks.empty())
        {
            const std::array<float, 4> qualityKey{effects.model_lod ? effects.lod_pixels : -effects.lod_pixels,
                                                  effects.lod_bias, effects.mip_bias, float(w + h)};
            if (!occlusion)
                occlusion = std::make_unique<MapViewportOcclusion>(device.Get());
            if (!occlusion_ready || occlusion->width() != w || occlusion->height() != h ||
                occlusion_geometry != shadow_geometry_stamp || occlusion_material != binding_serial ||
                occlusion_quality != qualityKey || std::memcmp(occlusion_camera.data(), p, sizeof(p)) != 0)
            {
                if (!occlusion_ready || occlusion_geometry != shadow_geometry_stamp ||
                    occlusion_material != binding_serial || occlusion_quality != qualityKey)
                    occlusion->discard_cpu();
                occlusion_ready = occlusion->build(scene_depth_view.Get(), occlusion_error, true, p);
                if (occlusion_ready)
                {
                    std::copy(std::begin(p), std::end(p), occlusion_camera.begin());
                    occlusion_geometry = shadow_geometry_stamp;
                    occlusion_material = binding_serial;
                    occlusion_quality = qualityKey;
                }
            }
        }
        else if (!capture)
            occlusion_ready = false;
        prof("post");
        context->PSSetConstantBuffers(3, 1, &effect_cb);
        if (msaa_samples > 1)
            context->ResolveSubresource(hdr_texture.Get(), 0, msaa_texture.Get(), 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
        if (effects_drawn)
        {
            // On the resolved image, so moving particles never enter the temporal history.
            prof("particles");
            draw_placed_effects(effect_view(w, h, cam, p, far_plane), geo, effects, cube, rt);
            prof("post");
            context->GSSetShader(nullptr, nullptr, 0);
            context->RSSetState(raster.Get());
            context->PSSetShaderResources(0, 20, empty);
            context->PSSetConstantBuffers(3, 1, &effect_cb);
        }
        context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        context->PSSetSamplers(0, 1, &sampler);
        context->OMSetDepthStencilState(nullptr, 0);
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(post_vs.Get(), nullptr, 0);
        auto pass = [&](ID3D11RenderTargetView *destination, ID3D11PixelShader *pixel, ID3D11ShaderResourceView *source,
                        ID3D11ShaderResourceView *bloom, unsigned pw, unsigned ph, float dx = 0, float dy = 0) {
            context->PSSetShaderResources(0, 3, empty);
            context->OMSetRenderTargets(1, &destination, nullptr);
            D3D11_VIEWPORT vp{0, 0, float(pw), float(ph), 0, 1};
            context->RSSetViewports(1, &vp);
            effect_data[6] = dx;
            effect_data[7] = dy;
            if (pixel == composite_ps.Get() && !capture && effects.map_lighting && !effects.albedo_only &&
                !effects.lighting_only)
                correction_gpu.bind(device.Get(), context.Get(), geo.corrections, effect_data + 28);
            context->UpdateSubresource(effects_buffer.Get(), 0, nullptr, effect_data, 0, 0);
            ID3D11ShaderResourceView *resources[] = {source, bloom};
            context->PSSetShaderResources(0, 2, resources);
            context->PSSetShader(pixel, nullptr, 0);
            context->Draw(3, 0);
            context->OMSetRenderTargets(0, nullptr, nullptr);
        };
        auto bw = std::max(1u, w / 4), bh = std::max(1u, h / 4);
        if (effects.bloom)
        {
            pass(bloom_a_target.Get(), bright_ps.Get(), linear_image(), nullptr, bw, bh);
            pass(bloom_b_target.Get(), blur_ps.Get(), bloom_a_view.Get(), nullptr, bw, bh, 1.f / bw, 0);
            pass(bloom_a_target.Get(), blur_ps.Get(), bloom_b_view.Get(), nullptr, bw, bh, 0, 1.f / bh);
        }
        else
        {
            float black[4] = {};
            context->ClearRenderTargetView(bloom_a_target.Get(), black);
        }
        effect_data[11] = taa_done ? std::clamp(rsr::env_setting("RSR_TAA_SHARPEN")
                                                    ? float(std::atof(rsr::env_setting("RSR_TAA_SHARPEN")))
                                                    : effects.taa_sharpness,
                                                0.f, 1.f)
                                   : 0.f;
        if (!linear_output_only || rsr::env_setting("RSR_FP_LEGACY_COPIES"))
            pass(target.Get(), composite_ps.Get(), linear_image(), bloom_a_view.Get(), w, h, 0,
                 taa_done ? 0.f : nan_view_mode());
        effect_data[11] = 0;
        context->PSSetShaderResources(0, 5, empty);
        prof("after");
        if (auto &g = rsr::map_profile::profiler(); g.enabled && !*profile_tag)
        {
            char t[256];
            std::snprintf(t, sizeof t, "chunks %zu/%zu tris %zu/%zu solids %zu props %zu tris %llu probe-draws %u",
                          last_culling.visible_chunks, last_culling.total_chunks, last_culling.submitted_triangles,
                          last_culling.total_triangles, visible_solids.size(), prop_visible,
                          (unsigned long long)prop_triangles, unsigned(prop_lighting_draws));
            g.note = t;
        }
        return image.Get();
    }


// The real mesh of a model as a hologram: the LOD the game would show at this distance, default body, shaded by facing
// and drawn back to front, translucent over the viewport. A GPU layer: each model LOD's positions and triangles are
// uploaded once and drawn through an ImGui callback with the camera projection in a vertex shader, so moving the
// hologram only changes its constants. Triangles are ordered back to front along the view direction in model space,
// which a pure move never changes; they are re-sorted only when the camera or the model's turn changes it.
namespace
{
struct GhostMesh
{
    std::weak_ptr<const ModelPreview> model;
    const ModelPreview *source{};
    std::uint32_t lod{};
    std::vector<PreviewVec3> positions;
    std::vector<std::uint32_t> triangles; // 3 per triangle
    std::vector<PreviewVec3> centroids;
    std::vector<std::uint32_t> order, sorted;
    std::array<double, 3> sorted_for{std::nan(""), 0, 0};
    ComPtr<ID3D11Buffer> vertices, indices;
    bool indices_dirty{true};
    int used{-1}; // ImGui frame of the last draw
};
struct GhostConstants
{
    float axis[3][4];
    float origin[4]; // model origin relative to the eye
    float forward[4], right[4], up[4];
    float screen[4];  // viewport centre x, y; focal length in pixels
    float display[4]; // ImGui display rectangle: x, y, width, height
    float color[4];
    float light[4];
};
struct GhostDraw
{
    GhostMesh *mesh{};
    GhostConstants constants{};
};
struct GhostRenderer
{
    std::vector<std::unique_ptr<GhostMesh>> meshes;
    std::vector<std::unique_ptr<GhostDraw>> draws; // this frame's records, read by the render callbacks
    int frame{-1};
    ID3D11Device *device{};
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> constants;
    bool failed{};
};
GhostRenderer &ghosts()
{
    static GhostRenderer r;
    return r;
}
constexpr char ghost_source[] = R"(cbuffer Ghost : register(b0)
{
    float4 axis0, axis1, axis2, origin, forward, right, up, screen, display, color, light;
};
struct V { float4 position : SV_Position; float3 world : WORLD; };
V vs_main(float3 p : POSITION)
{
    V o;
    float3 rel = origin.xyz + axis0.xyz * p.x + axis1.xyz * p.y + axis2.xyz * p.z;
    float z = dot(rel, forward.xyz);
    float sx = screen.x * z + dot(rel, right.xyz) * screen.z; // screen x times z
    float sy = screen.y * z - dot(rel, up.xyz) * screen.z;
    o.position = float4((sx - display.x * z) * 2 / display.z - z, z - (sy - display.y * z) * 2 / display.w, z - 1, z);
    o.world = rel;
    return o;
}
float4 ps_main(V v) : SV_Target
{
    float3 n = cross(ddx(v.world), ddy(v.world));
    float l = length(n);
    float shade = .45 + .55 * (l > 0 ? abs(dot(n / l, light.xyz)) : 1);
    return float4(color.rgb * shade, color.a);
}
)";
bool ghost_shaders(GhostRenderer &r, ID3D11Device *device)
{
    if (r.device != device)
    {
        r.vs.Reset();
        r.ps.Reset();
        r.layout.Reset();
        r.constants.Reset();
        for (auto &m : r.meshes)
        {
            m->vertices.Reset();
            m->indices.Reset();
            m->indices_dirty = true;
        }
        r.device = device;
        r.failed = false;
    }
    if (r.vs || r.failed)
        return !r.failed;
    ComPtr<ID3DBlob> vs, ps, errors;
    const D3D11_INPUT_ELEMENT_DESC element{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(GhostConstants);
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    r.failed =
        FAILED(rsr::compile_shader_cached(ghost_source, sizeof(ghost_source) - 1, "placement hologram", nullptr,
                                          nullptr, "vs_main", "vs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &vs,
                                          &errors)) ||
        FAILED(rsr::compile_shader_cached(ghost_source, sizeof(ghost_source) - 1, "placement hologram", nullptr,
                                          nullptr, "ps_main", "ps_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &ps,
                                          &errors)) ||
        FAILED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &r.vs)) ||
        FAILED(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &r.ps)) ||
        FAILED(device->CreateInputLayout(&element, 1, vs->GetBufferPointer(), vs->GetBufferSize(), &r.layout)) ||
        FAILED(device->CreateBuffer(&cb, nullptr, &r.constants));
    if (r.failed)
    {
        rsr::load_trace("placement hologram: GPU shaders unavailable" +
                        (errors ? ": " + std::string(static_cast<const char *>(errors->GetBufferPointer()),
                                                     errors->GetBufferSize())
                                : std::string()));
        r.vs.Reset();
    }
    return !r.failed;
}
void ghost_render(const ImDrawList *, const ImDrawCmd *cmd)
{
    auto &r = ghosts();
    const auto *draw = static_cast<const GhostDraw *>(cmd->UserCallbackData);
    auto *rs = static_cast<ImGui_ImplDX11_RenderState *>(ImGui::GetPlatformIO().Renderer_RenderState);
    if (!draw || !rs || !rs->Device || !rs->DeviceContext || !ghost_shaders(r, rs->Device))
        return;
    auto &m = *draw->mesh;
    auto *device = rs->Device;
    auto *context = rs->DeviceContext;
    if (!m.vertices)
    {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = UINT(m.positions.size() * sizeof(PreviewVec3));
        d.Usage = D3D11_USAGE_IMMUTABLE;
        d.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        const D3D11_SUBRESOURCE_DATA data{m.positions.data(), 0, 0};
        if (FAILED(device->CreateBuffer(&d, &data, &m.vertices)))
            return;
    }
    if (!m.indices)
    {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = UINT(m.sorted.size() * sizeof(std::uint32_t));
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_INDEX_BUFFER;
        const D3D11_SUBRESOURCE_DATA data{m.sorted.data(), 0, 0};
        if (FAILED(device->CreateBuffer(&d, &data, &m.indices)))
            return;
        m.indices_dirty = false;
    }
    else if (m.indices_dirty)
    {
        context->UpdateSubresource(m.indices.Get(), 0, nullptr, m.sorted.data(), 0, 0);
        m.indices_dirty = false;
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(r.constants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        return;
    std::memcpy(mapped.pData, &draw->constants, sizeof(GhostConstants));
    context->Unmap(r.constants.Get(), 0);
    const ImVec2 at = draw->constants.display[2] > 0 ? ImVec2{draw->constants.display[0], draw->constants.display[1]}
                                                     : ImVec2{};
    const D3D11_RECT clip{LONG(cmd->ClipRect.x - at.x), LONG(cmd->ClipRect.y - at.y), LONG(cmd->ClipRect.z - at.x),
                          LONG(cmd->ClipRect.w - at.y)};
    if (clip.right <= clip.left || clip.bottom <= clip.top)
        return;
    context->RSSetScissorRects(1, &clip);
    const UINT stride = sizeof(PreviewVec3), offset = 0;
    ID3D11Buffer *vb = m.vertices.Get(), *cbuffer = r.constants.Get();
    context->IASetInputLayout(r.layout.Get());
    context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
    context->IASetIndexBuffer(m.indices.Get(), DXGI_FORMAT_R32_UINT, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(r.vs.Get(), nullptr, 0);
    context->VSSetConstantBuffers(0, 1, &cbuffer);
    context->PSSetShader(r.ps.Get(), nullptr, 0);
    context->PSSetConstantBuffers(0, 1, &cbuffer);
    context->DrawIndexed(UINT(m.sorted.size()), 0, 0);
}
// The model's triangles of one LOD and body (valid indices only), ready to sort.
void ghost_fill(GhostMesh &m, const ModelPreview &model)
{
    m.positions.resize(model.vertices.size());
    for (std::size_t i = 0; i < model.vertices.size(); ++i)
        m.positions[i] = model.vertices[i].position;
    for (const auto &sm : model.submeshes)
    {
        if (sm.lod != m.lod || sm.bodymodel != 0)
            continue;
        for (std::uint32_t i = sm.first_index; i + 2 < sm.first_index + sm.index_count && i + 2 < model.indices.size();
             i += 3)
        {
            const auto a = model.indices[i], b = model.indices[i + 1], c = model.indices[i + 2];
            if (a >= model.vertices.size() || b >= model.vertices.size() || c >= model.vertices.size())
                continue;
            m.triangles.insert(m.triangles.end(), {a, b, c});
            PreviewVec3 centre{};
            for (int k = 0; k < 3; ++k)
                centre[k] = (m.positions[a][k] + m.positions[b][k] + m.positions[c][k]) / 3;
            m.centroids.push_back(centre);
        }
    }
    m.order.resize(m.centroids.size());
    std::iota(m.order.begin(), m.order.end(), 0u);
    m.sorted.resize(m.triangles.size());
}
} // namespace

bool model_hologram(const State &s, const std::shared_ptr<const ModelPreview> &model, const placement::ModelFrame &frame,
                    ImU32 color, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    auto &r = ghosts();
    if (!model || r.failed)
        return false;
    const int now = ImGui::GetFrameCount();
    if (r.frame != now)
    {
        // The previous frame's records were rendered; meshes not drawn then are released.
        r.draws.clear();
        std::erase_if(r.meshes, [&](const auto &m) { return m->used < r.frame || m->model.expired(); });
        r.frame = now;
    }
    const Vec3 eye = s.camera.eye, forward = s.camera.forward();
    const auto lo = model->bounds_min, hi = model->bounds_max;
    const double distance =
        length(frame(PreviewVec3{(lo[0] + hi[0]) * .5f, (lo[1] + hi[1]) * .5f, (lo[2] + hi[2]) * .5f}) - eye);
    std::uint32_t lod = 0;
    for (std::size_t i = 0; i < model->lod_distances.size(); ++i)
        if (model->lod_distances[i] > 0 && distance >= model->lod_distances[i])
            lod = std::uint32_t(i);
    bool any = false;
    for (const auto &m : model->submeshes)
        any |= m.lod == lod && m.bodymodel == 0;
    if (!any)
        lod = 0;
    // Back to front: a triangle's depth is its model-space centroid along the view direction in model space.
    const Vec3 axis[3] = {frame.axes[0] * frame.scale, frame.axes[1] * frame.scale, frame.axes[2] * frame.scale};
    const std::array<double, 3> view{dot(axis[0], forward), dot(axis[1], forward), dot(axis[2], forward)};
    // One mesh per model, LOD and order: another draw of the same model this frame with another order gets its own.
    GhostMesh *mesh = nullptr;
    for (auto &m : r.meshes)
        if (m->source == model.get() && !m->model.expired() && m->model.lock() == model && m->lod == lod &&
            (m->used != now || m->sorted_for == view))
        {
            mesh = m.get();
            if (m->sorted_for == view)
                break;
        }
    if (!mesh)
    {
        auto m = std::make_unique<GhostMesh>();
        m->model = model;
        m->source = model.get();
        m->lod = lod;
        ghost_fill(*m, *model);
        mesh = r.meshes.emplace_back(std::move(m)).get();
    }
    mesh->used = now;
    if (mesh->triangles.empty())
        return false; // nothing to show at this LOD: the caller draws the marker box instead of nothing
    if (mesh->sorted_for != view)
    {
        std::vector<float> depth(mesh->centroids.size());
        for (std::size_t t = 0; t < depth.size(); ++t)
        {
            const auto &c = mesh->centroids[t];
            depth[t] = float(c[0] * view[0] + c[1] * view[1] + c[2] * view[2]);
        }
        std::sort(mesh->order.begin(), mesh->order.end(),
                  [&](std::uint32_t a, std::uint32_t b) { return depth[a] > depth[b]; });
        for (std::size_t i = 0; i < mesh->order.size(); ++i)
            std::memcpy(&mesh->sorted[i * 3], &mesh->triangles[std::size_t(mesh->order[i]) * 3],
                        3 * sizeof(std::uint32_t));
        mesh->sorted_for = view;
        mesh->indices_dirty = true;
    }
    auto record = std::make_unique<GhostDraw>();
    record->mesh = mesh;
    auto &k = record->constants;
    const Vec3 rel = frame.origin - eye, right = s.camera.right(), up = s.camera.up();
    const Vec3 light = normalized(Vec3{.3, .2, .93});
    auto put = [](float *out, Vec3 v) {
        out[0] = float(v.x);
        out[1] = float(v.y);
        out[2] = float(v.z);
    };
    for (int i = 0; i < 3; ++i)
        put(k.axis[i], axis[i]);
    put(k.origin, rel);
    put(k.forward, forward);
    put(k.right, right);
    put(k.up, up);
    put(k.light, light);
    k.screen[0] = origin.x + size.x * .5f;
    k.screen[1] = origin.y + size.y * .5f;
    k.screen[2] = float(size.y * .8660254);
    const auto *viewport = ImGui::GetWindowViewport();
    k.display[0] = viewport->Pos.x;
    k.display[1] = viewport->Pos.y;
    k.display[2] = viewport->Size.x;
    k.display[3] = viewport->Size.y;
    const ImVec4 base = ImGui::ColorConvertU32ToFloat4(color);
    k.color[0] = base.x;
    k.color[1] = base.y;
    k.color[2] = base.z;
    k.color[3] = base.w * .55f;
    draw->AddCallback(ghost_render, r.draws.emplace_back(std::move(record)).get());
    draw->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
    return true;
}

} // namespace map_editor_detail

} // namespace rsr
