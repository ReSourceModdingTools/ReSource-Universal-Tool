// Background material role index for the editor pickers (rsr/map_material_roles.hpp).
// Roles come from format data, never names: MATL render state (blend enable, depth-bias decal flag), the material's
// shader family and the shader set's reflected pixel shader (RPAK); the VMT shader and $decal (VPK).
// Classification runs on every CPU the process may use (below-normal priority, the UI thread keeps its core) and its
// per-material results are kept across catalog changes, so adding a package classifies only the new materials.
// The installed-game material library (every material of every installed map package, water flagged) is scanned in
// parallel under the available-RAM budget and cached on disk per package file (size + write time).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "modules/ReBuild/map_parallel.hpp"
#include "foundation/runtime_settings.hpp"
#include "foundation/job_log.hpp"
#undef GetObject
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <wrl/client.h>
#include "formats/rpak.hpp"
#include "formats/map_material_roles.hpp"
#include "engine/map_asset_preview.hpp"
#include "formats/map_material_names.hpp"
#include "foundation/map_material_binding.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/material.hpp"
#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <set>
#include <unordered_set>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <sstream>
#include <stop_token>
#include <thread>
#include <tuple>
#include <unordered_map>

namespace rsr::map
{
namespace
{
constexpr std::size_t kRoles = kMapMaterialRoles;

// A worker thread plus a flag it sets when it returns, so a superseded worker is stopped without the UI thread
// waiting for it; finished ones are reaped (instant join) on later calls, the rest at shutdown.
struct Worker
{
    std::shared_ptr<std::atomic_bool> finished = std::make_shared<std::atomic_bool>(false);
    rsr::map::StopWorker thread;
};
void retire(std::vector<Worker> &retired, Worker &&worker)
{
    std::erase_if(retired, [](const Worker &w) { return w.finished->load(); }); // joins at once
    if (!worker.thread.joinable())
        return;
    worker.thread.request_stop();
    retired.push_back(std::move(worker));
}

// Runs body(i) for i in [0, count) on up to every available CPU; tick() runs on the calling thread while they work.
template <class Body, class Tick>
void parallel_for(std::size_t count, const std::stop_token &stop, Body &&body, Tick &&tick)
{
    if (!count)
        return;
    std::exception_ptr failure;
    {
        // A job of the shared pool runs the loop below normal priority, so this thread is free to report.
        PostedJobs loop;
        loop.post([&] {
            try
            {
                parallel::parallel_items(count, [&](std::size_t i) {
                    if (!stop.stop_requested())
                        body(i);
                });
            }
            catch (...)
            {
                failure = std::current_exception();
            }
        }, false, true);
        while (loop.open())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            tick();
        }
    }
    if (failure)
        std::rethrow_exception(failure);
}

struct Index
{
    std::mutex mutex;
    std::uint64_t catalog = ~0ull;
    const void *packages = nullptr;
    std::shared_ptr<const std::vector<std::string>> names = std::make_shared<std::vector<std::string>>();
    std::array<std::vector<std::size_t>, kRoles> fits;
    std::shared_ptr<const std::vector<std::string>> surfaces;
    std::shared_ptr<const std::map<std::string, std::vector<std::string>>> depth_pass_owners =
        std::make_shared<const std::map<std::string, std::vector<std::string>>>();
    std::size_t classified{}, total{};
    bool done{};
    std::uint64_t revision = 1, generation = 0;
    std::vector<Worker> retired;
    Worker worker; // last member: joined before the state it publishes to is destroyed
};
Index &index()
{
    static Index value;
    return value;
}
// Shader-set traits are a property of the immutable SHDS/SHDR assets, so they are kept across catalogs.
struct ShaderTraits
{
    // color: the pixel shader writes a render target (SV_Target). Depth-prepass shaders draw depth only
    // (none, or a clip-only pixel shader), so they cannot be the visible pass of a decal.
    bool known = false, pixel = true, scene_depth = false, color = true;
    // engine_layout_conflict: the pixel shader reads an engine-filled constant (any constant buffer except the
    // material's own CBufUberStatic, as the native renderer binds them) at an offset the set's vertex shader does
    // not declare for it. The game fills each engine buffer once from its own struct for both stages, so such a
    // pixel shader (built against another engine layout) reads misplaced constants in game.
    // layout_known: both stages were reflected (false: vertex shader not loaded, conflict undecided).
    bool engine_layout_conflict = false, layout_known = false;
};
std::mutex shader_mutex;
std::unordered_map<std::uint64_t, ShaderTraits> shader_cache;

// "buffer\nvariable" -> byte offset of the top-level variables of every engine-filled constant buffer.
std::map<std::string, unsigned> engine_constant_layout(ID3D11ShaderReflection *reflection, bool used_only,
                                                       std::set<std::string> *buffers = nullptr)
{
    std::map<std::string, unsigned> out;
    D3D11_SHADER_DESC desc{};
    if (FAILED(reflection->GetDesc(&desc)))
        throw Error("Shader reflection failed");
    for (unsigned b = 0; b < desc.ConstantBuffers; ++b)
    {
        auto *cb = reflection->GetConstantBufferByIndex(b);
        D3D11_SHADER_BUFFER_DESC bd{};
        if (!cb || FAILED(cb->GetDesc(&bd)) || !bd.Name || bd.Type != D3D_CT_CBUFFER ||
            std::string_view(bd.Name) == "CBufUberStatic")
            continue;
        if (buffers)
            buffers->insert(bd.Name);
        for (unsigned v = 0; v < bd.Variables; ++v)
        {
            D3D11_SHADER_VARIABLE_DESC vd{};
            auto *variable = cb->GetVariableByIndex(v);
            if (!variable || FAILED(variable->GetDesc(&vd)) || !vd.Name || (used_only && !(vd.uFlags & D3D_SVF_USED)))
                continue;
            out.emplace(std::string(bd.Name) + '\n' + vd.Name, vd.StartOffset);
        }
    }
    return out;
}
bool reflect(const Bytes &code, Microsoft::WRL::ComPtr<ID3D11ShaderReflection> &out)
{
    return SUCCEEDED(D3DReflect(code.data(), code.size(), __uuidof(ID3D11ShaderReflection),
                                reinterpret_cast<void **>(out.GetAddressOf())));
}

// fallback: packages that may hold the set's vertex shader when `loaded` does not (shared stages).
ShaderTraits shader_traits(std::span<const Package> loaded, std::uint64_t shader_set,
                           std::span<const Package> fallback = {})
{
    {
        std::lock_guard lock(shader_mutex);
        if (auto found = shader_cache.find(shader_set); found != shader_cache.end())
            return found->second;
    }
    ShaderTraits traits;
    try
    {
        const auto code = native_pixel_shader_code(loaded, shader_set);
        traits.known = true;
        traits.pixel = !code.empty();
        traits.color = false;
        if (traits.pixel)
        {
            Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
            D3D11_SHADER_DESC desc{};
            if (FAILED(D3DReflect(code.data(), code.size(), __uuidof(ID3D11ShaderReflection),
                                  reinterpret_cast<void **>(reflection.GetAddressOf()))) ||
                FAILED(reflection->GetDesc(&desc)))
                throw Error("Pixel shader reflection failed");
            for (unsigned i = 0; i < desc.OutputParameters && !traits.color; ++i)
            {
                D3D11_SIGNATURE_PARAMETER_DESC output{};
                traits.color = SUCCEEDED(reflection->GetOutputParameterDesc(i, &output)) &&
                               output.SystemValueType == D3D_NAME_TARGET;
            }
            for (unsigned i = 0; i < desc.BoundResources; ++i)
            {
                D3D11_SHADER_INPUT_BIND_DESC bind{};
                // depthBuffer: the engine's opaque scene depth (t73), the same ABI name the native renderer binds.
                // Water surfaces fade and colour by the water column behind them.
                if (SUCCEEDED(reflection->GetResourceBindingDesc(i, &bind)) && bind.Type == D3D_SIT_TEXTURE &&
                    bind.Name && std::string_view(bind.Name) == "depthBuffer")
                    traits.scene_depth = true;
            }
            try
            {
                Microsoft::WRL::ComPtr<ID3D11ShaderReflection> vertex;
                if (reflect(native_vertex_shader_code(loaded, shader_set, fallback), vertex))
                {
                    std::set<std::string> vertex_buffers;
                    const auto declared = engine_constant_layout(vertex.Get(), false, &vertex_buffers);
                    for (const auto &[key, offset] : engine_constant_layout(reflection.Get(), true))
                    {
                        if (!vertex_buffers.contains(key.substr(0, key.find('\n'))))
                            continue; // buffer only the pixel stage declares: nothing to compare against
                        const auto found = declared.find(key);
                        if (found == declared.end() || found->second != offset)
                        {
                            traits.engine_layout_conflict = true;
                            break;
                        }
                    }
                    traits.layout_known = true;
                }
            }
            catch (const std::exception &)
            {
                // vertex stage not loaded here: conflict undecided (traits not cached below)
            }
        }
        else
            traits.layout_known = true; // no pixel stage: nothing reads engine constants in colour
    }
    catch (const std::exception &)
    {
        return {false}; // not loaded here: undecided, and not cached because another package may hold it
    }
    if (!traits.layout_known)
        return traits; // pixel traits are final, the layout check is not: another package set may hold the VS
    std::lock_guard lock(shader_mutex);
    shader_cache.emplace(shader_set, traits);
    return traits;
}

struct Row
{
    std::string name, package;
    std::uint64_t guid{};
};
struct Material
{
    std::uint64_t shader_set{};
    bool header = false, blended = false, decal = false, surface = true, water_surface = false, world = false;
    bool pass_only = false; // only the colour pass of another material (material_draws_alone)
    // MATL pass references (MaterialPass order) of this material, by GUID.
    std::array<std::uint64_t, 5> passes{};
};

// Water materials the profile hides (material-names.json "hidden_water_materials", by logical key).
bool water_hidden(std::string_view name)
{
    static const std::vector<std::string> hidden = [] {
        namespace P = rb_profile;
        std::vector<std::string> out;
        if (const auto *root = rb_profile_json("rebuild/material-names.json"))
            for (const auto &key : P::strings(P::member(root, "hidden_water_materials")))
                out.push_back(rsr::lower(key));
        return out;
    }();
    if (hidden.empty())
        return false;
    const auto key = rsr::lower(map_material_logical_key(name));
    return std::find(hidden.begin(), hidden.end(), key) != hidden.end();
}
Material read_material(const MaterialPreviewInfo &info)
{
    Material m;
    m.header = true;
    m.shader_set = info.shader_set;
    m.water_surface = rsr::lower(info.surface_prop) == "water" && !water_hidden(info.name);
    if (!info.render_states.empty())
    {
        const auto &state = info.render_states.front();
        m.blended = ((state.blend_states[0] >> 1) & 1) != 0;
        m.decal = (state.rasterizer_flags & kMaterialRasterizerDepthBias) != 0;
    }
    if (const auto *family = material_shader_family(info.shader_family))
        m.surface = family->model_surface;
    m.passes = info.pass_materials;
    m.pass_only = !material_draws_alone(info);
    return m;
}
// World surfaces (brushes, terrain, water) compile through the world (type7) lookup: a material fits them only when
// that lookup resolves its name to this same asset (guid 0: a VPK source material, keyed by name alone).
bool world_resolvable(const std::string &name, std::uint64_t guid)
{
    WorldMaterialBindingPlan plan;
    std::string why;
    return plan_world_material_bindings(std::vector<std::string>{name}, plan, why) &&
           (!guid || plan.requirements[0].guid == guid);
}
// Depth bias does not rule water out: a shallow river is biased to draw over its bed. What tells water from a decal is
// the water surface together with a pixel shader that reads the scene depth behind it.
bool is_water(const Material &m, const ShaderTraits &traits)
{
    return traits.known && traits.pixel && traits.scene_depth && !traits.engine_layout_conflict && m.blended &&
           !m.pass_only && m.surface && m.water_surface && m.world;
}

std::string member_key(std::string_view text)
{
    std::string out(text);
    for (auto &c : out)
        c = c == '\\' ? '/' : char(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// Per-material pass-1 results by provider package and identity (GUID, or the VMT name), kept across catalogs: the
// bytes of a package path do not change while it is loaded.
struct Classified
{
    Material material;
    bool vpk = false;
    std::uint8_t vpk_fits = 0; // VPK rows settle in pass 1 (bit per role)
    std::string surface;       // physics surface name
};
std::mutex classified_mutex;
std::unordered_map<std::string, Classified> classified_cache;
std::string classified_key(const Row &row)
{
    char guid[24];
    std::snprintf(guid, sizeof guid, "%016llx", static_cast<unsigned long long>(row.guid));
    return row.package + '\n' + (row.guid ? std::string(guid) : row.name);
}
constexpr std::uint8_t bit(MapMaterialRole role)
{
    return std::uint8_t(1u << unsigned(role));
}

void run(std::stop_token stop, std::shared_ptr<const std::vector<Package>> packages, std::uint64_t catalog,
         std::uint64_t generation, std::shared_ptr<std::atomic_bool> finished)
{
    struct Finish
    {
        std::atomic_bool &flag;
        ~Finish() { flag = true; }
    } finish{*finished};
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    auto &ix = index();
    const auto &loaded = *packages;
    std::vector<Row> rows;
    {
        std::lock_guard lock(map_assets_mutex());
        if (map_assets_catalog_revision() != catalog)
            return;
        for (const auto &entry : map_assets_catalog())
            if (entry.kind == MapAssetKind::Material && entry.blocker.empty())
                rows.push_back({entry.name, entry.package, entry.guid});
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.name < b.name; });
    rows.erase(std::unique(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.name == b.name; }),
               rows.end());
    auto names = std::make_shared<std::vector<std::string>>();
    names->reserve(rows.size());
    for (const auto &row : rows)
        names->push_back(row.name);

    // Written by the classification workers, read by publish: one atomic role mask per row.
    std::vector<std::atomic<std::uint8_t>> fit(rows.size());
    std::atomic_size_t classified{0};
    auto publish = [&](bool done) {
        std::lock_guard lock(ix.mutex);
        if (ix.generation != generation)
            return;
        if (ix.names.get() != names.get())
            ix.names = names;
        for (std::size_t role = 0; role < kRoles; ++role)
        {
            auto &out = ix.fits[role];
            out.clear();
            for (std::size_t i = 0; i < fit.size(); ++i)
                if (fit[i].load(std::memory_order_relaxed) & (1u << role))
                    out.push_back(i);
        }
        ix.classified = classified.load();
        ix.total = rows.size();
        ix.done = done;
        ++ix.revision;
    };
    publish(false);
    auto last = std::chrono::steady_clock::now();
    auto pace = [&] {
        const auto now = std::chrono::steady_clock::now();
        if (now - last > std::chrono::milliseconds(150))
        {
            publish(false);
            last = now;
        }
    };

    const auto guids = loaded_guid_index(loaded);
    std::unordered_map<std::string, std::pair<std::size_t, std::size_t>> members, vpk_materials;
    for (std::size_t p = 0; p < loaded.size(); ++p)
        if (is_vpk_package(loaded[p]))
            for (std::size_t a = 0; a < loaded[p].assets.size(); ++a)
            {
                const auto &asset = loaded[p].assets[a];
                auto key = member_key(asset.name);
                members.emplace(key, std::pair{p, a});
                if (member_key(asset.type) == "vmt")
                    vpk_materials.emplace(map_material_names().source_key(key), std::pair{p, a});
            }
    auto read = [&](const std::string &path) -> Bytes {
        const auto found = members.find(member_key(path));
        if (found == members.end())
            throw Error("VMT member is not loaded: " + path);
        auto exported = export_vpk(loaded[found->second.first], loaded[found->second.first].assets[found->second.second],
                                   false);
        if (exported.files.size() != 1)
            throw Error("VPK material member did not export one file");
        return std::move(exported.files.front().bytes);
    };

    // Pass 1: headers only (no textures, no shaders), in parallel. VMT roles (and decals without a shader set) settle here.
    std::vector<Material> materials(rows.size());
    auto surfaces = std::make_shared<std::vector<std::string>>(rows.size()); // each worker writes its own rows
    parallel_for(
        rows.size(), stop,
        [&](std::size_t i) {
            const auto &row = rows[i];
            const auto key = classified_key(row);
            Classified result;
            bool cached = false;
            {
                std::lock_guard lock(classified_mutex);
                if (auto found = classified_cache.find(key); found != classified_cache.end())
                {
                    result = found->second;
                    cached = true;
                }
            }
            if (!cached)
                try
                {
                    if (row.guid)
                    {
                        const Package *package = nullptr;
                        const Asset *asset = nullptr;
                        for (const auto &[p, a] : guids->find(row.guid))
                            if (loaded[p].assets[a].type == "matl" &&
                                (!asset || path_text(loaded[p].path) == row.package))
                            {
                                package = &loaded[p];
                                asset = &loaded[p].assets[a];
                            }
                        if (!asset)
                            throw Error("Material is not loaded");
                        const auto info = material_preview_info(loaded, *package, *asset);
                        result.material = read_material(info);
                        result.surface = rsr::lower(info.surface_prop);
                        result.material.world = world_resolvable(row.name, row.guid);
                    }
                    else if (auto found = vpk_materials.find(row.name); found != vpk_materials.end())
                    {
                        const auto [shader, values] =
                            resolve_vmt_values(loaded[found->second.first].assets[found->second.second].name, read);
                        const auto decal = values.find("$decal");
                        const bool is_decal = decal != values.end() && std::atof(decal->second.c_str()) != 0;
                        if (const auto surface = values.find("$surfaceprop"); surface != values.end())
                            result.surface = rsr::lower(surface->second);
                        // Source's own water shader identity.
                        const bool world = world_resolvable(row.name, 0);
                        result.vpk = true;
                        result.vpk_fits = std::uint8_t(bit(MapMaterialRole::Any) |
                                                       (is_decal ? bit(MapMaterialRole::Decal) : 0) |
                                                       (shader == "water" && !is_decal && world &&
                                                                !water_hidden(row.name)
                                                            ? bit(MapMaterialRole::Water)
                                                            : 0) |
                                                       (world ? bit(MapMaterialRole::World) : 0));
                    }
                    std::lock_guard lock(classified_mutex);
                    classified_cache.insert_or_assign(key, result);
                }
                catch (const std::exception &)
                {
                    // unreadable material: no role (not cached: a later package set may load it)
                }
            (*surfaces)[i] = result.surface;
            if (result.vpk)
            {
                fit[i] = result.vpk_fits;
                ++classified;
            }
            else if (result.material.header)
            {
                materials[i] = result.material;
                // A depth-bias render state alone does not make a decal: with a shader set, the Decal role waits
                // for pass 2 to prove the shader draws color (depth-prepass materials share the decal state).
                fit[i] = result.material.decal && !result.material.shader_set ? bit(MapMaterialRole::Decal) : 0;
            }
            else
                ++classified;
        },
        pace);
    if (stop.stop_requested())
        return;
    // A material another material names as one of its passes (shadow, prepass, vsm, colour) is drawn by the engine
    // only inside that pass: alone it shows nothing. It fits no picker role (e.g. a _prepass_rgdc shares the decal
    // depth-bias state but is not a decal; a colour pass needs the depth its owner wrote).
    {
        std::unordered_set<std::uint64_t> pass_only;
        for (std::size_t i = 0; i < materials.size(); ++i)
            if (materials[i].header)
            {
                if (materials[i].pass_only && rows[i].guid)
                    pass_only.insert(rows[i].guid);
                for (auto pass : materials[i].passes)
                    if (pass && pass != rows[i].guid)
                        pass_only.insert(pass);
            }
        // Owners: the materials (not themselves a pass) that name each pass material, so the editor can offer the
        // visible material for content authored with a pass.
        std::unordered_map<std::uint64_t, std::size_t> by_guid;
        for (std::size_t i = 0; i < rows.size(); ++i)
            if (rows[i].guid)
                by_guid.emplace(rows[i].guid, i);
        std::map<std::string, std::vector<std::string>> owners;
        for (std::size_t i = 0; i < materials.size(); ++i)
            if (materials[i].header && !(rows[i].guid && pass_only.contains(rows[i].guid)))
                for (auto pass : materials[i].passes)
                    if (auto found = by_guid.find(pass); pass && found != by_guid.end())
                    {
                        auto &list = owners[rows[found->second].name];
                        if (list.empty() || list.back() != rows[i].name)
                            list.push_back(rows[i].name);
                    }
        for (std::size_t i = 0; i < materials.size(); ++i)
            if (materials[i].header && rows[i].guid && pass_only.contains(rows[i].guid))
            {
                materials[i].header = false;
                fit[i] = 0;
                ++classified;
            }
        std::lock_guard lock(ix.mutex);
        if (ix.generation == generation)
        {
            ix.surfaces = std::move(surfaces);
            ix.depth_pass_owners =
                std::make_shared<const std::map<std::string, std::vector<std::string>>>(std::move(owners));
            ++ix.revision;
        }
    }

    // Pass 2: one reflection per shader set, in parallel, most used sets first so most results appear early.
    std::unordered_map<std::uint64_t, std::vector<std::size_t>> by_set;
    for (std::size_t i = 0; i < materials.size(); ++i)
        if (materials[i].header)
        {
            if (materials[i].shader_set)
                by_set[materials[i].shader_set].push_back(i);
            else
            {
                fit[i] = std::uint8_t(fit[i].load() | bit(MapMaterialRole::Any) |
                                      (materials[i].world ? bit(MapMaterialRole::World) : 0));
                ++classified;
            }
        }
    std::vector<std::pair<std::uint64_t, const std::vector<std::size_t> *>> order;
    order.reserve(by_set.size());
    for (const auto &[set, users] : by_set)
        order.push_back({set, &users});
    std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) {
        return a.second->size() != b.second->size() ? a.second->size() > b.second->size() : a.first < b.first;
    });
    parallel_for(
        order.size(), stop,
        [&](std::size_t k) {
            const auto &[set, users] = order[k];
            const auto traits = shader_traits(loaded, set);
            for (auto i : *users)
            {
                const auto &m = materials[i];
                const bool any = !traits.known || traits.pixel;
                const bool water = is_water(m, traits);
                const bool decal = m.decal && !water && (!traits.known || traits.color);
                fit[i] = std::uint8_t((decal ? bit(MapMaterialRole::Decal) : 0) |
                                      (any ? bit(MapMaterialRole::Any) : 0) |
                                      (water ? bit(MapMaterialRole::Water) : 0) |
                                      (any && m.world ? bit(MapMaterialRole::World) : 0));
                ++classified;
            }
        },
        pace);
    if (stop.stop_requested())
        return;
    publish(true);
}

// ---------------------------------------------------------------- material name forms
struct LogicalForms
{
    std::vector<std::string> families, after_family;
};
const LogicalForms &logical_forms()
{
    static const LogicalForms forms = [] {
        namespace P = rb_profile;
        LogicalForms f;
        if (const auto *root = rb_profile_json("rebuild/material-names.json"))
        {
            f.families = P::strings(P::member(root, "shader_families"));
            f.after_family = P::strings(P::member(root, "strip_after_family"));
        }
        return f;
    }();
    return forms;
}
// Rank of the asset's shader family in the profile's family order (lower first); families not listed rank last.
std::size_t family_rank(std::string_view asset_name)
{
    auto name = member_key(asset_name);
    const auto &names = map_material_names();
    MapMaterialNames::strip_back(name, names.packed);
    const auto &forms = logical_forms();
    for (const auto &x : forms.after_family)
        if (MapMaterialNames::strip_back(name, x))
            break;
    for (std::size_t i = 0; i < forms.families.size(); ++i)
        if (name.ends_with("_" + forms.families[i]))
            return i;
    return forms.families.size();
}

// ---------------------------------------------------------------- installed-game material library
struct Stamp
{
    std::uint64_t size{}, time{};
    bool operator==(const Stamp &) const = default;
};
Stamp stamp_of(const fs::path &path)
{
    std::error_code ec;
    Stamp s;
    s.size = fs::file_size(path, ec);
    if (ec)
        return {};
    const auto time = fs::last_write_time(path, ec);
    if (ec)
        return {};
    s.time = std::uint64_t(time.time_since_epoch().count());
    return s;
}
struct LibraryPackage
{
    Stamp stamp;
    std::vector<std::string> water, materials;
    // vertex_shaders: vertex-stage SHDR GUIDs this package provides (other packages' shader sets may name them).
    // needs: vertex shaders of water candidates whose stage layout check was undecided (not loaded here); not cached.
    std::vector<std::uint64_t> vertex_shaders, needs;
};
fs::path library_cache_file()
{
    wchar_t p[32768];
    const auto n = GetModuleFileNameW(nullptr, p, 32768);
    if (!n || n == 32768)
        return {};
    return rsr::workspace_root() / "cache" / "material-library" / "packages.json";
}
std::map<std::string, LibraryPackage> load_library_cache()
{
    std::map<std::string, LibraryPackage> out;
    const auto file = library_cache_file();
    std::ifstream in(file, std::ios::binary);
    if (!in)
        return out;
    std::stringstream text;
    text << in.rdbuf();
    rapidjson::Document doc;
    const auto body = text.str();
    if (doc.Parse(body.c_str(), body.size()).HasParseError() || !doc.IsObject() || !doc.HasMember("schema") ||
        !doc["schema"].IsString() || std::string_view(doc["schema"].GetString()) != "rut-material-library-v4" ||
        !doc.HasMember("packages") || !doc["packages"].IsObject())
        return out;
    auto strings = [](const rapidjson::Value &v, const char *key) {
        std::vector<std::string> list;
        if (v.HasMember(key) && v[key].IsArray())
            for (const auto &s : v[key].GetArray())
                if (s.IsString())
                    list.emplace_back(s.GetString(), s.GetStringLength());
        return list;
    };
    for (const auto &member : doc["packages"].GetObject())
    {
        const auto &v = member.value;
        if (!v.IsObject() || !v.HasMember("size") || !v["size"].IsUint64() || !v.HasMember("time") ||
            !v["time"].IsUint64())
            continue;
        LibraryPackage package;
        package.stamp = {v["size"].GetUint64(), v["time"].GetUint64()};
        package.water = strings(v, "water");
        package.materials = strings(v, "materials");
        for (const auto &text : strings(v, "vertex_shaders"))
        {
            std::uint64_t guid = 0;
            if (std::from_chars(text.data(), text.data() + text.size(), guid, 16).ec == std::errc{} && guid)
                package.vertex_shaders.push_back(guid);
        }
        out.emplace(std::string(member.name.GetString(), member.name.GetStringLength()), std::move(package));
    }
    return out;
}
void save_library_cache(const std::map<std::string, LibraryPackage> &packages)
{
    const auto file = library_cache_file();
    if (file.empty())
        return;
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> out(buffer);
    out.StartObject();
    out.Key("schema");
    out.String("rut-material-library-v4");
    out.Key("packages");
    out.StartObject();
    for (const auto &[path, package] : packages)
    {
        out.Key(path.c_str(), rapidjson::SizeType(path.size()));
        out.StartObject();
        out.Key("size");
        out.Uint64(package.stamp.size);
        out.Key("time");
        out.Uint64(package.stamp.time);
        for (const auto &[key, list] : {std::pair{"water", &package.water}, std::pair{"materials", &package.materials}})
        {
            out.Key(key);
            out.StartArray();
            for (const auto &name : *list)
                out.String(name.c_str(), rapidjson::SizeType(name.size()));
            out.EndArray();
        }
        out.Key("vertex_shaders");
        out.StartArray();
        for (auto guid : package.vertex_shaders)
        {
            const auto text = hex64(guid);
            out.String(text.c_str(), rapidjson::SizeType(text.size()));
        }
        out.EndArray();
        out.EndObject();
    }
    out.EndObject();
    out.EndObject();
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    auto temporary = file;
    temporary += ".tmp";
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream.write(buffer.GetString(), std::streamsize(buffer.GetSize())))
            return;
    }
    fs::rename(temporary, file, ec);
    if (ec)
        fs::remove(temporary, ec);
}

// One package: every material asset name, and the water world materials by the MapMaterialRole::Water test.
// complete is false when a candidate's shader set was in neither the package nor `shared` (not cached then).
LibraryPackage read_library_package(const fs::path &path, std::span<const Package> shared, bool &complete)
{
    // Inventory open: asset tables and names only. The scan reads material headers and shader code itself and
    // never uses the per-asset export-route inspection, which dominates a full package open.
    std::vector<Package> own;
    own.push_back(open_rpak_metadata(path));
    LibraryPackage out;
    complete = true;
    const auto world_suffix = map_material_names().world_suffix() + map_material_names().packed;
    for (const auto &asset : own[0].assets)
    {
        if (asset.guid && native_vertex_shader_asset(own[0], asset))
            out.vertex_shaders.push_back(asset.guid);
        if (asset.type != "matl" || !asset.guid || asset.name.empty())
            continue;
        out.materials.push_back(asset.name);
        if (!rsr::lower(asset.name).ends_with(world_suffix))
            continue;
        try
        {
            auto m = read_material(material_preview_info(own, own[0], asset));
            if (!m.water_surface || !m.blended || !m.shader_set)
                continue;
            m.world = world_resolvable(asset.name, asset.guid);
            auto traits = shader_traits(own, m.shader_set, shared);
            if (!traits.known)
                traits = shader_traits(shared, m.shader_set);
            if (!traits.known)
                complete = false;
            if (is_water(m, traits))
            {
                out.water.push_back(asset.name);
                if (!traits.layout_known)
                {
                    // Stage layout undecided: the vertex shader lives in another package (library_run resolves it).
                    complete = false;
                    try
                    {
                        out.needs.push_back(native_vertex_shader_guid(own, m.shader_set));
                    }
                    catch (const std::exception &)
                    {
                        out.needs.push_back(native_vertex_shader_guid(shared, m.shader_set));
                    }
                }
            }
        }
        catch (const std::exception &)
        {
            // unreadable material: no role
        }
    }
    return out;
}

struct LibraryScan
{
    std::mutex mutex;
    std::vector<fs::path> packages;
    MapWaterScanView state;
    // Logical material key -> (asset name, package), every material of every scanned package.
    std::unordered_map<std::string, std::vector<std::pair<std::string, fs::path>>> by_logical;
    std::uint64_t generation = 0; // results of a superseded scan are dropped
    std::vector<Worker> retired;
    Worker worker; // last member: joined before the state it publishes to is destroyed
};
LibraryScan &library_scan()
{
    static LibraryScan scan;
    return scan;
}
void library_add(LibraryScan &scan, const LibraryPackage &package, const fs::path &path)
{
    for (const auto &name : package.water)
        if (!water_hidden(name)) // cached lists may predate the profile's hidden list
            scan.state.materials.emplace(name, path);
    for (const auto &name : package.materials)
        scan.by_logical[map_material_logical_key(name)].emplace_back(name, path);
}
void library_run(std::stop_token stop, std::vector<fs::path> packages, std::shared_ptr<const std::vector<Package>> shared,
                 std::uint64_t generation, std::shared_ptr<std::atomic_bool> finished)
{
    struct Finish
    {
        std::atomic_bool &flag;
        ~Finish() { flag = true; }
    } finish{*finished};
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    auto &scan = library_scan();
    auto cache = load_library_cache();
    std::mutex cache_mutex;
    bool cache_changed = false;
    // Finished packages are written out while the scan runs, so an interrupted scan keeps its progress.
    auto cache_saved = std::chrono::steady_clock::now();
    // Cached packages first (instant), then the rest opened in parallel.
    std::vector<std::size_t> pending;
    // Per package: vertex shaders it provides, and vertex shaders its undecided water candidates need (phase 2).
    std::vector<std::vector<std::uint64_t>> provided(packages.size()), needed(packages.size());
    for (std::size_t i = 0; i < packages.size(); ++i)
    {
        const auto key = path_text(packages[i]);
        const auto found = cache.find(key);
        if (found != cache.end() && found->second.stamp == stamp_of(packages[i]) && found->second.stamp.size)
        {
            provided[i] = found->second.vertex_shaders;
            std::lock_guard lock(scan.mutex);
            if (scan.generation != generation)
                return;
            library_add(scan, found->second, packages[i]);
            ++scan.state.scanned; // done is set once phase 2 settled
            ++scan.state.revision;
        }
        else
            pending.push_back(i);
    }
    // Opening a package decodes it in memory: admit packages while the RAM available now holds the estimate (always
    // at least one in flight, so progress is guaranteed).
    std::mutex memory_mutex;
    std::condition_variable memory_changed;
    std::uint64_t inflight = 0;
    const std::span<const Package> shared_span = shared ? std::span<const Package>(*shared) : std::span<const Package>();
    parallel_for(
        pending.size(), stop,
        [&](std::size_t k) {
            const auto &path = packages[pending[k]];
            const auto stamp = stamp_of(path);
            const std::uint64_t cost = std::max<std::uint64_t>(stamp.size * 3, 4ull << 20);
            {
                std::unique_lock lock(memory_mutex);
                while (inflight && cost > rsr::available_physical_memory() && !stop.stop_requested())
                {
                    const PermitPause others; // work that fits goes on meanwhile
                    memory_changed.wait_for(lock, std::chrono::milliseconds(100));
                }
                inflight += cost;
            }
            LibraryPackage found;
            bool complete = false;
            try
            {
                found = read_library_package(path, shared_span, complete);
                found.stamp = stamp;
            }
            catch (const std::exception &)
            {
                complete = false; // unreadable package: contributes nothing
            }
            {
                std::lock_guard lock(memory_mutex);
                inflight -= cost;
            }
            memory_changed.notify_all();
            provided[pending[k]] = found.vertex_shaders;
            needed[pending[k]] = found.needs;
            if (complete && stamp.size)
            {
                std::lock_guard lock(cache_mutex);
                cache.insert_or_assign(path_text(path), found);
                cache_changed = true;
                if (std::chrono::steady_clock::now() - cache_saved > std::chrono::seconds(2))
                {
                    save_library_cache(cache);
                    cache_changed = false;
                    cache_saved = std::chrono::steady_clock::now();
                }
            }
            std::lock_guard lock(scan.mutex);
            if (scan.generation != generation)
                return;
            library_add(scan, found, path);
            ++scan.state.scanned; // done is set once phase 2 settled
            ++scan.state.revision;
        },
        [] {});
    // Phase 2: a water candidate whose shader set names a vertex shader from another library package (shared
    // stages) is re-read with the providing packages, so its stage constant layouts are compared (ShaderTraits).
    std::unordered_map<std::uint64_t, std::size_t> provider;
    for (std::size_t i = 0; i < packages.size(); ++i)
        for (auto guid : provided[i])
            provider.emplace(guid, i);
    for (std::size_t i = 0; i < packages.size() && !stop.stop_requested(); ++i)
    {
        if (needed[i].empty())
            continue;
        std::set<std::size_t> sources;
        for (auto guid : needed[i])
            if (auto found = provider.find(guid); found != provider.end() && found->second != i)
                sources.insert(found->second);
        LibraryPackage again;
        bool complete = false;
        try
        {
            std::vector<Package> fallback;
            for (auto source : sources)
                fallback.push_back(open_rpak_metadata(packages[source]));
            again = read_library_package(packages[i], fallback, complete);
            again.stamp = stamp_of(packages[i]);
        }
        catch (const std::exception &)
        {
            continue; // unreadable now: phase 1 entries stay
        }
        // Needs still open have no provider in this library: the result is final for it.
        complete = std::all_of(again.needs.begin(), again.needs.end(), [&](std::uint64_t guid) {
            const auto found = provider.find(guid);
            return found == provider.end() || found->second == i;
        });
        {
            std::lock_guard lock(scan.mutex);
            if (scan.generation != generation)
                return;
            for (auto it = scan.state.materials.begin(); it != scan.state.materials.end();)
                it = it->second == packages[i] ? scan.state.materials.erase(it) : std::next(it);
            for (const auto &name : again.water)
                if (!water_hidden(name))
                    scan.state.materials.emplace(name, packages[i]);
            ++scan.state.revision;
        }
        if (complete && again.stamp.size)
        {
            again.needs.clear();
            cache.insert_or_assign(path_text(packages[i]), std::move(again));
            cache_changed = true;
        }
    }
    if (cache_changed)
        save_library_cache(cache);
    std::lock_guard lock(scan.mutex);
    if (scan.generation == generation && !stop.stop_requested())
    {
        scan.state.done = true;
        ++scan.state.revision;
    }
}
}

std::string map_material_logical_key(std::string_view name)
{
    auto key = map_material_names().source_key(member_key(name));
    const auto &names = map_material_names();
    MapMaterialNames::strip_back(key, names.packed);
    const auto &forms = logical_forms();
    for (const auto &x : forms.after_family)
        if (MapMaterialNames::strip_back(key, x))
            break;
    for (const auto &family : forms.families)
        if (MapMaterialNames::strip_back(key, "_" + family))
            break;
    return key;
}

void map_material_roles(MapMaterialRole role, MapMaterialRoleView &view)
{
    auto &ix = index();
    const auto catalog = map_assets_catalog_revision();
    auto packages = map_assets_resolved_packages();
    std::lock_guard lock(ix.mutex);
    if (catalog != ix.catalog || packages.get() != ix.packages)
    {
        ix.catalog = catalog;
        ix.packages = packages.get();
        ++ix.generation;
        ix.names = std::make_shared<std::vector<std::string>>();
        for (auto &fits : ix.fits)
            fits.clear();
        ix.surfaces.reset();
        ix.depth_pass_owners = std::make_shared<const std::map<std::string, std::vector<std::string>>>();
        ix.classified = ix.total = 0;
        ix.done = false;
        ++ix.revision;
        // The superseded worker stops on its own; its publishes are dropped by generation. Never joined here.
        retire(ix.retired, std::move(ix.worker));
        ix.worker = {};
        if (packages)
            ix.worker.thread =
                rsr::map::StopWorker(run, std::move(packages), catalog, ix.generation, ix.worker.finished);
    }
    if (view.revision != ix.revision)
    {
        view.names = ix.names;
        view.fits = ix.fits[std::size_t(role)];
        view.surfaces = ix.surfaces;
        view.classified = ix.classified;
        view.total = ix.total;
        view.done = ix.done;
        view.depth_pass_owners = ix.depth_pass_owners;
        view.revision = ix.revision;
    }
}

std::vector<std::string> map_water_materials_in(const fs::path &path, std::span<const Package> shared)
{
    bool complete = false;
    auto water = read_library_package(path, shared, complete).water;
    std::erase_if(water, [](const std::string &name) { return water_hidden(name); });
    return water;
}

void map_library_scan(const std::vector<fs::path> &packages)
{
    auto &scan = library_scan();
    {
        std::lock_guard lock(scan.mutex);
        if (packages == scan.packages)
            return;
    }
    auto shared = map_assets_resolved_packages(); // taken outside scan.mutex (lock order: asset state, then scan)
    std::lock_guard lock(scan.mutex);
    if (packages == scan.packages)
        return;
    retire(scan.retired, std::move(scan.worker)); // never joined on the caller's (UI) thread
    scan.worker = {};
    scan.packages = packages;
    scan.state = {{}, 0, packages.size(), packages.empty(), scan.state.revision + 1};
    scan.by_logical.clear();
    ++scan.generation;
    if (!packages.empty())
        scan.worker.thread = rsr::map::StopWorker(library_run, packages, std::move(shared), scan.generation,
                                          scan.worker.finished);
}

void map_water_scan(const std::vector<fs::path> &packages, MapWaterScanView &view)
{
    map_library_scan(packages);
    auto &scan = library_scan();
    std::lock_guard lock(scan.mutex);
    if (view.revision != scan.state.revision)
        view = scan.state;
}

bool map_library_material(std::string_view name, fs::path &package, std::string &asset)
{
    if (name.empty())
        return false;
    const auto logical = map_material_logical_key(name);
    const auto exact = member_key(name);
    auto &scan = library_scan();
    std::lock_guard lock(scan.mutex);
    const auto found = scan.by_logical.find(logical);
    if (found == scan.by_logical.end() || found->second.empty())
        return false;
    // The exact asset name first, then the profile's shader-family order, then package path (deterministic).
    const auto *best = &found->second.front();
    auto rank = [&](const std::pair<std::string, fs::path> &c) {
        return std::tuple(member_key(c.first) != exact, family_rank(c.first), c.first, path_text(c.second));
    };
    for (const auto &candidate : found->second)
        if (rank(candidate) < rank(*best))
            best = &candidate;
    asset = best->first;
    package = best->second;
    return true;
}

bool map_library_scanning()
{
    auto &scan = library_scan();
    std::lock_guard lock(scan.mutex);
    return !scan.packages.empty() && !scan.state.done;
}
}
