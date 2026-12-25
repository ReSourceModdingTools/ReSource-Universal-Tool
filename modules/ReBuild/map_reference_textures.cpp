#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "map_reference_exhibits.hpp"
#include "foundation/job_log.hpp"
#include "foundation/load_trace.hpp"
#include "map_reference_particles.hpp"
#include "map_reference_textures.hpp"
#include "foundation/map_material_binding.hpp"
#include "formats/asset_locator.hpp"
#include "formats/efct.hpp"
#include "formats/map_annotations.hpp"
#include "engine/map_asset_preview.hpp"
#include "formats/map_authoring_tools.hpp"
#include "foundation/map_vpk_source.hpp"
#include "formats/map_material_names.hpp"
#include "formats/map_material_roles.hpp"
#include "formats/map_particle_precache.hpp"
#include "formats/map_terrain.hpp"
#include "formats/material.hpp"
#include "engine/model_material_displacement.hpp"
#include "foundation/rb_profile.hpp"
#include "formats/rpak.hpp"

#include <execution>
#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <tuple>
#include <unordered_map>

namespace rsr::map
{
namespace
{
constexpr const char *profile_name = "rebuild/reference-textures.json";

struct Method
{
    std::string name, kind, role, note;
    unsigned maps{};
};
struct Profile
{
    std::string section, error;
    double panel{}, thickness{}, patch_spacing{}, surface_lift{}, effect_lift{};
    std::set<std::string> avoid;
    std::map<std::string, std::string> how;
    std::vector<Method> methods;
};
const Profile &profile()
{
    static const Profile data = [] {
        Profile p;
        const auto *root = rb_profile_json(profile_name);
        if (!root || rb_profile::text(*root, "schema") != "resource-reference-textures-v1")
        {
            p.error = std::string("profiles/") + profile_name + " is missing or not readable";
            return p;
        }
        p.section = rb_profile::text(*root, "section");
        const auto *m = rb_profile::member(root, "measures");
        for (const auto &[key, to] :
             {std::pair{"panel", &p.panel}, {"thickness", &p.thickness},
              {"patch_spacing", &p.patch_spacing}, {"surface_lift", &p.surface_lift}, {"effect_lift", &p.effect_lift}})
            if (*to = m ? rb_profile::real(*m, key, 0) : 0; !(*to > 0))
                p.error = std::string("profiles/") + profile_name + " needs a measure above 0: " + key;
        if (const auto *list = rb_profile::member(root, "avoid_surface_props"); list && list->IsArray())
            for (const auto &x : list->GetArray())
                p.avoid.insert(std::string(rb_profile::text(x)));
        if (const auto *how = rb_profile::member(root, "how"); how && how->IsObject())
            for (auto i = how->MemberBegin(); i != how->MemberEnd(); ++i)
                p.how[i->name.GetString()] = std::string(rb_profile::text(i->value));
        if (const auto *rows = rb_profile::member(root, "methods"); rows && rows->IsArray())
            for (const auto &r : rows->GetArray())
                p.methods.push_back({std::string(rb_profile::text(r, "name")), std::string(rb_profile::text(r, "kind")),
                                     std::string(rb_profile::text(r, "role")), std::string(rb_profile::text(r, "note")),
                                     unsigned(rb_profile::real(r, "maps", 0))});
        if (p.methods.empty() && p.error.empty())
            p.error = std::string("profiles/") + profile_name + " lists no methods";
        return p;
    }();
    return data;
}

// ---- What a shader moves with time ------------------------------------------------------------------------------
struct Layer
{
    std::string name; // c_uvNTranslate
    unsigned offset{};
    bool operator<(const Layer &o) const { return offset < o.offset; }
};
struct ShaderMotion
{
    std::map<unsigned, std::string> textures;         // register, name in the shader
    std::map<unsigned, std::set<Layer>> scroll;       // texture register: UV layers whose time scroll reaches its UV
    std::map<unsigned, std::set<unsigned>> distorted; // texture register: textures whose colour bends its UV
    NativeDisplacement displacement;
    std::vector<Layer> displacement_layers;
};
struct Operand
{
    std::string_view base, swizzle; // "r3" or "cb2[7]", "xyxx"
};
Operand operand(std::string_view s)
{
    while (!s.empty() && (s.front() == '-' || s.front() == '|'))
        s.remove_prefix(1);
    const auto dot = s.rfind('.');
    if (dot == s.npos)
        return {s, {}};
    auto sw = s.substr(dot + 1);
    sw = sw.substr(0, sw.find_first_not_of("xyzw"));
    return {s.substr(0, dot), sw};
}
unsigned component(char c) { return c == 'x' ? 0 : c == 'y' ? 1 : c == 'z' ? 2 : 3; }
// Component a source supplies for destination component `at`.
char supplied(std::string_view swizzle, unsigned at)
{
    return swizzle.empty() ? '\0' : at < swizzle.size() ? swizzle[at] : swizzle.back();
}
std::vector<std::string_view> operands(std::string_view s)
{
    std::vector<std::string_view> out;
    int depth = 0;
    std::size_t from = 0;
    for (std::size_t i = 0; i <= s.size(); ++i)
    {
        if (i < s.size() && (s[i] == '(' || s[i] == '['))
            ++depth;
        else if (i < s.size() && (s[i] == ')' || s[i] == ']'))
            --depth;
        else if (i == s.size() || (s[i] == ',' && !depth))
        {
            auto part = s.substr(from, i - from);
            while (!part.empty() && part.front() == ' ')
                part.remove_prefix(1);
            out.push_back(part);
            from = i + 1;
        }
    }
    return out;
}
std::vector<Layer> uv_layers(ID3D11ShaderReflection *reflection)
{
    std::vector<Layer> out;
    auto *uber = reflection->GetConstantBufferByName("CBufUberStatic");
    D3D11_SHADER_BUFFER_DESC desc{};
    if (!uber || FAILED(uber->GetDesc(&desc)))
        return out;
    for (unsigned i = 0; i < desc.Variables; ++i)
    {
        D3D11_SHADER_VARIABLE_DESC v{};
        if (FAILED(uber->GetVariableByIndex(i)->GetDesc(&v)) || !v.Name)
            continue;
        const std::string_view name = v.Name;
        if (name.starts_with("c_uv") && name.ends_with("Translate") && v.Size >= 8)
            out.push_back({v.Name, v.StartOffset});
    }
    return out;
}
Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflect(const Bytes &code)
{
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> out;
    D3DReflect(code.data(), code.size(), __uuidof(ID3D11ShaderReflection),
               reinterpret_cast<void **>(out.GetAddressOf()));
    return out;
}
// Follows time through the pixel shader: which UV layer or which texture's colour each register component comes from.
void pixel_motion(const Bytes &code, ShaderMotion &out)
{
    const auto reflection = reflect(code);
    Microsoft::WRL::ComPtr<ID3DBlob> text;
    D3D11_SHADER_DESC shader{};
    if (!reflection || FAILED(reflection->GetDesc(&shader)) ||
        FAILED(D3DDisassemble(code.data(), code.size(), 0, nullptr, &text)))
        throw std::runtime_error("pixel shader could not be read");
    std::optional<unsigned> uber, camera;
    for (unsigned i = 0; i < shader.BoundResources; ++i)
    {
        D3D11_SHADER_INPUT_BIND_DESC d{};
        if (FAILED(reflection->GetResourceBindingDesc(i, &d)))
            continue;
        if (d.Type == D3D_SIT_TEXTURE)
            out.textures[d.BindPoint] = d.Name;
        else if (d.Type == D3D_SIT_CBUFFER && std::string_view(d.Name) == "CBufUberStatic")
            uber = d.BindPoint;
        else if (d.Type == D3D_SIT_CBUFFER && std::string_view(d.Name) == "CBufCommonPerCamera")
            camera = d.BindPoint;
    }
    D3D11_SHADER_VARIABLE_DESC time{};
    auto *clock = reflection->GetVariableByName("c_gameTime");
    if (!uber || !camera || !clock || FAILED(clock->GetDesc(&time)) || !(time.uFlags & D3D_SVF_USED))
        return;
    const auto slot = [](unsigned bind, unsigned offset) {
        return "cb" + std::to_string(bind) + "[" + std::to_string(offset / 16) + "]";
    };
    const std::string time_base = slot(*camera, time.StartOffset);
    const char time_component = "xyzw"[time.StartOffset % 16 / 4];
    std::map<std::string, Layer, std::less<>> constants; // "cb2[7].x"
    for (const auto &l : uv_layers(reflection.Get()))
        for (unsigned k = 0; k < 2; ++k)
            constants[slot(*uber, l.offset + 4 * k) + "." + "xyzw"[(l.offset + 4 * k) % 16 / 4]] = l;
    struct Origin
    {
        std::set<Layer> layers;
        std::set<unsigned> textures;
        void add(const Origin &o)
        {
            layers.insert(o.layers.begin(), o.layers.end());
            textures.insert(o.textures.begin(), o.textures.end());
        }
    };
    std::map<std::string, std::array<Origin, 4>, std::less<>> registers;
    const auto from = [&](std::string_view base, char c) -> const Origin * {
        const auto it = registers.find(base);
        return !c || it == registers.end() ? nullptr : &it->second[component(c)];
    };
    std::string_view rest(static_cast<const char *>(text->GetBufferPointer()), text->GetBufferSize());
    while (!rest.empty())
    {
        const auto end = rest.find('\n');
        auto line = rest.substr(0, end);
        rest.remove_prefix(end == rest.npos ? rest.size() : end + 1);
        while (!line.empty() && line.front() == ' ')
            line.remove_prefix(1);
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r' || line.back() == '\0'))
            line.remove_suffix(1);
        const auto space = line.find(' ');
        if (line.starts_with("//") || space == line.npos)
            continue;
        const auto op = line.substr(0, space);
        const auto args = operands(line.substr(space + 1));
        if (args.size() < 2) // if_nz, discard_nz: reads its only operand
            continue;
        const auto to = operand(args.front());
        if (to.base.size() < 2 || to.base.front() != 'r' || to.swizzle.empty())
            continue;
        std::array<Origin, 4> made;
        if (op.starts_with("sample") || op.starts_with("gather4") || op.starts_with("ld"))
        {
            std::optional<unsigned> texture;
            for (std::size_t i = 1; i < args.size() && !texture; ++i)
                if (const auto o = operand(args[i]); o.base.size() > 1 && o.base[0] == 't' && !o.swizzle.empty())
                    texture = unsigned(std::strtoul(std::string(o.base.substr(1)).c_str(), nullptr, 10));
            if (texture)
            {
                Origin uv;
                const auto at = operand(args[1]);
                for (unsigned k = 0; k < 2; ++k)
                    if (const auto *o = from(at.base, supplied(at.swizzle, k)))
                        uv.add(*o);
                out.scroll[*texture].insert(uv.layers.begin(), uv.layers.end());
                out.distorted[*texture].insert(uv.textures.begin(), uv.textures.end());
                if (!uv.layers.empty() || !uv.textures.empty())
                    for (auto &m : made)
                        m.textures = {*texture};
            }
        }
        else
        {
            const bool timed = std::any_of(args.begin() + 1, args.end(), [&](std::string_view a) {
                const auto o = operand(a);
                return o.base == time_base && o.swizzle.find(time_component) != o.swizzle.npos;
            });
            const unsigned dots = op.starts_with("dp") && op.size() > 2 && op[2] >= '2' && op[2] <= '4' ? op[2] - '0' : 0;
            for (const char c : to.swizzle)
                for (std::size_t i = 1; i < args.size(); ++i)
                {
                    const auto o = operand(args[i]);
                    for (unsigned k = dots ? 0 : component(c), last = dots ? dots : k + 1; k < last; ++k)
                    {
                        const char s = supplied(o.swizzle, k);
                        if (const auto *origin = from(o.base, s))
                            made[component(c)].add(*origin);
                        if (timed && s)
                            if (const auto l = constants.find(std::string(o.base) + "." + s); l != constants.end())
                                made[component(c)].layers.insert(l->second);
                    }
                }
        }
        auto &reg = registers[std::string(to.base)];
        for (const char c : to.swizzle)
            reg[component(c)] = std::move(made[component(c)]);
    }
}
void vertex_motion(const Bytes &code, ShaderMotion &out)
{
    const auto reflection = reflect(code);
    if (!reflection)
        return;
    D3D11_SHADER_VARIABLE_DESC time{};
    auto *clock = reflection->GetVariableByName("c_gameTime");
    if (!clock || FAILED(clock->GetDesc(&time)) || !(time.uFlags & D3D_SVF_USED))
        return;
    std::array<int, 3> slots{-1, -1, -1};
    std::string why;
    NativeDisplacement d;
    if (!reflect_native_displacement(code, d, slots, why) || !d.enabled)
        return;
    out.displacement = d;
    // A UV record is rotation/scale (2 x float2) followed by the scroll.
    for (const auto &l : uv_layers(reflection.Get()))
        if ((l.offset >= d.disp_record && l.offset < d.disp_record + 24) ||
            (d.distortion_maps && l.offset >= d.dist_record && l.offset < d.dist_record + 24))
            out.displacement_layers.push_back(l);
}

// ---- Search of the installed game ---------------------------------------------------------------------------------
// The game's own packages only: a map cannot count on a mod, and mods hold copies made for other maps.
class Shaders
{
    std::mutex mutex_;
    std::shared_ptr<const AssetLocator> index_;
    std::span<const Package> loaded_;
    std::shared_ptr<ReferencePackages> packages_ = ReferencePackages::shared();
    std::unordered_map<std::uint64_t, std::shared_ptr<const ShaderMotion>> known_;

    std::vector<std::shared_ptr<const std::vector<Package>>> holders(std::uint64_t guid)
    {
        std::vector<std::shared_ptr<const std::vector<Package>>> out;
        if (!index_)
            return out;
        for (const auto &path : packages_->holders(*index_, guid))
            try
            {
                out.push_back(packages_->open(path));
            }
            catch (const std::exception &)
            {
            }
        return out;
    }

  public:
    Shaders(std::shared_ptr<const AssetLocator> index, std::span<const Package> loaded)
        : index_(std::move(index)), loaded_(loaded)
    {
    }
    // Null when no game package holds readable shaders of the set.
    std::shared_ptr<const ShaderMotion> motion(std::span<const Package> own, std::uint64_t set)
    {
        if (!set)
            return {};
        {
            std::lock_guard lock(mutex_);
            if (const auto it = known_.find(set); it != known_.end())
                return it->second;
        }
        ShaderMotion m;
        bool read = false;
        const auto pixel = [&](std::span<const Package> from) {
            try
            {
                const auto code = native_pixel_shader_code(from, set);
                ShaderMotion found;
                if (!code.empty())
                    pixel_motion(code, found);
                m = std::move(found);
                return true;
            }
            catch (const std::exception &)
            {
                return false;
            }
        };
        const auto vertex = [&](std::span<const Package> from) {
            try
            {
                vertex_motion(native_vertex_shader_code(from, set, loaded_), m);
                return true;
            }
            catch (const std::exception &)
            {
                return false;
            }
        };
        read = pixel(own);
        bool have_vertex = vertex(own);
        if (!read || !have_vertex)
            for (const auto &p : holders(set))
            {
                if (!read && pixel(*p))
                    read = true, have_vertex = false; // pixel() starts a new record
                if (!have_vertex)
                    have_vertex = vertex(*p);
                if (read && have_vertex)
                    break;
            }
        std::lock_guard lock(mutex_);
        return known_[set] = read ? std::make_shared<const ShaderMotion>(std::move(m)) : nullptr;
    }
};
struct Moving // 1 way a material moves
{
    std::string kind, role;
    unsigned maps{};
    std::string layer; // constant that drives it
    float speed[2]{};
};
struct Row
{
    std::string name;
    fs::path package;
    bool loaded{}, opaque{}, avoided{}, blend_layers{}, vertex_alpha{};
    float extent{};
    std::vector<Moving> moves;
};
struct Effect
{
    std::string name;
    fs::path package;
    bool loaded{};
    std::vector<std::vector<std::string>> materials;
    EfctProgramInfo info;
};
// "detailNormal2Texture" is the role detailNormal.
std::string role_of(std::string name)
{
    constexpr std::string_view suffix = "Texture";
    if (name.ends_with(suffix))
        name.resize(name.size() - suffix.size());
    while (!name.empty() && name.back() >= '0' && name.back() <= '9')
        name.pop_back();
    return name;
}
bool scrolls(const Bytes &uber, const Layer &l, float (&speed)[2])
{
    if (uber.size() < std::size_t(l.offset) + 8)
        return false;
    std::memcpy(speed, uber.data() + l.offset, 8);
    return std::isfinite(speed[0]) && std::isfinite(speed[1]) && (speed[0] != 0 || speed[1] != 0);
}
void add_move(std::vector<Moving> &out, Moving m)
{
    if (std::none_of(out.begin(), out.end(), [&](const Moving &x) {
            return x.kind == m.kind && x.role == m.role && x.maps == m.maps;
        }))
        out.push_back(std::move(m));
}
std::vector<Moving> moves_of(const ShaderMotion &s, const MaterialPreviewInfo &info, float &extent)
{
    std::vector<Moving> out;
    // Engine textures share the shader's registers: only slots the material fills are its own.
    const auto own = [&](unsigned slot) { return slot < info.textures.size() && info.textures[slot]; };
    std::map<unsigned, Moving> moving;
    for (const auto &[slot, layers] : s.scroll)
        for (const auto &l : layers)
            if (Moving m{"scroll", {}, 0, l.name}; own(slot) && scrolls(info.uber, l, m.speed))
            {
                m.role = role_of(s.textures.count(slot) ? s.textures.at(slot) : std::string{});
                moving.emplace(slot, m);
                add_move(out, m);
            }
    for (const auto &[slot, by] : s.distorted)
    {
        std::vector<const Moving *> maps;
        for (const auto t : by)
            if (const auto it = moving.find(t); it != moving.end())
                maps.push_back(&it->second);
        if (own(slot) && !maps.empty())
            add_move(out, {"distort", {}, unsigned(maps.size()), maps.front()->layer,
                           {maps.front()->speed[0], maps.front()->speed[1]}});
    }
    const auto &d = s.displacement;
    if (d.enabled && info.uber.size() >= std::size_t(d.scale_offset) + 4 && info.uber.size() >= d.uber_registers * 16u)
    {
        float amount = 0, dir[3]{1, 0, 0};
        std::memcpy(&amount, info.uber.data() + d.scale_offset, 4);
        if (!d.normal_direction && info.uber.size() >= std::size_t(d.direction_offset) + 12)
            std::memcpy(dir, info.uber.data() + d.direction_offset, 12);
        const float length = d.normal_direction ? 1.f : std::hypot(dir[0], dir[1], dir[2]);
        extent = std::isfinite(amount * length) && amount * length != 0 ? std::abs(amount) * std::max(1.f, length) : 0;
        if (extent > 0)
            for (const auto &l : s.displacement_layers)
                if (Moving m{"displace", {}, 0, l.name}; scrolls(info.uber, l, m.speed))
                    add_move(out, m);
    }
    return out;
}
struct Pick
{
    std::string name;
    fs::path package;
    bool loaded{};
    float extent{};
    std::string layer, also;
    float speed[2]{};
};
struct Found
{
    std::atomic_bool done{};
    std::map<std::string, Pick> picks; // method name; written before done
    std::map<std::string, float> bulge; // how far a displacing material moves its surface, by the name a map uses
    std::string other_roles;           // moving roles without a method of their own
    std::string why;
};
void read_package(std::span<const Package> context, const Package &pkg, bool loaded, const std::string &world,
                  Shaders &shaders, std::vector<Row> &rows, std::set<std::string> &sheets, std::vector<Effect> &effects)
{
    std::vector<std::pair<const Asset *, MaterialPreviewInfo>> infos;
    std::set<std::uint64_t> passes; // materials that are only a pass of another one
    // The materials are read side by side: 1 package holds most of them.
    std::vector<std::optional<MaterialPreviewInfo>> read(pkg.assets.size());
    std::for_each(std::execution::par, pkg.assets.begin(), pkg.assets.end(), [&](const Asset &a) {
        if (a.type == "matl")
            try
            {
                read[std::size_t(&a - pkg.assets.data())] = material_preview_info(context, pkg, a);
            }
            catch (const std::exception &)
            {
                // Unreadable here: another asset shows the method.
            }
    });
    for (const auto &a : pkg.assets)
        try
        {
            if (a.type == "matl")
            {
                auto &slot = read[std::size_t(&a - pkg.assets.data())];
                if (!slot)
                    continue;
                auto info = std::move(*slot);
                for (const auto pass : info.pass_materials)
                    if (pass && pass != a.guid)
                        passes.insert(pass);
                if (info.texture_animation)
                    sheets.insert(rsr::lower(a.name));
                infos.emplace_back(&a, std::move(info));
            }
            else if (a.type == "efct" && !a.name.empty())
            {
                auto refs = efct_provider_references(pkg, a);
                if (refs.models.empty() && !refs.materials.empty()) // no render model to precache
                    effects.push_back({a.name, pkg.path, loaded, std::move(refs.materials), {}});
            }
        }
        catch (const std::exception &)
        {
            // Unreadable here: another asset shows the method.
        }
    const auto usable = [&](const Asset &asset, const MaterialPreviewInfo &info) {
        const auto name = rsr::lower(asset.name);
        return name.ends_with(world) && name.find("mrvn/i_") == name.npos && !passes.count(asset.guid) &&
               !info.render_states.empty() && material_draws_alone(info);
    };
    std::set<std::uint64_t> sets;
    for (const auto &[asset, info] : infos)
        if (usable(*asset, info))
            sets.insert(info.shader_set);
    std::for_each(std::execution::par, sets.begin(), sets.end(), [&](std::uint64_t set) {
        try
        {
            shaders.motion(context, set); // kept for the rows below
        }
        catch (const std::exception &)
        {
        }
    });
    for (const auto &[asset, info] : infos)
    {
        if (!usable(*asset, info))
            continue;
        const auto motion = shaders.motion(context, info.shader_set);
        if (!motion)
            continue;
        Row row{asset->name, pkg.path, loaded};
        row.moves = moves_of(*motion, info, row.extent);
        if (row.moves.empty() && !(row.extent > 0))
            continue;
        const auto &state = info.render_states.front();
        row.opaque = !((state.blend_states[0] >> 1) & 1) && !(state.rasterizer_flags & kMaterialRasterizerDepthBias);
        row.avoided = profile().avoid.count(rsr::lower(info.surface_prop)) > 0;
        row.vertex_alpha = motion->displacement.vertex_alpha;
        for (const auto &[slot, texture] : motion->textures)
            row.blend_layers |= slot < info.textures.size() && info.textures[slot] && role_of(texture) == "layerBlend";
        rows.push_back(std::move(row));
    }
}
bool shows(const Moving &x, const Method &m)
{
    return x.kind == m.kind && (m.kind != "scroll" || x.role == m.role) && (m.kind != "distort" || x.maps == m.maps);
}
void choose(Found &out, const std::vector<Row> &rows, const std::set<std::string> &sheets, std::vector<Effect> &effects)
{
    std::set<std::string> known, others;
    for (const auto &m : profile().methods)
    {
        if (m.kind == "scroll")
            known.insert(m.role);
        using Key = std::tuple<bool, bool, std::size_t, bool, bool, std::string, std::string>;
        std::optional<Key> best;
        for (const auto &r : rows)
            for (const auto &x : r.moves)
            {
                if (!shows(x, m))
                    continue;
                Key key{r.avoided, m.kind == "displace" && r.vertex_alpha, r.moves.size() + r.blend_layers, !r.opaque,
                        !r.loaded, rsr::lower(r.name), path_text(r.package)};
                if (best && !(key < *best))
                    continue;
                best = std::move(key);
                Pick p{r.name, r.package, r.loaded, r.extent, x.layer, {}, {x.speed[0], x.speed[1]}};
                std::set<std::string> also;
                for (const auto &o : r.moves)
                    if (!shows(o, m))
                        also.insert(o.kind == "scroll" ? o.role : o.kind == "distort" ? "distortion" : "surface");
                for (const auto &a : also)
                    p.also += (p.also.empty() ? "" : ", ") + a;
                out.picks[m.name] = std::move(p);
            }
    }
    for (const auto &r : rows)
        for (const auto &x : r.moves)
            if (x.kind == "scroll" && !known.count(x.role))
                others.insert(x.role);
    for (const auto &o : others)
        out.other_roles += (out.other_roles.empty() ? "" : ", ") + o;
    const auto flip = std::find_if(profile().methods.begin(), profile().methods.end(),
                                   [](const Method &m) { return m.kind == "flipbook"; });
    if (flip == profile().methods.end())
        return;
    // An endless effect the viewport can draw (loaded) with the fewest layers that are not flipbooks, the smallest first.
    std::optional<std::tuple<bool, bool, bool, std::size_t, float, std::string>> best;
    for (const auto &e : effects)
    {
        const auto still = std::size_t(std::count_if(e.materials.begin(), e.materials.end(), [&](const auto &names) {
            return std::none_of(names.begin(), names.end(), [&](const auto &n) { return sheets.count(n) > 0; });
        }));
        if (still == e.materials.size())
            continue;
        std::tuple key{!e.info.indefinite, !e.loaded, !(e.info.fit_distance > 0), still, e.info.fit_distance, e.name};
        if (best && !(key < *best))
            continue;
        best = std::move(key);
        out.picks[flip->name] = {e.name, e.package, e.loaded};
    }
}
void search(std::shared_ptr<Found> out, std::shared_ptr<const std::vector<Package>> loaded,
            std::shared_ptr<const AssetLocator> index)
{
    try
    {
        const auto &names = map_material_names();
        const auto world = rsr::lower(names.world_suffix() + names.packed);
        const std::span<const Package> open = loaded ? std::span<const Package>(*loaded) : std::span<const Package>{};
        std::vector<std::pair<const Package *, fs::path>> sources;
        std::set<fs::path> seen;
        for (const auto &p : open)
            if (seen.insert(p.path).second && reference_game_package(p.path))
                sources.push_back({&p, p.path});
        if (index)
        {
            const std::string_view suffix[] = {world};
            auto wanted = index->names_ending(suffix);
            const auto more = index->names_of_type("efct");
            wanted.insert(wanted.end(), more.begin(), more.end());
            index->each_holder(wanted, [&](std::size_t, const fs::path &package, std::string_view,
                                           std::string_view type) {
                if ((type == "matl" || type == "efct") && seen.insert(package).second && reference_game_package(package))
                    sources.push_back({nullptr, package});
            });
        }
        if (sources.empty())
            throw std::runtime_error("no package of the installed game was found");
        struct Part
        {
            std::vector<Row> rows;
            std::set<std::string> sheets;
            std::vector<Effect> effects;
        };
        std::vector<Part> parts(sources.size());
        const auto packages = ReferencePackages::shared();
        Shaders shaders(index, open);
        std::atomic_size_t next{};
        {
            std::vector<std::jthread> readers;
            const auto count = std::min<std::size_t>(sources.size(), std::max(1u, std::thread::hardware_concurrency()));
            for (std::size_t n = 0; n < count; ++n)
                readers.emplace_back([&, place = rsr::job_log::here] {
                    const rsr::job_log::Bind bound(place);
                    for (std::size_t at; (at = next++) < sources.size();)
                        try
                        {
                            auto &p = parts[at];
                            if (const auto *pkg = sources[at].first)
                                read_package(open, *pkg, true, world, shaders, p.rows, p.sheets, p.effects);
                            else
                            {
                                const auto own = packages->open(sources[at].second);
                                read_package(*own, own->front(), false, world, shaders, p.rows, p.sheets, p.effects);
                            }
                        }
                        catch (const std::exception &)
                        {
                        }
                });
        }
        rsr::load_trace("reference textures: " + std::to_string(sources.size()) + " packages read");
        Part all;
        for (auto &p : parts)
        {
            std::move(p.rows.begin(), p.rows.end(), std::back_inserter(all.rows));
            all.sheets.merge(p.sheets);
            std::move(p.effects.begin(), p.effects.end(), std::back_inserter(all.effects));
        }
        // Only effects that use a texture sheet are compiled, to learn whether they are endless. Those the map withdrew
        // are not shown here either.
        const auto withdrawn = withdrawn_effects(open, index.get());
        std::erase_if(all.effects, [&](const Effect &e) {
            return withdrawn.covers(e.name, e.materials) || std::none_of(e.materials.begin(), e.materials.end(), [&](const auto &alternatives) {
                return std::any_of(alternatives.begin(), alternatives.end(),
                                   [&](const auto &n) { return all.sheets.count(n) > 0; });
            });
        });
        std::for_each(std::execution::par, all.effects.begin(), all.effects.end(), [&](Effect &e) {
            try
            {
                std::shared_ptr<const std::vector<Package>> own;
                const Package *pkg = nullptr;
                for (const auto &[p, at] : sources)
                    if (p && at == e.package)
                        pkg = p;
                if (!pkg)
                    pkg = &(own = packages->open(e.package))->front();
                for (const auto &a : pkg->assets)
                    if (a.type == "efct" && a.name == e.name)
                        try
                        {
                            if (const auto compiled = compile_efct(inspect_efct(*pkg, a)); compiled.program)
                                e.info = efct_program_info(*compiled.program);
                        }
                        catch (const std::exception &)
                        {
                        }
            }
            catch (const std::exception &)
            {
            }
        });
        rsr::load_trace("reference textures: " + std::to_string(all.effects.size()) + " effects compiled");
        for (const auto &r : all.rows)
            if (r.extent > 0)
            {
                auto &most = out->bulge[rsr::lower(world_material_name(r.name))];
                most = std::max(most, r.extent);
            }
        choose(*out, all.rows, all.sheets, all.effects);
        rsr::load_trace("reference textures: chosen");
    }
    catch (const std::exception &e)
    {
        out->why = e.what();
    }
    out->done = true;
}

// ---- Run ----------------------------------------------------------------------------------------------------------
struct Made
{
    ObjectId id{};
    std::string asset;
    bool effect{};
};
struct Run
{
    std::shared_ptr<Found> found;
    std::map<std::string, Made> made;
};
Run &run()
{
    static Run r;
    return r;
}
bool ready()
{
    auto &r = run();
    if (!r.found)
    {
        std::string why;
        auto index = installed_asset_index(&why);
        if (!index && why.empty())
            return false; // loading
        r.found = std::make_shared<Found>();
        std::thread(search, r.found, map_assets_packages(), std::move(index)).detach();
    }
    return r.found->done;
}
bool anchor_of(const Document &d, ObjectId id, Vec3 &at)
{
    for (const auto &e : d.entities)
    {
        if (e.id == id)
            return object_anchor(e, at);
        for (const auto &b : e.brushes)
            if (b.id == id)
                return object_anchor(b, at);
    }
    for (const auto &t : d.terrains)
        if (t.id == id)
            return object_anchor(t, at);
    return false;
}
std::string replaced(std::string text, std::string_view what, const std::string &with)
{
    if (const auto at = text.find(what); at != text.npos)
        text.replace(at, what.size(), with);
    return text;
}
std::string note_text(const Method &m, const Pick &p)
{
    char speed[64];
    std::snprintf(speed, sizeof speed, "%.4g %.4g", p.speed[0], p.speed[1]);
    const auto how = profile().how.find(m.kind);
    std::string text = m.note + "\n";
    if (how != profile().how.end())
        text += replaced(replaced(how->second, "%layer%", p.layer), "%value%", speed) + "\n";
    text += (m.kind == "flipbook" ? "Effect: " : "Material: ") + p.name;
    if (!p.also.empty())
        text += "\nAlso moving in it: " + p.also;
    return text;
}
ObjectId author_object(Editor &editor, const Method &m, const Pick &p, Vec3 origin, std::string &error)
{
    const auto &q = profile();
    if (m.kind == "flipbook")
    {
        ParticlePlacementOptions o;
        o.effect_name = p.name;
        ObjectId id{};
        const Vec3 middle{q.panel / 2, q.panel / 2, q.effect_lift};
        return place_particle(editor, origin + middle, o, id, error) ? id : 0;
    }
    if (m.kind == "displace")
    {
        // Lifted by how far the material moves it, so it never dips into the floor.
        const auto cells = std::uint32_t(std::max(1., std::floor(q.panel / q.patch_spacing)));
        auto mesh = make_flat_terrain_grid(cells, cells, q.patch_spacing, p.name);
        mesh.uv_projection.emplace();
        double x = 1e300, y = 1e300;
        for (const auto &v : mesh.vertices)
            x = std::min(x, v.position.x), y = std::min(y, v.position.y);
        for (auto &v : mesh.vertices)
        {
            v.position.x += origin.x - x;
            v.position.y += origin.y - y;
            v.position.z = origin.z + q.surface_lift + p.extent;
        }
        return editor.add_terrain(std::move(mesh), error);
    }
    const auto id = editor.add_box(origin,
                                   origin + Vec3{q.panel, q.thickness, q.panel}, p.name);
    if (!id)
        error = "the editor refused the panel";
    return id;
}
// A name no package holds, so the game draws its missing-texture look.
constexpr const char *kNotInstalled = "resource/material_not_installed";
bool author(Editor &editor, const Method &m, Vec3 origin, std::string &error)
{
    error.clear();
    if (!ready())
    {
        error = "the game's materials are still being read";
        return false;
    }
    const auto &found = *run().found;
    const auto pick = found.picks.find(m.name);
    if (pick == found.picks.end() && !found.why.empty())
    {
        error = found.why;
        return false;
    }
    const Document before = editor.document();
    if (pick == found.picks.end())
    {
        // No installed package has such a material. The place stays and names a material nothing holds, so it shows
        // the missing-texture look and the build reports it.
        const auto &q = profile();
        const auto id = editor.add_box(origin,
                                       origin + Vec3{q.panel, q.thickness, q.panel}, kNotInstalled);
        auto notes = editor.document().annotations;
        Annotation n;
        n.id = next_annotation_id(notes);
        n.target = id;
        n.text = m.note + "\nThe installed game packages have no material that does this, so the panel shows the "
                          "missing texture.";
        if (id && anchor_of(editor.document(), id, n.position))
        {
            notes.push_back(std::move(n));
            if (editor.set_annotations(std::move(notes), error))
            {
                run().made[m.name] = {id, kNotInstalled, false};
                return true;
            }
        }
        if (error.empty())
            error = "the editor refused the panel";
        std::string ignored;
        editor.apply_document(before, ignored);
        return false;
    }
    Made made{0, pick->second.name, m.kind == "flipbook"};
    made.id = author_object(editor, m, pick->second, origin, error);
    if (made.id)
    {
        auto notes = editor.document().annotations;
        Annotation n;
        n.id = next_annotation_id(notes);
        n.target = made.id;
        n.text = note_text(m, pick->second);
        if (&m == &profile().methods.front() && !found.other_roles.empty())
            n.text += "\nThe game also slides these textures: " + found.other_roles;
        if (!anchor_of(editor.document(), made.id, n.position))
            error = "the new object has no position";
        else
        {
            notes.push_back(std::move(n));
            if (editor.set_annotations(std::move(notes), error))
            {
                // Not in the loaded packages: its preview is read from the package that holds it.
                if (!made.effect && !pick->second.loaded)
                    map_assets_request_material_from(pick->second.package, pick->second.name);
                run().made[m.name] = std::move(made);
                return true;
            }
        }
    }
    if (error.empty())
        error = "the editor refused the object";
    std::string ignored; // the first reason is the useful one
    editor.apply_document(before, ignored);
    return false;
}
} // namespace

double reference_material_bulge(std::string_view material)
{
    const auto &found = run().found;
    if (!found || !found->done)
        return 0;
    const auto it = found->bulge.find(rsr::lower(world_material_name(material)));
    return it == found->bulge.end() ? 0 : it->second;
}
std::vector<ReferenceExhibit> reference_textures_exhibits()
{
    run() = {};
    const auto &p = profile();
    std::vector<ReferenceExhibit> out;
    if (!p.error.empty())
        return out;
    for (const auto &m : p.methods)
    {
        const bool panel = m.kind == "scroll" || m.kind == "distort";
        ReferenceExhibit e;
        e.name = m.name;
        e.section = p.section;
        e.note = m.note;
        e.width = p.panel;
        e.depth = panel ? p.thickness : p.panel;
        e.ready = ready;
        e.author = [&m](Editor &editor, Vec3 origin, std::string &error) { return author(editor, m, origin, error); };
        out.push_back(std::move(e));
    }
    return out;
}
std::vector<std::string> reference_textures_check(const Document &d)
{
    const auto &p = profile();
    if (!p.error.empty())
        return {p.error};
    std::vector<std::string> out;
    std::set<ObjectId> noted;
    for (const auto &n : d.annotations)
        if (n.target && !n.text.empty())
            noted.insert(n.target);
    for (const auto &m : p.methods)
    {
        const auto bad = [&](const std::string &why) { out.push_back("texture exhibit " + m.name + ": " + why); };
        const auto it = run().made.find(m.name);
        if (it == run().made.end())
        {
            bad("was not made");
            continue;
        }
        const auto &made = it->second;
        if (Vec3 at; !anchor_of(d, made.id, at))
        {
            bad("is not in the map");
            continue;
        }
        if (!noted.count(made.id))
            bad("has no note");
        bool uses = false;
        for (const auto &e : d.entities)
        {
            if (e.id == made.id)
                uses |= std::any_of(e.properties.begin(), e.properties.end(),
                                    [&](const auto &kv) { return kv.second == made.asset; });
            for (const auto &b : e.brushes)
                if (b.id == made.id)
                    uses |= std::all_of(b.faces.begin(), b.faces.end(),
                                        [&](const Face &f) { return f.material == made.asset; });
        }
        for (const auto &t : d.terrains)
            if (t.id == made.id)
                uses |= std::find(t.materials.begin(), t.materials.end(), made.asset) != t.materials.end();
        if (!uses)
            bad("does not use " + made.asset);
    }
    return out;
}
} // namespace rsr::map
