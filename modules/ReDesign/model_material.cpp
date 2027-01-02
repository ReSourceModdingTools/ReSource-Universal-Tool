#include <atomic>
#include "formats/settings.hpp"
#include "displacement_uploads.hpp"
#include <shared_mutex>
#include <cstdio>
#include <cstdlib>
#include "engine/model_material.hpp"
#include "engine/model_material_displacement.hpp"
#include "foundation/model_material_indexed.hpp"
#include "formats/material.hpp"
#include "foundation/guid.hpp"
#include <bit>
#include <charconv>
#include "engine/texture_gpu.hpp"
#include "engine/texture_streaming.hpp"
#include "engine/texture_streaming_internal.hpp"
#include "engine/vtf_decode.hpp"
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <unordered_map>
#include <string_view>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <tuple>
#include <set>
#include <sstream>
#include <cctype>
#include <optional>
#include <memory>
#include <limits>

// Original viewer material implementation. MATL15/SHDS11/SHDR12 field facts:
// ReSource declarative catalogs050/055/056/108, r-ex/rexx and rika. Application
// renderers and their source are not imported. The shader is a local material
// viewer, not a claim of complete game lighting or native shader equivalence.
namespace rsr
{
namespace
{
using Microsoft::WRL::ComPtr;
struct Located
{
    const Package *package = nullptr;
    const Asset *asset = nullptr;
};
void check(HRESULT result, const char *text)
{
    if (FAILED(result))
        throw Error(text);
}
// Decoded RPAK textures shared by every library over the same immutable package set, device and size cap
// (the editor's asset workers each own a library): a texture used by many materials is decoded and uploaded
// once instead of once per worker. Concurrent requests for one GUID wait for the first decoder.
// Per-GUID build-once map: concurrent requests for one GUID wait for the first builder, distinct GUIDs build in
// parallel (ID3D11Device creation calls are free-threaded). A builder that throws leaves the GUID unbuilt.
template <class Value, class Key = std::uint64_t> struct OnceMap
{
    std::mutex mutex;
    std::condition_variable ready;
    std::map<Key, Value> done;
    std::set<Key> building;
    template <class Build> Value get(Key guid, Build &&build)
    {
        {
            std::unique_lock lock(mutex);
            for (;;)
            {
                if (auto found = done.find(guid); found != done.end())
                    return found->second;
                if (!building.contains(guid))
                    break;
                ready.wait(lock);
            }
            building.insert(guid);
        }
        struct Release
        {
            OnceMap &self;
            Key guid;
            ~Release()
            {
                {
                    std::lock_guard lock(self.mutex);
                    self.building.erase(guid);
                }
                self.ready.notify_all();
            }
        } release{*this, guid};
        auto value = build();
        {
            std::lock_guard lock(mutex);
            done.emplace(guid, value);
        }
        return value;
    }
};
// Pixel shader of one SHDS: exported bytecode, D3DReflect, CreatePixelShader and the CBufUberStatic uv1 scan are
// done once per shader set and shared by every material (and every worker library) using it. A missing SHDS/SHDR
// is cached as error so the materials degrade to the editor shader instead of failing.
// A shader set whose pixel stage has no default permutation is depth-only in the engine (depth_prepass, depth_shadow).
constexpr const char *kEmptyPixelPermutation = "Model default shader permutation is empty";
struct PixelShaderEntry
{
    std::string error;
    Bytes code;
    // Never copied: D3DReflect objects count their references without locking, and workers share this entry.
    ComPtr<ID3D11ShaderReflection> reflection;
    D3D11_SHADER_DESC desc{};
    ComPtr<ID3D11PixelShader> ps;
    std::string ps_error;
    bool uv1_on_mesh = false;
    /* the game PS scales c_uv1Translate by c_gameTime (a scroll velocity, not a static offset) */
    bool uv1_scrolls = false;
    /* the game PS contains a discard instruction: only then does the game alpha test this shader set */
    bool discards = false;
    /* probe-indexed variant (CBufModelInstance read from t127 by RSRREC0), null with indexed_error when not
       rewritable */
    ComPtr<ID3D11PixelShader> indexed_ps;
    IndexedPixelShader indexed;
    std::string indexed_error;
    Bytes vcode;
    std::string vertex_error;
    std::size_t ps_texture_count = 0, total_texture_count = 0;
};
// Decoded RPAK textures and pixel shaders shared by every library over the same immutable package set, device and
// size cap (the editor's asset workers each own a library): decoded/created once instead of once per worker.
// SharedTextures already scopes shader objects to one D3D device and package set.
struct IndexedVariant
{
    IndexedPixelShader shader;
    ComPtr<ID3D11PixelShader> ps;
    std::string error;
};
using IndexedKey = std::array<std::uint32_t, 6>; // DXBC checksum, cbuffer slot, adapter ABI
using DisplacementView = ComPtr<ID3D11ShaderResourceView>;
struct CachedTexture
{
    GpuTexture gpu;
    bool capped = false;
};
struct TextureStore
{
    OnceMap<CachedTexture> textures;
    detail::DisplacementUploads<DisplacementView> uploads; // destroyed before textures
};
struct SharedTextures : TextureStore
{
    OnceMap<std::shared_ptr<const IndexedVariant>, IndexedKey> variants;
    // shader set GUID + package of its copy (null: the package-independent copy); see Impl::find
    OnceMap<std::shared_ptr<const PixelShaderEntry>, std::pair<std::uint64_t, const Package *>> shaders;
};
// VS displacement reflection (D3DReflect + disassembly) depends only on the VS bytecode, which many materials and
// shader sets share: analysed once per distinct bytecode per process (failures cached too).
bool cached_native_displacement(const Bytes &code, NativeDisplacement &disp, std::array<int, 3> &slots,
                                std::string &why)
{
    struct Entry
    {
        Bytes code;
        NativeDisplacement disp;
        std::array<int, 3> slots{};
        std::string why;
        bool ok = false;
    };
    static std::mutex mutex;
    static std::unordered_multimap<std::size_t, std::shared_ptr<const Entry>> cache;
    const std::size_t key =
        std::hash<std::string_view>{}(std::string_view(reinterpret_cast<const char *>(code.data()), code.size()));
    auto copy = [&](const Entry &e) {
        disp = e.disp;
        slots = e.slots;
        why = e.why;
        return e.ok;
    };
    {
        std::lock_guard lock(mutex);
        for (auto [it, end] = cache.equal_range(key); it != end; ++it)
            if (it->second->code == code)
                return copy(*it->second);
    }
    auto e = std::make_shared<Entry>();
    e->code = code;
    e->ok = reflect_native_displacement(code, e->disp, e->slots, e->why);
    {
        std::lock_guard lock(mutex);
        cache.emplace(key, e);
    }
    return copy(*e);
}
// Missing dependencies are reported once per GUID per process, not once per material/worker.
void note_substitution(std::uint64_t id, const char *what, const std::string &why)
{
    static std::mutex m;
    static std::set<std::uint64_t> seen;
    {
        std::lock_guard lock(m);
        if (!seen.insert(id).second)
            return;
    }
    std::fprintf(stderr, "[material-fallback] %s 0x%016llx: %s; neutral default substituted\n", what,
                 static_cast<unsigned long long>(id), why.c_str());
}
struct SharedTextureRegistry
{
    std::mutex mutex;
    std::map<std::tuple<const void *, ID3D11Device *, unsigned>, std::weak_ptr<SharedTextures>> entries;
};
SharedTextureRegistry &shared_texture_registry()
{
    static SharedTextureRegistry registry;
    return registry;
}
std::shared_ptr<SharedTextures> shared_textures(const void *packages, ID3D11Device *device, unsigned max_dimension)
{
    auto &registry = shared_texture_registry();
    std::lock_guard lock(registry.mutex);
    std::erase_if(registry.entries, [](const auto &e) { return e.second.expired(); });
    auto &slot = registry.entries[{packages, device, max_dimension}];
    auto value = slot.lock();
    if (!value)
    {
        value = std::make_shared<SharedTextures>();
        slot = value;
    }
    return value;
}
// Consume our normalized MSW3 exporter rather than reinterpreting every SHDR
// CPU descriptor profile a second time in the renderer.
Bytes pixel_code(Located found, unsigned stage = 0)
{
    const auto &p = *found.package;
    const auto &a = *found.asset;
    if (a.type != "shdr" || p.view().u8(a.header.offset + 8) != stage)
        throw Error("Model material requires a pixel shader");
    auto exported = export_shader(p, a);
    if (exported.files.size() != 1)
        throw Error("Model pixel shader did not export one MSW");
    const View v{exported.files[0].bytes};
    v.require(0, 21);
    if (v.u32(0) != 0x0357534d || v.u8(4) != 0)
        throw Error("Model pixel shader export is not standalone MSW3");
    const auto count = v.u64(12);
    // Bounded by the export itself (24-byte records after the 21-byte header), so count * 24 cannot overflow.
    if (!count || count > (exported.files[0].bytes.size() - 21) / 24)
        throw Error("Model shader has invalid MSW permutation count");
    v.require(21, count * 24);
    std::set<std::uint64_t> seen;
    std::uint64_t index = 0;
    while (seen.insert(index).second)
    {
        const auto at = 21 + index * 24;
        const auto size = v.u32(at), relative = v.u32(at + 4);
        if (size == UINT32_MAX && relative == UINT32_MAX)
            throw Error(kEmptyPixelPermutation);
        if (!relative)
        {
            if (size >= count)
                throw Error("Model MSW shader reference is outside permutations");
            index = size;
            continue;
        }
        if (!size)
            throw Error("Model default shader bytecode is empty");
        const auto bytes = v.slice(at + relative, size).bytes;
        return Bytes(bytes.begin(), bytes.end());
    }
    throw Error("Model default shader permutation cycle");
}
std::uint64_t shaderset_pixel(Located found, const char *stage_key = "\"pixelShader\":")
{
    // This bounded structured field comes from our common SHDS decoder. Unlike
    // a packed stage export it does not require both stages in the same package.
    const auto text = shader_preview_json(*found.package, *found.asset);
    const std::string key = stage_key;
    auto at = text.find(key);
    if (at == std::string::npos)
        throw Error("Shader set has no normalized pixel shader GUID");
    at += key.size();
    while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at])))
        ++at;
    if (at >= text.size() || text[at++] != '\"' || text.size() - at < 17 || text[at + 16] != '\"')
        throw Error("Shader set normalized pixel GUID is malformed");
    std::uint64_t value = 0;
    const auto parsed = std::from_chars(text.data() + at, text.data() + at + 16, value, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + at + 16 || !value)
        throw Error("Shader set normalized pixel GUID is invalid");
    return value;
}
// layer0/layer1: Apex two-layer (_bm) blend: rgb albedo tints, layer0.w blend ramp, layer1.w enabled.
struct Parameters
{
    float tint[4] = {1, 1, 1, 1};
    float emission[4] = {1, 1, 1, 1};
    float options[4] = {0, -1, 0, 1};
    float layer0[4] = {1, 1, 1, 1};
    float layer1[4] = {1, 1, 1, 0};
    float uv_row0[4] = {1, 0, 0, 0};
    float uv_row1[4] = {0, 1, 0, 0};
    float detail_row0[4] = {0, 0, 0, 0};
    float detail_row1[4] = {0, 0, 0, 0};
    float detail_xf0[4] = {0, 0, 0, 0};
    float detail_xf1[4] = {0, 0, 0, 0};
}; /* uv rows: c_uv1RotScaleX/Y with c_uv1Translate */
std::string key(std::string value)
{
    value = lower(value);
    const bool prefix = value.starts_with("c_");
    value.erase(std::remove(value.begin(), value.end(), '_'), value.end());
    if (prefix)
        value.erase(0, 1);
    return value;
}
bool finite(std::span<const float> values)
{
    return std::all_of(values.begin(), values.end(), [](float value) { return std::isfinite(value); });
}
// Reflected material constants the editor maps, by key() form (shader ABI names, any c_ prefix and '_' removed).
enum class ConstantRole
{
    layer0_tint,
    layer1_tint,
    layer_blend_ramp,
    uv1_row0,
    uv1_row1,
    uv1_translate,
    uv2_row0,
    uv2_row1,
    uv2_translate,
    tint,
    emission,
    alpha_reference,
    opacity,
    normal_scale
};
struct ConstantSchema
{
    std::string_view key;
    ConstantRole role;
    unsigned min_columns, max_columns;
};
constexpr ConstantSchema constantSchema[] = {{"zupblendingvertexalphaandl0albedotint", ConstantRole::layer0_tint, 4, 4},
                                             {"l0perfglossandl1albedotint", ConstantRole::layer1_tint, 4, 4},
                                             {"layerblendramp", ConstantRole::layer_blend_ramp, 1, 4},
                                             {"uv1rotscalex", ConstantRole::uv1_row0, 2, 4},
                                             {"uv1rotscaley", ConstantRole::uv1_row1, 2, 4},
                                             {"uv1translate", ConstantRole::uv1_translate, 2, 4},
                                             {"uv2rotscalex", ConstantRole::uv2_row0, 2, 4},
                                             {"uv2rotscaley", ConstantRole::uv2_row1, 2, 4},
                                             {"uv2translate", ConstantRole::uv2_translate, 2, 4},
                                             {"tint", ConstantRole::tint, 3, 4},
                                             {"albedotint", ConstantRole::tint, 3, 4},
                                             {"basecolortint", ConstantRole::tint, 3, 4},
                                             {"colortint", ConstantRole::tint, 3, 4},
                                             {"emissivetint", ConstantRole::emission, 3, 4},
                                             {"selfillumtint", ConstantRole::emission, 3, 4},
                                             {"alphatestreference", ConstantRole::alpha_reference, 1, 1},
                                             {"alphatestref", ConstantRole::alpha_reference, 1, 1},
                                             {"opacity", ConstantRole::opacity, 1, 1},
                                             {"materialopacity", ConstantRole::opacity, 1, 1},
                                             {"normalmapscale", ConstantRole::normal_scale, 1, 1}};
// Source-port Uber: the reflected "source" float4 array; element 6 carries tint.rgb/opacity.
constexpr unsigned kSourceUberTintElement = 6;
void parameters(ID3D11ShaderReflectionType *type, std::uint32_t base, std::string name,
                std::span<const std::uint8_t> uber, Parameters &out)
{
    D3D11_SHADER_TYPE_DESC desc{};
    check(type->GetDesc(&desc), "Model material constant type reflection failed");
    if (desc.Elements)
    {
        if (key(name) == "source" && base == 0 && desc.Elements > kSourceUberTintElement &&
            desc.Type == D3D_SVT_FLOAT && desc.Rows == 1 && desc.Columns == 4 &&
            uber.size() >= std::size_t(desc.Elements) * 16)
        {
            std::memcpy(out.tint, uber.data() + kSourceUberTintElement * 16, 16);
            if (!finite(out.tint))
                throw Error("Source Uber tint/opacity is nonfinite");
            out.options[0] = float(unsigned(out.options[0]) | 16u);
        }
        return;
    }
    if (desc.Members)
    {
        for (unsigned i = 0; i < desc.Members; ++i)
        {
            auto *member = type->GetMemberTypeByIndex(i);
            D3D11_SHADER_TYPE_DESC md{};
            check(member->GetDesc(&md), "Model material member reflection failed");
            const auto *member_name = type->GetMemberTypeName(i);
            parameters(member, base + md.Offset, member_name ? member_name : "", uber, out);
        }
        return;
    }
    if (desc.Type != D3D_SVT_FLOAT || desc.Rows != 1 || desc.Columns > 4 || base > uber.size() ||
        desc.Columns * 4 > uber.size() - base)
        return;
    // Authored sentinels (inf, or magnitudes past 1e6 such as unbounded fade distances) are valid for the game
    // shader, which reads the raw CBufUberStatic bytes; only the editor-side mapping below skips them.
    float values[4]{};
    std::memcpy(values, uber.data() + base, desc.Columns * 4);
    if (!finite(std::span(values, desc.Columns)))
        return;
    if (rsr::env_setting("RSR_MATERIAL_REFLECT"))
        std::fprintf(stderr, "[material-param] %s = %g %g %g %g\n", name.c_str(), values[0], values[1], values[2],
                     values[3]);
    const auto normalized = key(name);
    const auto field = std::find_if(std::begin(constantSchema), std::end(constantSchema),
                                    [&](const ConstantSchema &c) { return c.key == normalized; });
    if (field == std::end(constantSchema) || desc.Columns < field->min_columns || desc.Columns > field->max_columns)
        return;
    switch (field->role)
    {
    case ConstantRole::layer0_tint:
        std::copy_n(values + 1, 3, out.layer0);
        break;
    case ConstantRole::layer1_tint:
        std::copy_n(values + 1, 3, out.layer1);
        break;
    case ConstantRole::layer_blend_ramp:
        out.layer0[3] = values[0];
        break;
    case ConstantRole::uv1_row0:
        std::copy_n(values, 2, out.uv_row0);
        break;
    case ConstantRole::uv1_row1:
        std::copy_n(values, 2, out.uv_row1);
        break;
    case ConstantRole::uv1_translate:
        out.uv_row0[2] = values[0];
        out.uv_row1[2] = values[1];
        break;
    case ConstantRole::uv2_row0:
        std::copy_n(values, 2, out.detail_row0);
        break;
    case ConstantRole::uv2_row1:
        std::copy_n(values, 2, out.detail_row1);
        break;
    case ConstantRole::uv2_translate:
        out.detail_row0[2] = values[0];
        out.detail_row1[2] = values[1];
        break;
    case ConstantRole::tint:
        std::copy_n(values, desc.Columns, out.tint);
        break;
    case ConstantRole::emission:
        std::copy_n(values, 3, out.emission);
        break;
    case ConstantRole::alpha_reference:
        out.options[1] = std::clamp(values[0], 0.f, 1.f);
        break;
    case ConstantRole::opacity:
        out.tint[3] *= std::clamp(values[0], 0.f, 1.f);
        break;
    case ConstantRole::normal_scale:
        out.options[3] = std::max(values[0], 0.f);
        break;
    }
}
int texture_role(std::string name)
{
    name = lower(name);
    if (name == "albedotexture" || name == "albedo" || name == "albedomap" || name == "basetexture" ||
        name == "diffusetexture" || name == "basemap")
        return 0;
    if (name == "normaltexture" || name == "normalmap" || name == "normal")
        return 1;
    if (name == "emissivetexture" || name == "emissivemap" || name == "emissive" || name == "selfillumtexture")
        return 2;
    if (name == "glosstexture" || name == "glossmap")
        return 3;
    if (name == "albedo2texture")
        return 4;
    if (name == "layerblendtexture")
        return 5;
    if (name == "detailtexture")
        return 6;
    if (name == "spectexture" || name == "specularmap" || name == "speculartexture")
        return 7;
    // Game PS coverage = albedo.a * opacityMultiplyTexture.r (alpha test and blend alike); the albedo may carry no
    // alpha at all (BC1), so the separate slot is the material's opacity.
    if (name == "opacitymultiplytexture")
        return 8;
    return -1;
}
// Adapted from our authored Alpha vpk_material_preview.h and port_materials parser.
// The original adapter, not upstream RSX parser/application code, supplies these rules.
struct VmtNode
{
    std::map<std::string, std::string> values;
    std::multimap<std::string, VmtNode> blocks;
    std::vector<std::string> block_order; /* authored order of nested block names (proxy evaluation order) */
};
struct VmtParser
{
    std::string_view text;
    std::size_t at = 0;
    std::string token()
    {
        for (;;)
        {
            while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at])))
                ++at;
            if (at + 1 < text.size() && text.substr(at, 2) == "//")
            {
                while (at < text.size() && text[at] != '\n')
                    ++at;
                continue;
            }
            if (at + 1 < text.size() && text.substr(at, 2) == "/*")
            {
                auto end = text.find("*/", at + 2);
                if (end == std::string_view::npos)
                    throw Error("Unterminated VMT comment");
                at = end + 2;
                continue;
            }
            break;
        }
        if (at == text.size())
            return {};
        auto c = text[at++];
        if (c == '{' || c == '}')
            return std::string(1, c);
        std::string value;
        if (c == '\"')
        {
            bool done = false;
            while (at < text.size())
            {
                c = text[at++];
                if (c == '\\' && at < text.size() && text[at] == '\"')
                {
                    value += '\"';
                    ++at;
                }
                else if (c == '\"')
                {
                    done = true;
                    break;
                }
                else
                    value += c;
            }
            if (!done)
                throw Error("Unterminated VMT string");
        }
        else
        {
            value += c;
            while (at < text.size() && !std::isspace(static_cast<unsigned char>(text[at])) && text[at] != '{' &&
                   text[at] != '}')
                value += text[at++];
        }
        if (value.find('\0') != std::string::npos)
            throw Error("Binary VMT token");
        return value;
    }
    VmtNode block()
    { /* explicit stack: nesting depth is bounded only by the text */
        std::vector<std::pair<std::string, VmtNode>> open(1);
        for (;;)
        {
            auto name = lower(token());
            if (name == "}")
            {
                if (open.size() == 1)
                    return std::move(open.back().second);
                auto done = std::move(open.back());
                open.pop_back();
                open.back().second.block_order.push_back(done.first);
                open.back().second.blocks.emplace(std::move(done.first), std::move(done.second));
                continue;
            }
            if (name.starts_with("["))
                continue;
            if (name.empty() || name == "{")
                throw Error("Malformed VMT key/value block");
            auto value = token();
            auto &out = open.back().second;
            if (value == "{")
            {
                open.emplace_back(std::move(name), VmtNode{});
            }
            else
            {
                if (value.empty() || value == "}")
                    throw Error("VMT key lacks value");
                if (out.values.contains(name) && out.values[name] != value)
                    throw Error("Conflicting duplicate VMT parameter");
                out.values[name] = value;
            }
        }
    }
};
std::string material_key(std::string name)
{
    return material_asset_key(name);
}
float vmt_scalar(const VmtNode &node, const char *name, float fallback)
{
    auto i = node.values.find(name);
    if (i == node.values.end())
        return fallback;
    std::size_t end = 0;
    float value = 0;
    try
    {
        value = std::stof(i->second, &end);
    }
    catch (const std::exception &)
    { // std::invalid_argument / std::out_of_range: reported as the named VMT parameter below
        end = std::string::npos;
    }
    if (end != i->second.size() || !std::isfinite(value))
        throw Error(std::string("Invalid VMT scalar ") + name);
    return value;
}
void vmt_color(const VmtNode &node, const char *name, float *color)
{
    auto i = node.values.find(name);
    if (i == node.values.end())
        return;
    auto text = i->second;
    const bool bytes = text.find('{') != std::string::npos;
    for (auto &c : text)
        if (c == '[' || c == ']' || c == '{' || c == '}' || c == ',')
            c = ' ';
    std::istringstream stream(text);
    float value[3];
    std::string extra;
    if (!(stream >> value[0] >> value[1] >> value[2]) || (stream >> extra) || !finite(value))
        throw Error(std::string("Invalid VMT color ") + name);
    for (int j = 0; j < 3; ++j)
    {
        color[j] = value[j] / (bytes ? 255.f : 1.f);
        if (color[j] < 0)
            throw Error("VMT color is negative");
    }
}

}
// Shared Source material path rule (declared in model_material.hpp).
std::string material_path(std::string raw, const char *extension)
{
    std::replace(raw.begin(), raw.end(), '\\', '/');
    while (raw.starts_with("./"))
        raw.erase(0, 2);
    raw = lower(raw);
    if (!raw.starts_with("materials/"))
        raw = "materials/" + raw;
    if (!raw.ends_with(extension))
        raw += extension;
    return path_text(checked_relative(raw));
}
// Shader and values of one VMT with Patch include/insert/replace applied; read returns a member's bytes by path.
std::pair<std::string, VmtNode> resolve_vmt(const std::string &name, std::set<std::string> &stack,
                                            const std::function<Bytes(const std::string &)> &read)
{
    if (!stack.insert(name).second)
        throw Error("VMT include cycle");
    auto bytes = read(name);
    std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    if (text.starts_with("\xef\xbb\xbf"))
        text.remove_prefix(3);
    VmtParser parser{text};
    auto shader = lower(parser.token());
    if (shader.empty() || parser.token() != "{")
        throw Error("VMT requires shader and block");
    auto node = parser.block();
    if (!parser.token().empty())
        throw Error("Unexpected VMT trailing tokens");
    if (shader == "patch")
    {
        auto include = node.values.find("include");
        if (include == node.values.end())
            throw Error("VMT Patch is missing include");
        auto inherited = resolve_vmt(material_path(include->second, ".vmt"), stack, read);
        for (auto operation : {"insert", "replace"})
            if (auto block = node.blocks.find(operation); block != node.blocks.end())
            {
                if (!block->second.blocks.empty())
                    throw Error("Nested VMT Patch material blocks are unsupported");
                for (const auto &[key, value] : block->second.values)
                {
                    const bool exists = inherited.second.values.contains(key);
                    if (std::string_view(operation) == "replace" || !exists)
                        inherited.second.values[key] = value;
                }
            }
        stack.erase(name);
        return inherited;
    }
    stack.erase(name);
    return {shader, std::move(node)};
}
// VMT material proxy program, evaluated per draw at the preview clock. Semantics follow Valve's Source SDK 2013
// mathproxy.cpp / functionproxy.cpp (operators), texturescrollmaterialproxy.cpp (TextureScroll),
// TextureTransform and AnimatedTexture, the same operator set as modules/RePort/porting/port_vmt_visual_math.py.
// Proxies run in authored order over the VMT's own variables; proxies that need game state (entity, gameplay
// callbacks) keep their declared values and are named in the binding warnings.
// VTF frame index of `value` wrapped into [0, frames). Proxy math can yield any finite or infinite value, so the
// wrap stays in floating point (a float -> integer cast of an out-of-range value is undefined behaviour).
static std::size_t wrap_frame(double value, std::size_t frames)
{
    if (!frames || !std::isfinite(value))
        return 0;
    double wrapped = std::fmod(std::floor(value), double(frames));
    if (wrapped < 0)
        wrapped += double(frames);
    return std::min(std::size_t(wrapped), frames - 1);
}
struct VmtProxyProgram
{
    struct Value
    {
        std::array<float, 6> v{};
        unsigned n = 0;
        bool matrix = false;
    }; // matrix: 2x3 rows {a,b,c,d,e,f}: u'=a*u+b*v+c, v'=d*u+e*v+f
    struct Proxy
    {
        std::string name;
        std::map<std::string, std::string> fields;
    };
    std::map<std::string, Value> initial;
    std::vector<Proxy> proxies;
    std::map<std::string, unsigned>
        texture_frames; // VTF frame count per texture var (lower-case), from the loaded textures
    static std::optional<Value> parse(std::string text)
    {
        auto lowered = lower(text);
        if (lowered.find("center") != std::string::npos || lowered.find("scale") != std::string::npos ||
            lowered.find("rotate") != std::string::npos || lowered.find("translate") != std::string::npos)
        {
            std::istringstream s(lowered);
            std::string word;
            float c[2]{.5f, .5f}, sc[2]{1, 1}, r = 0, t[2]{0, 0};
            while (s >> word)
            {
                if (word == "center")
                {
                    if (!(s >> c[0] >> c[1]))
                        return std::nullopt;
                }
                else if (word == "scale")
                {
                    if (!(s >> sc[0] >> sc[1]))
                        return std::nullopt;
                }
                else if (word == "rotate")
                {
                    if (!(s >> r))
                        return std::nullopt;
                }
                else if (word == "translate")
                {
                    if (!(s >> t[0] >> t[1]))
                        return std::nullopt;
                }
                else
                    return std::nullopt;
            }
            return transform(c, sc, r, t);
        }
        const bool bytes = text.find('{') != std::string::npos;
        for (auto &ch : text)
            if (ch == '[' || ch == ']' || ch == '{' || ch == '}')
                ch = ' ';
        std::istringstream s(text);
        Value out;
        std::string word;
        while (s >> word)
        {
            if (out.n == 4)
                return std::nullopt;
            std::size_t end = 0;
            float value = 0;
            try
            {
                value = std::stof(word, &end);
            }
            catch (...)
            {
                return std::nullopt;
            }
            if (end != word.size() || !std::isfinite(value))
                return std::nullopt;
            out.v[out.n++] = bytes ? value / 255.f : value;
        }
        if (!out.n)
            return std::nullopt;
        return out;
    }
    // M = T(center+translate) * R(rotate degrees) * S(scale) * T(-center)
    // (Valve TextureTransform and matrix parameters).
    static Value transform(const float *c, const float *sc, float degrees, const float *t)
    {
        const float a = degrees * 3.14159265358979f / 180.f, cs = std::cos(a), sn = std::sin(a);
        Value m;
        m.matrix = true;
        m.n = 6;
        m.v = {cs * sc[0], -sn * sc[1], 0, sn * sc[0], cs * sc[1], 0};
        m.v[2] = c[0] + t[0] - (m.v[0] * c[0] + m.v[1] * c[1]);
        m.v[5] = c[1] + t[1] - (m.v[3] * c[0] + m.v[4] * c[1]);
        return m;
    }
    static bool time_source(std::string_view name)
    {
        return name == "sine" || name == "linearramp" || name == "currenttime" || name == "uniformnoise" ||
               name == "gaussiannoise" || name == "texturescroll" || name == "animatedtexture";
    }
    static bool supported(std::string_view name)
    {
        return time_source(name) || name == "add" || name == "subtract" || name == "multiply" || name == "divide" ||
               name == "equals" || name == "abs" || name == "frac" || name == "int" || name == "clamp" ||
               name == "lessorequal" || name == "selectfirstifnonzero" || name == "wrapminmax" ||
               name == "texturetransform";
    }
    struct Result
    {
        std::map<std::string, Value> vars;
        std::set<std::string> written;
    };
    Result run(double seconds) const
    {
        Result r{initial, {}};
        auto &vars = r.vars;
        const double time = std::max(0.0, seconds);
        auto parse_ref = [](const std::string &text, std::string &var, int &component) {
            var.clear();
            component = -1;
            if (text.empty() || text[0] != '$')
                return false;
            auto at = text.find('[');
            var = lower(text.substr(0, at));
            if (at != std::string::npos)
            {
                auto close = text.find(']', at);
                if (close == std::string::npos)
                    return false;
                try
                {
                    component = std::stoi(text.substr(at + 1, close - at - 1));
                }
                catch (...)
                {
                    return false;
                }
                if (component < 0 || component > 3)
                    return false;
            }
            return true;
        };
        auto read = [&](const Proxy &p, const char *key, float fallback) -> Value {
            Value out;
            out.n = 1;
            out.v[0] = fallback;
            auto f = p.fields.find(key);
            if (f == p.fields.end())
                return out;
            std::string var;
            int component;
            if (parse_ref(f->second, var, component))
            {
                auto found = vars.find(var);
                Value v = found == vars.end() ? Value{{}, 1, false} : found->second;
                if (component >= 0)
                {
                    out.v[0] = unsigned(component) < v.n ? v.v[std::size_t(component)] : 0.f;
                    return out;
                }
                if (!v.n)
                    v.n = 1;
                return v;
            }
            auto parsed = parse(f->second);
            return parsed ? *parsed : out;
        };
        auto scalar = [&](const Proxy &p, const char *key, float fallback) {
            return read(p, key, fallback).v[0];
        };
        auto write = [&](const Proxy &p, const Value &value) {
            auto f = p.fields.find("resultvar");
            if (f == p.fields.end())
                return;
            std::string var;
            int component;
            if (!parse_ref(f->second, var, component))
                return;
            auto &target = vars[var];
            r.written.insert(var);
            if (component >= 0)
            {
                if (target.matrix)
                    return;
                target.n = std::max(target.n, unsigned(component) + 1);
                target.v[std::size_t(component)] = value.v[0];
                return;
            }
            if (value.n == 1 && target.n > 1 && !target.matrix)
            {
                for (unsigned i = 0; i < target.n; ++i)
                    target.v[i] = value.v[0];
                return;
            }
            target = value;
        };
        auto binary = [&](const Proxy &p, auto op) {
            Value a = read(p, "srcvar1", 0), b = read(p, "srcvar2", 0);
            Value out;
            out.n = std::max(a.n, b.n);
            if (a.matrix || b.matrix)
                return;
            for (unsigned i = 0; i < out.n; ++i)
                out.v[i] = op(a.v[a.n == 1 ? 0 : std::min(i, a.n - 1)], b.v[b.n == 1 ? 0 : std::min(i, b.n - 1)]);
            write(p, out);
        };
        auto unary = [&](const Proxy &p, auto op) {
            Value a = read(p, "srcvar1", 0);
            if (a.matrix)
                return;
            for (unsigned i = 0; i < a.n; ++i)
                a.v[i] = op(a.v[i]);
            write(p, a);
        };
        auto single = [&](const Proxy &p, float value) {
            Value out;
            out.n = 1;
            out.v[0] = value;
            write(p, out);
        };
        // Deterministic 60 Hz noise per proxy (the converter's GPU noise contract), so captures are reproducible.
        auto noise = [&](std::size_t index, unsigned lane) {
            std::uint64_t x = std::uint64_t(std::floor(time * 60)) * 0x9E3779B97F4A7C15ull ^
                              (std::uint64_t(index) * 0xBF58476D1CE4E5B9ull + lane);
            x ^= x >> 31;
            x *= 0x94D049BB133111EBull;
            x ^= x >> 29;
            return float(double(x >> 11) / double(1ull << 53));
        };
        for (std::size_t index = 0; index < proxies.size(); ++index)
        {
            const auto &p = proxies[index];
            const auto &n = p.name;
            if (n == "add")
                binary(p, [](float a, float b) { return a + b; });
            else if (n == "subtract")
                binary(p, [](float a, float b) { return a - b; });
            else if (n == "multiply")
                binary(p, [](float a, float b) { return a * b; });
            else if (n == "divide")
                binary(p, [](float a, float b) { return b != 0 ? a / b : a; });
            else if (n == "equals")
            {
                Value a = read(p, "srcvar1", 0);
                write(p, a);
            }
            else if (n == "abs")
                unary(p, [](float a) { return std::abs(a); });
            else if (n == "frac")
                unary(p, [](float a) { return a - std::trunc(a); });
            else if (n == "int")
                unary(p, [](float a) { return std::trunc(a); });
            else if (n == "clamp")
            {
                const float lo = scalar(p, "min", 0), hi = scalar(p, "max", 1);
                unary(p, [&](float a) { return std::clamp(a, std::min(lo, hi), std::max(lo, hi)); });
            }
            else if (n == "sine")
            {
                const float period = scalar(p, "sineperiod", 1), lo = scalar(p, "sinemin", 0),
                            hi = scalar(p, "sinemax", 1), offset = scalar(p, "timeoffset", 0);
                single(p, lo + (hi - lo) * float(.5 + .5 * std::sin(6.283185307179586 * (time - offset) /
                                                                    (period != 0 ? period : 1))));
            }
            else if (n == "linearramp")
                single(p, float(scalar(p, "rate", 1) * time + scalar(p, "initialvalue", 0)));
            else if (n == "currenttime")
                single(p, float(time));
            else if (n == "lessorequal")
            {
                const bool less = scalar(p, "srcvar1", 0) <= scalar(p, "srcvar2", 0);
                write(p, read(p, less ? "lessequalvar" : "greatervar", 0));
            }
            else if (n == "selectfirstifnonzero")
            {
                Value a = read(p, "srcvar1", 0);
                bool nonzero = false;
                for (unsigned i = 0; i < a.n; ++i)
                    nonzero |= a.v[i] != 0;
                write(p, nonzero ? a : read(p, "srcvar2", 0));
            }
            else if (n == "wrapminmax")
            {
                const float lo = scalar(p, "minval", 0), hi = scalar(p, "maxval", 1);
                unary(p, [&](float a) {
                    if (hi <= lo)
                        return lo;
                    const float span = hi - lo, f = (a - lo) / span;
                    return lo + (f - std::floor(f)) * span;
                });
            }
            else if (n == "uniformnoise")
            {
                const float lo = scalar(p, "minval", 0), hi = scalar(p, "maxval", 1);
                single(p, std::min(lo, hi) + (std::max(lo, hi) - std::min(lo, hi)) * noise(index, 0));
            }
            else if (n == "gaussiannoise")
            {
                const float mean = scalar(p, "mean", 0), half = scalar(p, "halfwidth", 1),
                            lo = scalar(p, "minval", -1e6f), hi = scalar(p, "maxval", 1e6f);
                const float u1 = std::max(noise(index, 0), 1e-7f), u2 = noise(index, 1);
                single(p, std::clamp(mean + half * std::sqrt(-2 * std::log(u1)) * std::cos(6.2831853f * u2),
                                     std::min(lo, hi), std::max(lo, hi)));
            }
            else if (n == "texturescroll")
            {
                auto f = p.fields.find("texturescrollvar");
                if (f == p.fields.end())
                    continue;
                std::string var;
                int component;
                if (!parse_ref(f->second, var, component))
                    continue;
                const float rate = scalar(p, "texturescrollrate", 1),
                            angle = scalar(p, "texturescrollangle", 0) * 3.14159265358979f / 180.f,
                            scale = scalar(p, "texturescale", 1);
                double s = time * std::cos(angle) * rate, t = time * std::sin(angle) * rate;
                s -= std::floor(s);
                t -= std::floor(t);
                auto &target = vars[var];
                r.written.insert(var);
                if (target.matrix || (!target.n && var.ends_with("transform")))
                {
                    target.matrix = true;
                    target.n = 6;
                    target.v = {scale, 0, float(s), 0, scale, float(t)};
                }
                else
                {
                    target.matrix = false;
                    target.n = std::max(target.n, 2u);
                    target.v[0] = float(s);
                    target.v[1] = float(t);
                }
            }
            else if (n == "texturetransform")
            {
                auto value = [&](const char *key, unsigned count, float fallback, float *out) {
                    for (unsigned i = 0; i < count; ++i)
                        out[i] = fallback;
                    auto f = p.fields.find(key);
                    if (f == p.fields.end())
                        return;
                    Value v = read(p, key, fallback);
                    if (v.matrix)
                        return;
                    for (unsigned i = 0; i < count; ++i)
                        out[i] = v.v[v.n == 1 ? 0 : std::min(i, v.n - 1)];
                };
                float c[2], sc[2], t[2], rot = 0;
                value("centervar", 2, .5f, c);
                value("scalevar", 2, 1, sc);
                value("translatevar", 2, 0, t);
                value("rotatevar", 1, 0, &rot);
                auto f = p.fields.find("resultvar");
                std::string var;
                int component;
                if (f == p.fields.end() || !parse_ref(f->second, var, component))
                    continue;
                vars[var] = transform(c, sc, rot, t);
                r.written.insert(var);
            }
            else if (n == "animatedtexture")
            {
                auto f = p.fields.find("animatedtextureframenumvar");
                if (f == p.fields.end())
                    continue;
                std::string var;
                int component;
                if (!parse_ref(f->second, var, component))
                    continue;
                const float fps = scalar(p, "animatedtextureframerate", 15);
                const auto tex = p.fields.find("animatedtexturevar");
                unsigned frames = 0;
                if (tex != p.fields.end())
                    if (auto counted = texture_frames.find(lower(tex->second)); counted != texture_frames.end())
                        frames = counted->second;
                const double position = std::max(0.0, time * fps);
                double frame = std::isfinite(position) ? std::floor(position) : 0.0;
                if (frames)
                {
                    if (p.fields.contains("animationnowrap") && scalar(p, "animationnowrap", 0) != 0)
                        frame = std::min(frame, double(frames - 1));
                    else
                        frame = double(wrap_frame(frame, frames));
                }
                else
                    frame = std::min(frame, double(std::numeric_limits<float>::max()));
                auto &target = vars[var];
                r.written.insert(var);
                target.matrix = false;
                target.n = std::max(target.n, 1u);
                target.v[0] = float(frame);
            }
        }
        return r;
    }
};
struct ModelMaterialBinding::Impl
{
    // albedo, normal, emissive, gloss, albedo2, layerBlend, detail, specular, opacityMultiply
    std::array<GpuTexture, 9> textures;
    // VMT proxy animation: program, the constants it starts from, every albedo VTF frame; frame is the last
    // evaluated one.
    std::shared_ptr<const VmtProxyProgram> proxies;
    Parameters base{};
    std::vector<GpuTexture> albedo_frames;
    mutable std::size_t frame = 0;
    ID3D11ShaderResourceView *albedo_view() const
    {
        return albedo_frames.size() > 1 ? albedo_frames[frame % albedo_frames.size()].GetSRV() : textures[0].GetSRV();
    }
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11PixelShader> native_ps, native_indexed_ps;
    ComPtr<ID3D11Buffer> native_uber;
    unsigned native_uber_slot = 0;
    std::vector<std::uint8_t> native_uber_bytes;             // what native_uber holds
    // Names and places the values in it. Held through its shader entry: the reference count of a reflection object is
    // not thread-safe, and every material and worker that uses the shader shares the 1 object.
    std::shared_ptr<ID3D11ShaderReflection> native_reflection;
    std::vector<std::uint64_t> material_textures;            // the material's texture GUIDs by slot
    std::vector<std::pair<unsigned, GpuTexture>> native_textures; // GpuTexture: streamed views resolve at bind
    std::vector<std::string> native_texture_names; // the shader's name of each native_textures entry
    std::array<ComPtr<ID3D11ShaderResourceView>, 3>
        native_vs_textures; // displacement, distortion, distortion2 (VS t32..t34)
};
ModelMaterialBinding ModelMaterialBinding::with_camo(ID3D11ShaderResourceView *pattern, bool by_name) const
{
    if (!pattern || !(takes_camo || by_name) || !implementation)
        return *this;
    auto out = *this;
    auto drawn = std::make_shared<Impl>(*implementation);
    GpuTexture camo;
    camo.view = pattern;
    for (std::size_t i = 0; i < drawn->native_textures.size(); ++i)
        if (by_name ? i < drawn->native_texture_names.size() && material_detail_texture(drawn->native_texture_names[i])
                    : drawn->native_textures[i].first == kMaterialCamoSlot)
            drawn->native_textures[i].second = camo;
    if (auto &detail = drawn->textures[6]; detail.has_view()) // the editor shaders read the same texture by its role
        detail = camo;
    out.implementation = std::move(drawn);
    if (prepass)
        out.prepass = std::make_shared<const ModelMaterialBinding>(prepass->with_camo(pattern, by_name));
    return out;
}
namespace
{
void native_flatten(ID3D11ShaderReflectionType *type, unsigned base, const std::string &name,
                    std::vector<NativeShaderVariable> &out);
}
ModelMaterialBinding ModelMaterialBinding::with_override(
    ID3D11Device *device, std::span<const std::pair<unsigned, ID3D11ShaderResourceView *>> replaced,
    std::span<const MaterialParameterValue> parameters, std::optional<D3D11_CULL_MODE> culling) const
{
    if (!implementation)
        return *this;
    auto out = *this;
    auto drawn = std::make_shared<Impl>(*implementation);
    for (const auto &[slot, view] : replaced)
    {
        if (!view)
            continue;
        GpuTexture texture;
        texture.view = view;
        for (auto &[at, bound] : drawn->native_textures)
            if (at == slot)
                bound = texture;
        // The editor shaders read the same texture by its role.
        const auto id = slot < drawn->material_textures.size() ? drawn->material_textures[slot] : 0;
        for (std::size_t role = 0; id && role < texture_guids.size(); ++role)
            if (texture_guids[role] == id)
                drawn->textures[role] = texture;
    }
    if (!parameters.empty() && drawn->native_uber && drawn->native_reflection)
    {
        std::vector<NativeShaderVariable> fields;
        D3D11_SHADER_DESC shader{};
        check(drawn->native_reflection->GetDesc(&shader), "Native shader reflection failed");
        for (unsigned i = 0; i < shader.ConstantBuffers; ++i)
        {
            auto *buffer = drawn->native_reflection->GetConstantBufferByIndex(i);
            D3D11_SHADER_BUFFER_DESC bd{};
            if (FAILED(buffer->GetDesc(&bd)) || lower(bd.Name ? bd.Name : "") != "cbufuberstatic")
                continue;
            for (unsigned j = 0; j < bd.Variables; ++j)
            {
                auto *variable = buffer->GetVariableByIndex(j);
                D3D11_SHADER_VARIABLE_DESC vd{};
                if (SUCCEEDED(variable->GetDesc(&vd)))
                    native_flatten(variable->GetType(), vd.StartOffset, vd.Name ? vd.Name : "", fields);
            }
        }
        auto &bytes = drawn->native_uber_bytes;
        for (const auto &parameter : parameters)
            for (const auto &field : fields)
            {
                // 1 row of values: what the parameters of a material are.
                if (field.name != parameter.name || field.elements || field.rows != 1)
                    continue;
                const auto count = std::min<std::size_t>(parameter.values.size(), field.columns);
                if (field.offset + count * 4 > bytes.size())
                    continue;
                for (std::size_t k = 0; k < count; ++k)
                {
                    const double value = parameter.values[k];
                    std::uint32_t raw = 0;
                    if (field.type == D3D_SVT_FLOAT)
                        raw = std::bit_cast<std::uint32_t>(float(value));
                    else if (field.type == D3D_SVT_BOOL)
                        raw = value != 0;
                    else if (field.type == D3D_SVT_INT || field.type == D3D_SVT_UINT)
                        raw = std::uint32_t(std::int64_t(value));
                    else
                        continue;
                    std::memcpy(bytes.data() + field.offset + k * 4, &raw, 4);
                }
            }
        D3D11_BUFFER_DESC bd{};
        drawn->native_uber->GetDesc(&bd);
        if (bd.ByteWidth == bytes.size())
        {
            const D3D11_SUBRESOURCE_DATA data{bytes.data(), 0, 0};
            drawn->native_uber.Reset();
            check(device->CreateBuffer(&bd, &data, &drawn->native_uber), "Native uber upload failed");
        }
    }
    if (culling)
        out.cull = *culling;
    out.implementation = std::move(drawn);
    return out;
}
void ModelMaterialBinding::bind_blend(ID3D11DeviceContext *context) const
{
    if (context && implementation)
        context->OMSetBlendState(implementation->blend.Get(), nullptr, UINT_MAX);
}
void ModelMaterialBinding::bind_native(ID3D11DeviceContext *context) const
{
    bind_native(context, false);
}
// VMT proxy results at `seconds` applied over the static VMT parameters; frame receives the selected VTF frame.
static Parameters evaluate_vmt_proxies(const VmtProxyProgram &program, const Parameters &base, std::size_t frames,
                                       std::size_t &frame, double seconds)
{
    const auto result = program.run(seconds);
    Parameters p = base;
    auto get = [&](const char *name) -> const VmtProxyProgram::Value * {
        auto f = result.vars.find(name);
        return f == result.vars.end() ? nullptr : &f->second;
    };
    auto written = [&](const char *name) {
        return result.written.contains(name);
    };
    if (const auto *m = get("$bumptransform"); m && m->matrix)
    {
        p.detail_row0[0] = m->v[0];
        p.detail_row0[1] = m->v[1];
        p.detail_row0[2] = m->v[2];
        p.detail_row1[0] = m->v[3];
        p.detail_row1[1] = m->v[4];
        p.detail_row1[2] = m->v[5];
        p.options[0] = float(unsigned(p.options[0]) | 2048u);
    }
    if (const auto *m = get("$basetexturetransform"); m && m->matrix)
    {
        p.uv_row0[0] = m->v[0];
        p.uv_row0[1] = m->v[1];
        p.uv_row0[2] = m->v[2];
        p.uv_row1[0] = m->v[3];
        p.uv_row1[1] = m->v[4];
        p.uv_row1[2] = m->v[5];
        p.options[0] = float(unsigned(p.options[0]) | 1024u);
    }
    /* Same precedence as the static VMT read: $color2 over $color (each sets tint.rgb). */
    for (const char *name : {"$color", "$color2"})
        if (written(name))
            if (const auto *c = get(name); c && !c->matrix && c->n)
            {
                for (unsigned i = 0; i < 3; ++i)
                    p.tint[i] = std::max(0.f, c->v[c->n == 1 ? 0 : std::min(i, c->n - 1)]);
            }
    if (written("$alpha"))
        if (const auto *a = get("$alpha"); a && !a->matrix && a->n)
            p.tint[3] = std::clamp(a->v[0], 0.f, 1.f);
    if (written("$selfillumtint"))
        if (const auto *e = get("$selfillumtint"); e && !e->matrix && e->n)
        {
            for (unsigned i = 0; i < 3; ++i)
                p.emission[i] = std::max(0.f, e->v[e->n == 1 ? 0 : std::min(i, e->n - 1)]);
        }
    if (const auto *f = get("$frame"); f && !f->matrix && f->n && frames)
        frame = wrap_frame(f->v[0], frames);
    return p;
}
void ModelMaterialBinding::animate(ID3D11DeviceContext *context, double seconds) const
{
    if (!context || !implementation || !implementation->proxies || !implementation->constants)
        return;
    const auto p = evaluate_vmt_proxies(*implementation->proxies, implementation->base,
                                        implementation->albedo_frames.size(), implementation->frame, seconds);
    context->UpdateSubresource(implementation->constants.Get(), 0, nullptr, &p, 0, 0);
}
void ModelMaterialBinding::bind_native(ID3D11DeviceContext *context, bool indexed) const
{
    if (!context || !implementation || !implementation->native_ps)
        return;
    context->PSSetShader(indexed && implementation->native_indexed_ps ? implementation->native_indexed_ps.Get()
                                                                      : implementation->native_ps.Get(),
                         nullptr, 0);
    { // one PSSetShaderResources per run of consecutive slots (same slots and views as per-slot binds)
        ID3D11ShaderResourceView *run[32];
        UINT first = 0, n = 0;
        for (const auto &[slot, view] : implementation->native_textures)
        {
            if (n && (UINT(slot) != first + n || n == 32))
            {
                context->PSSetShaderResources(first, n, run);
                n = 0;
            }
            if (!n)
                first = UINT(slot);
            run[n++] = view.GetSRV();
        }
        if (n)
            context->PSSetShaderResources(first, n, run);
    }
    if (auto *b = implementation->native_uber.Get())
        context->PSSetConstantBuffers(implementation->native_uber_slot, 1, &b);
    if (native && native->displacement.enabled && implementation->native_uber)
    {
        auto *b = implementation->native_uber.Get();
        context->VSSetConstantBuffers(13, 1, &b);
        ID3D11ShaderResourceView *t[3] = {implementation->native_vs_textures[0].Get(),
                                          implementation->native_vs_textures[1].Get(),
                                          implementation->native_vs_textures[2].Get()};
        context->VSSetShaderResources(32, 3, t);
    }
}
namespace
{
void native_flatten(ID3D11ShaderReflectionType *type, unsigned base, const std::string &name,
                    std::vector<NativeShaderVariable> &out)
{
    D3D11_SHADER_TYPE_DESC td{};
    if (!type || FAILED(type->GetDesc(&td)))
        return;
    if (td.Class == D3D_SVC_STRUCT)
    {
        for (unsigned m = 0; m < td.Members; ++m)
        {
            auto *member = type->GetMemberTypeByIndex(m);
            D3D11_SHADER_TYPE_DESC md{};
            if (!member || FAILED(member->GetDesc(&md)))
                continue;
            const char *n = type->GetMemberTypeName(m);
            native_flatten(member, base + md.Offset, name + "." + (n ? n : ""), out);
        }
        return;
    }
    out.push_back({name, base, td.Rows, td.Columns, td.Elements, unsigned(td.Type)});
}
// Wrapping anisotropic material sampler shared by the RPAK and VMT paths, at the D3D11 maximum anisotropy.
ComPtr<ID3D11SamplerState> material_sampler(ID3D11Device *device, const char *failure)
{
    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_ANISOTROPIC;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sampler.MaxAnisotropy = D3D11_REQ_MAXANISOTROPY;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
    ComPtr<ID3D11SamplerState> state;
    check(device->CreateSamplerState(&sampler, &state), failure);
    return state;
}
ComPtr<ID3D11ShaderResourceView> native_solid(ID3D11Device *device, std::uint32_t rgba)
{
    std::array<std::uint32_t, 16> px;
    px.fill(rgba);
    D3D11_TEXTURE2D_DESC d{};
    d.Width = d.Height = 4;
    d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA s{px.data(), 16, 0};
    ComPtr<ID3D11Texture2D> t;
    ComPtr<ID3D11ShaderResourceView> v;
    if (SUCCEEDED(device->CreateTexture2D(&d, &s, &t)))
        device->CreateShaderResourceView(t.Get(), nullptr, &v);
    return v;
}
// Neutral stand-in for an unloaded native texture, chosen by the shader's texture name: flat tangent normal,
// mid-grey albedo/gloss/detail/blend masks, low dielectric specular, black emission, white AO/cavity/opacity masks.
std::uint32_t native_default_color(std::string n)
{
    n = lower(n);
    const auto has = [&](const char *t) {
        return n.find(t) != std::string::npos;
    };
    if (has("normal"))
        return 0xffff8080u;
    if (has("emissive") || has("selfillum"))
        return 0xff000000u;
    if (has("detail") || has("layerblend") || has("distortion") || has("albedo") || has("basecolor") ||
        has("diffuse") || has("gloss") || has("rough"))
        return 0xff808080u;
    if (has("spec"))
        return 0xff383838u;
    return 0xffffffffu;
}
}

void ModelMaterialBinding::bind(ID3D11DeviceContext *context) const
{
    bind_map(context, 1);
}
void ModelMaterialBinding::bind_map_layer(ID3D11DeviceContext *context, unsigned layer, unsigned constant_slot) const
{
    if (layer > 3 || constant_slot >= D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT)
        throw Error("Map material layer/constant slot is outside D3D11 limits");
    if (!context)
        throw Error("Model material layer bind requires context");
    if (!*this)
        throw Error(blocker.empty() ? "Model material layer unavailable" : blocker);
    std::array<ID3D11ShaderResourceView *, 4> textures{};
    for (std::size_t i = 0; i < textures.size(); ++i)
        textures[i] = implementation->textures[i].GetSRV();
    textures[0] = implementation->albedo_view();
    context->PSSetShaderResources(layer ? 8 + (layer - 1) * 4 : 0, 4, textures.data());
    { // opacity multiply (flags 8192): base t29, layers 1-3 at t30-t32
        auto *opacity = implementation->textures[8].GetSRV();
        context->PSSetShaderResources(29 + layer, 1, &opacity);
    }
    context->PSSetSamplers(layer ? 3 + layer - 1 : 0, 1, implementation->sampler.GetAddressOf());
    context->PSSetConstantBuffers(constant_slot, 1, implementation->constants.GetAddressOf());
}
void ModelMaterialBinding::bind_map(ID3D11DeviceContext *context, unsigned constant_slot) const
{
    if (constant_slot >= D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT)
        throw Error("Map material constant slot is outside D3D11 limits");
    if (!context)
        throw Error("Model material bind requires context");
    if (!*this)
        throw Error(blocker.empty() ? "Model material unavailable" : blocker);
    std::array<ID3D11ShaderResourceView *, 4> textures{};
    for (std::size_t i = 0; i < textures.size(); ++i)
        textures[i] = implementation->textures[i].GetSRV();
    textures[0] = implementation->albedo_view();
    context->PSSetShaderResources(0, 4, textures.data());
    {
        std::array<ID3D11ShaderResourceView *, 3> layer{implementation->textures[4].GetSRV(),
                                                        implementation->textures[5].GetSRV(),
                                                        implementation->textures[6].GetSRV()};
        context->PSSetShaderResources(20, 2, layer.data());
        context->PSSetShaderResources(23, 1, &layer[2]);
        auto *specular = implementation->textures[7].GetSRV();
        context->PSSetShaderResources(27, 1, &specular);
        auto *opacity = implementation->textures[8].GetSRV(); // opacity multiply (flags 8192)
        context->PSSetShaderResources(29, 1, &opacity);
    }
    context->PSSetSamplers(0, 1, implementation->sampler.GetAddressOf());
    context->PSSetConstantBuffers(constant_slot, 1, implementation->constants.GetAddressOf());
    context->OMSetBlendState(implementation->blend.Get(), nullptr, UINT_MAX);
}
void tex_stream::request_binding(const ModelMaterialBinding &binding, std::uint32_t wanted_dim)
{
    if (!binding.implementation)
        return;
    for (const auto &t : binding.implementation->textures)
        if (t.stream)
            request_slot(t.stream.get(), wanted_dim);
    for (const auto &[slot, t] : binding.implementation->native_textures)
        if (t.stream)
            request_slot(t.stream.get(), wanted_dim);
}
ID3D11ShaderResourceView *ModelMaterialBinding::texture_view(unsigned role) const
{
    return *this && role < 4 ? implementation->textures[role].GetSRV() : nullptr;
}
ID3D11ShaderResourceView *ModelMaterialBinding::picture_view() const
{
    if (!*this)
        return nullptr;
    auto *painted = implementation->textures[4].GetSRV();
    return painted ? painted : implementation->textures[0].GetSRV();
}
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> ModelMaterialBinding::texture_hold(unsigned role) const
{
    if (!*this || role >= 4)
        return {};
    return tex_stream::hold_texture(implementation->textures[role]);
}
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> ModelMaterialBinding::texture_named(std::string_view name) const
{
    if (*this)
        for (std::size_t i = 0; i < implementation->native_texture_names.size(); ++i)
            if (implementation->native_texture_names[i] == name)
                return tex_stream::hold_texture(implementation->native_textures[i].second);
    return {};
}
std::array<unsigned, 2> ModelMaterialBinding::texture_dimensions(unsigned role) const
{
    if (!*this || role >= 4)
        return {0u, 0u};
    const auto &t = implementation->textures[role];
    return {unsigned(t.width), unsigned(t.height)};
}
void clear_model_material(ID3D11DeviceContext *context)
{
    if (!context)
        return;
    ID3D11ShaderResourceView *textures[4]{};
    ID3D11Buffer *buffer = nullptr;
    context->PSSetShaderResources(0, 4, textures);
    context->PSSetConstantBuffers(1, 1, &buffer);
    context->OMSetBlendState(nullptr, nullptr, UINT_MAX);
}
namespace
{
// What the packages of a library hold, by GUID, VPK member and material name. Read only once built, and shared by every
// library over the same immutable packages (each asset worker owns a library).
struct PackageIndex
{
    std::map<std::uint64_t, std::vector<Located>> assets;
    std::map<std::string, std::vector<Located>> members;
    std::map<std::string, std::set<std::uint64_t>> material_names;
};
std::shared_ptr<const PackageIndex> build_package_index(std::span<const Package> packages)
{
    auto out = std::make_shared<PackageIndex>();
    for (const auto &p : packages)
    {
        if (p.format == "rpak")
            for (const auto &a : p.assets)
            {
                out->assets[a.guid].push_back({&p, &a});
                if (a.type == "matl")
                {
                    auto name = a.name;
                    try
                    {
                        name = material_name(p, a);
                    }
                    catch (const std::exception &)
                    {
                    }
                    out->material_names[material_key(name)].insert(a.guid);
                }
            }
        else if (lower(p.format).find("vpk") != std::string::npos)
            for (const auto &a : p.assets)
            {
                auto name = lower(a.name);
                std::replace(name.begin(), name.end(), '\\', '/');
                out->members[name].push_back({&p, &a});
            }
    }
    return out;
}
// Built by the first library over the packages while the others wait for it; closed with the last of them.
std::shared_ptr<const PackageIndex> package_index(std::span<const Package> packages)
{
    struct Slot
    {
        std::mutex mutex;
        std::weak_ptr<const PackageIndex> index;
    };
    static std::mutex mutex;
    static std::map<std::pair<const Package *, std::size_t>, std::shared_ptr<Slot>> slots;
    std::shared_ptr<Slot> slot;
    {
        std::lock_guard lock(mutex);
        std::erase_if(slots, [](const auto &e) { return e.second.use_count() == 1 && e.second->index.expired(); });
        auto &known = slots[{packages.data(), packages.size()}];
        if (!known)
            known = std::make_shared<Slot>();
        slot = known;
    }
    std::lock_guard lock(slot->mutex);
    auto index = slot->index.lock();
    if (!index)
        slot->index = index = build_package_index(packages);
    return index;
}
}
// A package opened again for streaming, shared by the textures that read it at the time.
static std::shared_ptr<const Package> stream_package(const fs::path &path)
{
    static std::mutex mutex;
    static std::map<fs::path, std::weak_ptr<const Package>> open;
    std::lock_guard lock(mutex);
    std::erase_if(open, [](const auto &e) { return e.second.expired(); });
    auto &slot = open[path];
    auto package = slot.lock();
    if (!package)
        slot = package = std::make_shared<const Package>(open_rpak_mapped(path));
    return package;
}
class ModelMaterialLibrary::Impl
{
  public:
    ComPtr<ID3D11Device> device;
    std::span<const Package> packages;
    // Streaming re-reads run on workers: they hold this shared lock while reading packages; the library's
    // destructor takes it exclusively and marks the packages dead, so no worker reads freed package data.
    struct StreamLife
    {
        std::shared_mutex m;
        bool alive = true;
    };
    // Where a streamed texture reads its mips again: from the library's packages while they are open, afterwards from
    // its own package, opened again.
    class StreamSource
    {
        Located entry;
        fs::path path;
        std::uint64_t guid;
        std::shared_ptr<StreamLife> life;
        std::mutex mutex;
        std::shared_ptr<const std::vector<Package>> held; // the packages `entry` points into
        std::shared_ptr<const Package> reopened;
        static Bytes payload(const Package &package, const Asset &asset)
        {
            auto again = export_rpak_texture(package, asset);
            if (again.files.size() != 1)
                throw Error("stream re-read");
            return std::move(again.files.front().bytes);
        }

      public:
        StreamSource(Located from, std::shared_ptr<StreamLife> library)
            : entry(from), path(from.package->path), guid(from.asset->guid), life(std::move(library))
        {
        }
        void hold(std::shared_ptr<const std::vector<Package>> packages)
        {
            std::lock_guard lock(mutex);
            held = std::move(packages);
        }
        Bytes read()
        {
            {
                std::shared_lock lock(life->m);
                if (life->alive)
                    return payload(*entry.package, *entry.asset);
            }
            std::shared_ptr<const std::vector<Package>> open;
            std::shared_ptr<const Package> own;
            {
                std::lock_guard lock(mutex);
                open = held;
                if (!open)
                {
                    if (!reopened)
                        reopened = stream_package(path);
                    own = reopened;
                }
            }
            if (open)
                return payload(*entry.package, *entry.asset);
            for (const auto &asset : own->assets)
                if (asset.guid == guid && asset.type == "txtr")
                    return payload(*own, asset);
            throw Error("stream re-read: the texture left its package");
        }
    };
    std::shared_ptr<StreamLife> stream_life = std::make_shared<StreamLife>();
    ~Impl()
    {
        std::unique_lock lock(stream_life->m);
        stream_life->alive = false;
    }
    std::shared_ptr<const std::vector<Package>> owner; // of `packages`, when the library shares them
    std::shared_ptr<const PackageIndex> index;
    std::map<std::uint64_t, ModelMaterialBinding> bindings;
    std::map<std::uint64_t, GpuTexture> textures;
    std::map<std::uint32_t, ComPtr<ID3D11ShaderResourceView>> native_defaults;
    ID3D11ShaderResourceView *native_default(std::uint32_t rgba)
    {
        auto &v = native_defaults[rgba];
        if (!v)
            v = native_solid(device.Get(), rgba);
        return v.Get();
    }
    std::map<std::string, ModelMaterialBinding> vpk_bindings;
    std::map<std::string, GpuTexture> vpk_textures;
    std::map<std::string, std::vector<GpuTexture>>
        vpk_frames; // every authored VTF frame (frame 0 first) of multi-frame VTFs, by vpk_textures key
    std::mutex mutex;
    Located member(const std::string &name)
    {
        const auto found = index->members.find(name);
        if (found == index->members.end())
            throw Error("VPK material dependency not loaded: " + name);
        if (found->second.size() != 1)
            throw Error("VPK material dependency path is ambiguous: " + name);
        return found->second.front();
    }
    Bytes member_bytes(const std::string &name)
    {
        auto found = member(name);
        auto result = export_vpk(*found.package, *found.asset, false);
        if (result.files.size() != 1)
            throw Error("VPK material member did not export one file");
        return std::move(result.files.front().bytes);
    }
    std::pair<std::string, VmtNode> vmt(const std::string &name, std::set<std::string> &stack)
    {
        return resolve_vmt(name, stack, [this](const std::string &member) { return member_bytes(member); });
    }
    GpuTexture vpk_texture(const std::string &name, bool color, bool allow_native_lookup = true)
    {
        const auto key = name + (color ? "#srgb" : "#linear");
        if (auto cached = vpk_textures.find(key); cached != vpk_textures.end())
            return cached->second;
        if (allow_native_lookup && !index->members.contains(name))
        {
            auto nativeName = material_key(name);
            if (nativeName.ends_with(".vtf"))
                nativeName.resize(nativeName.size() - 4);
            auto id = string_to_guid("texture/" + nativeName + ".rpak");
            if (auto native = index->assets.find(id);
                native != index->assets.end() && native->second.size() == 1 && native->second.front().asset->type == "txtr")
                return texture(id);
        }
        auto bytes = member_bytes(name);
        auto image = VPKTexture::Decode(bytes);
        if (image.faces != 1 || image.depth != 1)
            throw Error("Model material VTF requires a single face and depth slice");
        /* Every authored frame is uploaded: AnimatedTexture proxies and $frame select among them at draw time. */
        auto upload_frame = [&](const VPKTexture::Image &image) {
            auto format = image.format;
            if (color)
            {
                if (format == DXGI_FORMAT_R8G8B8A8_UNORM)
                    format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
                else if (format == DXGI_FORMAT_BC1_UNORM)
                    format = DXGI_FORMAT_BC1_UNORM_SRGB;
                else if (format == DXGI_FORMAT_BC2_UNORM)
                    format = DXGI_FORMAT_BC2_UNORM_SRGB;
                else if (format == DXGI_FORMAT_BC3_UNORM)
                    format = DXGI_FORMAT_BC3_UNORM_SRGB;
            }
            Bytes dds(148 + image.pixels.size());
            auto put = [&](unsigned at, unsigned value) {
                for (unsigned n = 0; n < 4; ++n)
                    dds[at + n] = static_cast<std::uint8_t>(value >> (8 * n));
            };
            put(0, 0x20534444);
            put(4, 124);
            put(8, 0x1007);
            put(12, image.height);
            put(16, image.width);
            put(28, 1);
            put(76, 32);
            put(80, 4);
            put(84, 0x30315844);
            put(108, 0x1000);
            put(128, format);
            put(132, 3);
            put(140, 1);
            std::copy(image.pixels.begin(), image.pixels.end(), dds.begin() + 148);
            return upload_dds(device.Get(), dds);
        };
        auto value = upload_frame(image);
        if (image.frames > 1)
        {
            std::vector<GpuTexture> frames;
            frames.reserve(image.frames);
            frames.push_back(value);
            for (std::uint32_t f = 1; f < image.frames; ++f)
                frames.push_back(upload_frame(VPKTexture::Decode(bytes, 0, f)));
            vpk_frames[key] = std::move(frames);
        }
        vpk_textures.emplace(key, value);
        return value;
    }
    std::vector<GpuTexture> vpk_texture_frames(const std::string &name, bool color)
    {
        if (auto found = vpk_frames.find(name + (color ? "#srgb" : "#linear")); found != vpk_frames.end())
            return found->second;
        return {};
    }
    // VTF frame count of a texture this library already loaded (either colour space), 0 when it was not loaded.
    std::size_t vpk_frame_count(const std::string &name) const
    {
        for (const char *space : {"#srgb", "#linear"})
            if (auto found = vpk_frames.find(name + space); found != vpk_frames.end())
                return found->second.size();
        return 0;
    }
    // No fixed upload budget: the caches hold at most the textures of this library's immutable package set, callers
    // release them with trim(), and WDDM residency pages VRAM. (A former 512 MiB budget cleared the caches while
    // callers still held the bindings, so it re-decoded and duplicated live textures instead of freeing memory.)
    unsigned max_dimension = 0;
    bool trust_duplicates = false;
    // The package of `id` that `home` (the requesting asset's package) holds, else null.
    const Package *holding(const Package *home, std::uint64_t id) const
    {
        if (home)
            if (const auto found = index->assets.find(id); found != index->assets.end())
                for (const auto &item : found->second)
                    if (item.package == home)
                        return home;
        return nullptr;
    }
    // A derived package names the packages its materials' shaders come from.
    const Package *origin(const Package *home, std::uint64_t id) const
    {
        if (home)
            for (const auto &[guid, storage] : home->dependency_origins)
                if (guid == id)
                    if (const auto owner = storage.lock())
                        if (const auto found = index->assets.find(id); found != index->assets.end())
                            for (const auto &item : found->second)
                                if (item.package->storage == owner)
                                    return item.package;
        return home;
    }
    // A dependency resolves from its requester's own package first, as the game pairs them: every RPAK ships its
    // own copy of the shader sets, shaders and pass materials its materials use, and copies of one GUID differ
    // between packages (the same named PS input compiled to another register, e.g. opacityMultiplyTexture at t1 in
    // one map's PS and at t7 in another's, each matching its own materials' texture slots). Only without a copy
    // in that package does the package-independent rule below apply.
    Located find(std::uint64_t id, const char *type, const Package *home = nullptr)
    {
        const auto found = index->assets.find(id);
        if (found == index->assets.end())
            throw Error(std::string("Model material dependency not loaded: ") + type + " 0x" + hex64(id));
        if (home)
            for (const auto &item : found->second)
                if (item.package == home && item.asset->type == type)
                    return item;
        if (trust_duplicates && found->second.size() > 1)
        {
            for (const auto &item : found->second)
                if (item.asset->type == type)
                    return item;
        }
        if (found->second.size() != 1)
        {
            const auto canonical = found->second.front();
            for (std::size_t i = 1; i < found->second.size(); ++i)
            {
                const auto other = found->second[i];
                bool same = false;
                if (other.asset->type == type && canonical.asset->type == type)
                {
                    if (std::string_view(type) == "txtr" || std::string_view(type) == "shdr")
                    {
                        auto left = std::string_view(type) == "txtr"
                                        ? export_rpak_texture(*canonical.package, *canonical.asset)
                                        : export_shader(*canonical.package, *canonical.asset);
                        auto right = std::string_view(type) == "txtr"
                                         ? export_rpak_texture(*other.package, *other.asset)
                                         : export_shader(*other.package, *other.asset);
                        same = left.files.size() == right.files.size();
                        for (std::size_t f = 0; same && f < left.files.size(); ++f)
                            same = left.files[f].bytes == right.files[f].bytes;
                    }
                    else if (std::string_view(type) == "shds")
                        same = shader_preview_json(*canonical.package, *canonical.asset) ==
                               shader_preview_json(*other.package, *other.asset);
                    else if (std::string_view(type) == "matl")
                    {
                        auto left = material_preview_info(packages, *canonical.package, *canonical.asset),
                             right = material_preview_info(packages, *other.package, *other.asset);
                        same = left.shader_family == right.shader_family && left.shader_set == right.shader_set &&
                               left.textures == right.textures && left.uber == right.uber &&
                               left.samplers == right.samplers && left.glue_flags == right.glue_flags &&
                               left.glue_flags2 == right.glue_flags2 &&
                               left.animation_frames == right.animation_frames &&
                               left.texture_animation == right.texture_animation &&
                               left.render_states.size() == right.render_states.size();
                        for (std::size_t f = 0; same && f < left.render_states.size(); ++f)
                        {
                            auto &a = left.render_states[f];
                            auto &b = right.render_states[f];
                            same = a.blend_states == b.blend_states && a.targets == b.targets &&
                                   a.blend_mask == b.blend_mask && a.depth_stencil_flags == b.depth_stencil_flags &&
                                   a.rasterizer_flags == b.rasterizer_flags && a.reserved == b.reserved;
                        }
                    }
                }
                if (!same)
                    throw Error(std::string("Model material dependency GUID has conflicting copies: ") + type + " " +
                                hex64(id));
            }
        }
        const auto item = found->second.front();
        if (item.asset->type != type)
            throw Error("Model material dependency has unexpected asset type");
        return item;
    }
    std::shared_ptr<SharedTextures> shared;
    std::unique_ptr<TextureStore> local;
    TextureStore &store()
    {
        if (shared)
            return *shared;
        if (!local)
            local = std::make_unique<TextureStore>();
        return *local;
    }
    std::shared_future<DisplacementView> displacement_view(std::uint64_t id)
    {
        auto entry = find(id, "txtr");
        auto &cache = store();
        if (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
            throw Error("Displacement upload requires a thread-safe device");
        return cache.uploads.request(id, [id, entry, life = stream_life, gpu = device, &cache] {
            auto upload = [&] {
                std::shared_lock guard(life->m);
                if (!life->alive)
                    throw Error("Displacement package released");
                auto data = export_rpak_texture(*entry.package, *entry.asset);
                if (data.files.size() != 1)
                    throw Error("Expected one displacement DDS");
                const auto &dds = data.files.front().bytes;
                View header{dds};
                if (header.u32(132) != 3 || (header.u32(136) & 4) || header.u32(140) != 1)
                    throw Error("Expected singleton Texture2D displacement");
                return upload_dds(gpu.Get(), dds, false, false, 0);
            };
            // A VS-first miss goes straight from the original DDS to one full allocation.
            // A PS-first hit may have dropped leading mips even with streaming disabled.
            auto cached = cache.textures.get(id, [&] { return CachedTexture{upload()}; });
            if (cached.gpu.cube || cached.gpu.volume || cached.gpu.slices != 1)
                throw Error("Expected singleton Texture2D displacement");
            auto view = cached.capped ? upload().view : tex_stream::pin_full_view(cached.gpu);
            if (!view)
                throw Error("Missing displacement SRV");
            return view;
        });
    }
    GpuTexture default_texture(std::uint32_t rgba)
    {
        GpuTexture t;
        t.view = native_default(rgba);
        t.width = t.height = 4;
        t.slices = 1;
        t.format = DXGI_FORMAT_R8G8B8A8_UNORM;
        return t;
    }
    // Keyed by shader set and the requesting material's package when that package holds its own copy of the set or
    // of one of its stages (see find): the set and its stages then resolve from that package first, then from the
    // set's package. Requesters without own copies share the package-independent entry.
    using ShaderKey = std::pair<std::uint64_t, const Package *>;
    std::map<ShaderKey, std::shared_ptr<const PixelShaderEntry>> pixel_shaders;
    std::shared_ptr<const PixelShaderEntry> pixel_shader(std::uint64_t shader_set, const Package *home = nullptr)
    {
        home = origin(home, shader_set);
        const Package *owner = holding(home, shader_set);
        if (home && !owner)
            try
            {
                const auto set = find(shader_set, "shds");
                if (holding(home, shaderset_pixel(set)) || holding(home, shaderset_pixel(set, "\"vertexShader\":")))
                    owner = home;
            }
            catch (const std::exception &)
            { // an unresolvable set or stage is reported by the build below
            }
        const ShaderKey key{shader_set, owner};
        if (auto found = pixel_shaders.find(key); found != pixel_shaders.end())
            return found->second;
        auto build = [&] {
            auto e = std::make_shared<PixelShaderEntry>();
            try
            {
                const auto shaders = find(shader_set, "shds", owner);
                const auto stage = [&](std::uint64_t id) {
                    return find(id, "shdr", holding(owner, id) ? owner : shaders.package);
                };
                e->code = pixel_code(stage(shaderset_pixel(shaders)));
                check(D3DReflect(e->code.data(), e->code.size(), __uuidof(ID3D11ShaderReflection),
                                 reinterpret_cast<void **>(e->reflection.GetAddressOf())),
                      "Model pixel shader reflection failed");
                check(e->reflection->GetDesc(&e->desc), "Model shader descriptor reflection failed");
                { // Where the game PS applies c_uv1 (CBufUberStatic offset 0, translate at [1].xy): to the vertex
                  // UV (v0) or to world position.
                    D3D11_SHADER_INPUT_BIND_DESC uber{};
                    ComPtr<ID3DBlob> text;
                    if (SUCCEEDED(D3DDisassemble(e->code.data(), e->code.size(), 0, nullptr, &text)))
                    {
                        const std::string_view s(static_cast<const char *>(text->GetBufferPointer()),
                                                 text->GetBufferSize());
                        e->discards = s.find("discard_") != std::string_view::npos;
                        if (SUCCEEDED(e->reflection->GetResourceBindingDescByName("CBufUberStatic", &uber)))
                        {
                            const std::string needle = "cb" + std::to_string(uber.BindPoint) + "[1].xy";
                            for (std::size_t at = s.find(needle); at != std::string_view::npos;
                                 at = s.find(needle, at + 1))
                            {
                                const auto begin = s.rfind('\n', at), end = s.find('\n', at);
                                const auto line = s.substr(begin == std::string_view::npos ? 0 : begin + 1,
                                                           (end == std::string_view::npos ? s.size() : end) -
                                                               (begin == std::string_view::npos ? 0 : begin + 1));
                                if (line.find("add ") != std::string_view::npos &&
                                    line.find(" v0.xy") != std::string_view::npos)
                                {
                                    e->uv1_on_mesh = true;
                                    break;
                                }
                            }
                        }
                        // Scrolling c_uv1: an instruction reading both c_uv1Translate and c_gameTime (per-camera
                        // time), as in "mad r0.x, cb0[1].x, cb2[0].x, r0.x". Registers come from reflection.
                        const auto reg = [&](const char *buffer, const char *variable) -> std::string {
                            D3D11_SHADER_INPUT_BIND_DESC bind{};
                            D3D11_SHADER_VARIABLE_DESC vd{};
                            auto *cb = e->reflection->GetConstantBufferByName(buffer);
                            if (FAILED(e->reflection->GetResourceBindingDescByName(buffer, &bind)) || !cb ||
                                FAILED(cb->GetVariableByName(variable)->GetDesc(&vd)))
                                return {};
                            return "cb" + std::to_string(bind.BindPoint) + "[" + std::to_string(vd.StartOffset / 16) +
                                   "]." + "xyzw"[(vd.StartOffset % 16) / 4];
                        };
                        const auto translate = reg("CBufUberStatic", "c_uv1Translate"),
                                   game_time = reg("CBufCommonPerCamera", "c_gameTime");
                        if (!translate.empty() && !game_time.empty())
                            for (std::size_t at = s.find(game_time); at != std::string_view::npos && !e->uv1_scrolls;
                                 at = s.find(game_time, at + 1))
                            {
                                const auto begin = s.rfind('\n', at), end = s.find('\n', at);
                                const auto from = begin == std::string_view::npos ? 0 : begin + 1;
                                const auto line =
                                    s.substr(from, (end == std::string_view::npos ? s.size() : end) - from);
                                // same register, either component of the float2 (its first or second swizzle)
                                const auto base = translate.substr(0, translate.size() - 1); // "cbN[r]."
                                const char first = translate.back();
                                const char second = first == 'x' ? 'y' : first == 'y' ? 'z' : 'w';
                                for (std::size_t t = line.find(base); t != std::string_view::npos;
                                     t = line.find(base, t + 1))
                                    if (t + base.size() < line.size() &&
                                        (line[t + base.size()] == first || line[t + base.size()] == second))
                                    {
                                        e->uv1_scrolls = true;
                                        break;
                                    }
                            }
                    }
                }
                if (const char *off = rsr::env_setting("RSR_NATIVE_SHADERS"); !off || std::string_view(off) != "0")
                {
                    if (FAILED(device->CreatePixelShader(e->code.data(), e->code.size(), nullptr, &e->ps)))
                        e->ps_error = "Native pixel shader creation failed";
                }
                else
                    e->ps_error = "Native shaders disabled";
                if (e->ps)
                {
                    D3D11_SHADER_INPUT_BIND_DESC inst{};
                    if (SUCCEEDED(e->reflection->GetResourceBindingDescByName("CBufModelInstance", &inst)) &&
                        inst.Type == D3D_SIT_CBUFFER)
                    {
                        auto adapt = [&] {
                            auto v = std::make_shared<IndexedVariant>();
                            if (make_indexed_pixel_shader(e->code, inst.BindPoint, v->shader, v->error) &&
                                FAILED(device->CreatePixelShader(v->shader.code.data(), v->shader.code.size(), nullptr,
                                                                 &v->ps)))
                            {
                                v->ps.Reset();
                                v->error = "indexed variant creation failed";
                            }
                            return std::shared_ptr<const IndexedVariant>(std::move(v));
                        };
                        IndexedKey key{0, 0, 0, 0, inst.BindPoint, 2};
                        // Reflection and CreatePixelShader already accepted this DXBC container.
                        std::memcpy(key.data(), e->code.data() + 4, 16);
                        auto variant = shared ? shared->variants.get(key, adapt) : adapt();
                        e->indexed_ps = variant->ps;
                        e->indexed_error = variant->error;
                        e->indexed.record_register = variant->shader.record_register;
                        e->indexed.record_vectors = variant->shader.record_vectors;
                        e->indexed.moved_inputs = variant->shader.moved_inputs;
                    }
                    else
                        e->indexed_error = "no CBufModelInstance";
                    if (const char *log = rsr::env_setting("RSR_INDEXED_PS_LOG"))
                        std::fprintf(stderr, "[indexed-ps] %016llx %s\n", static_cast<unsigned long long>(shader_set),
                                     e->indexed_ps ? ("reg " + std::to_string(e->indexed.record_register) +
                                                      " vectors " + std::to_string(e->indexed.record_vectors) +
                                                      " moved " + std::to_string(e->indexed.moved_inputs.size()))
                                                         .c_str()
                                                   : e->indexed_error.c_str());
                }
                const auto &sv = shaders.package->view();
                const auto sh = shaders.asset->header.offset;
                e->ps_texture_count = sv.u16(sh + 0x18);
                e->total_texture_count = sv.u16(sh + 0x1A);
                try
                {
                    e->vcode = pixel_code(stage(shaderset_pixel(shaders, "\"vertexShader\":")), 1);
                }
                catch (const std::exception &x)
                {
                    e->vertex_error = x.what();
                }
            }
            catch (const std::exception &x)
            {
                e->error = x.what();
                e->reflection.Reset();
                e->ps.Reset();
            }
            return std::shared_ptr<const PixelShaderEntry>(std::move(e));
        };
        auto value = shared ? shared->shaders.get(key, build) : build();
        pixel_shaders.emplace(key, value);
        return value;
    }
    GpuTexture texture(std::uint64_t guid)
    {
        if (const auto found = textures.find(guid); found != textures.end())
            return found->second;
        auto value = store().textures.get(guid, [&] { return texture_uncached(guid); }).gpu;
        textures.emplace(guid, value);
        return value;
    }
    CachedTexture texture_uncached(std::uint64_t guid)
    {
        const auto entry = find(guid, "txtr");
        auto result = export_rpak_texture(*entry.package, *entry.asset);
        if (result.files.size() != 1)
            throw Error("Model material texture did not produce one DDS");
        const auto &dds = result.files.front().bytes;
        if (View{dds}.u32(140) != 1)
            throw Error("Model material requires an authored singleton texture; array-layer selection is unverified");
        if (const char *dir = rsr::env_setting("RSR_TEXTURE_DUMP"))
        {
            static std::atomic<unsigned> serial{0};
            std::string file = std::string(dir) + "/tex_" + std::to_string(serial++) + "_" +
                               std::to_string(View{dds}.u32(16)) + ".dds";
            if (FILE *f = std::fopen(file.c_str(), "wb"))
            {
                std::fwrite(dds.data(), 1, dds.size(), f);
                std::fclose(f);
            }
        }
        auto source = std::make_shared<StreamSource>(entry, stream_life);
        auto value = tex_stream::make_streamed(device.Get(), dds, max_dimension, [source] { return source->read(); });
        if (owner && value.stream && !tex_stream::holds_every_mip(value))
            source->hold(owner);
        if (rsr::env_setting("RSR_MATERIAL_REFLECT"))
            std::fprintf(stderr, "[material-upload] %ux%u mips %u fmt %u -> %ux%u\n", View{dds}.u32(16),
                         View{dds}.u32(12), View{dds}.u32(28), dds.size() >= 132 ? View{dds}.u32(128) : 0u,
                         unsigned(value.width), unsigned(value.height));
        return {value, value.width != View{dds}.u32(16) || value.height != View{dds}.u32(12)};
    }
};
void ModelMaterialLibrary::trim()
{
    std::lock_guard lock(impl_->mutex);
    impl_->bindings.clear();
    impl_->textures.clear();
    impl_->local.reset();
    impl_->vpk_bindings.clear();
    impl_->vpk_textures.clear();
    impl_->vpk_frames.clear(); // multi-frame VTF uploads, held alongside vpk_textures
}
void ModelMaterialLibrary::set_preview_profile(unsigned max_texture_dimension, bool trust_duplicate_guids,
                                               std::shared_ptr<void> textures)
{
    impl_->max_dimension = max_texture_dimension;
    impl_->trust_duplicates = trust_duplicate_guids;
    impl_->shared = trust_duplicate_guids && textures ? std::static_pointer_cast<SharedTextures>(std::move(textures))
                    : trust_duplicate_guids
                        ? shared_textures(impl_->packages.data(), impl_->device.Get(), max_texture_dimension)
                        : nullptr;
}
std::shared_ptr<void> ModelMaterialLibrary::take_textures()
{
    std::lock_guard lock(impl_->mutex);
    auto textures = std::move(impl_->shared);
    if (!textures)
        return {};
    {
        // Other packages can come to lie at the address these were registered under.
        auto &registry = shared_texture_registry();
        std::lock_guard guard(registry.mutex);
        std::erase_if(registry.entries, [&](const auto &e) { return e.second.lock() == textures; });
    }
    std::lock_guard guard(textures->shaders.mutex);
    textures->shaders.done.clear(); // keyed by package address
    return textures;
}
ModelMaterialLibrary::ModelMaterialLibrary(std::shared_ptr<const std::vector<Package>> packages, ID3D11Device *device)
    : ModelMaterialLibrary(std::span<const Package>(*packages), device)
{
    impl_->owner = std::move(packages);
}
ModelMaterialLibrary::ModelMaterialLibrary(std::span<const Package> packages, ID3D11Device *device)
    : impl_(std::make_shared<Impl>())
{
    if (!device)
        throw Error("Model material library requires a device");
    impl_->device = device;
    impl_->packages = packages;
    impl_->index = package_index(packages);
}
ModelMaterialBinding ModelMaterialLibrary::resolve(std::uint64_t guid)
{
    std::lock_guard lock(impl_->mutex);
    return resolve_locked(guid);
}
ModelMaterialBinding ModelMaterialLibrary::resolve_locked(std::uint64_t guid)
{
    if (const auto found = impl_->bindings.find(guid); found != impl_->bindings.end())
        return found->second;
    ModelMaterialBinding out;
    out.guid = guid;
    try
    {
        const auto found = impl_->find(guid, "matl");
        const auto &p = *found.package;
        const auto &a = *found.asset;
        const auto material = material_preview_info(impl_->packages, p, a);
        out.name = material.name;
        out.shader_family = material.shader_family;
        out.takes_camo = material_takes_camo(material.glue_flags);
        out.warnings = material.warnings;
        out.mapping_size = {material.width, material.height};
        // Every shader family resolves (particle and other non-model families included): the native PS runs when its
        // stages bind, otherwise callers draw the material's own textures. Texture animation is shown as its stored
        // texture data.
        if (material.animation_frames > 1 || material.texture_animation)
            out.warnings.push_back("Texture animation is shown as its stored texture, not animated.");
        // Missing dependencies degrade per dependency: no render state -> opaque; no SHDS/SHDR -> editor shader with
        // the authored slot order; an unloaded texture -> a neutral default for its role.
        const bool have_states = !material.render_states.empty();
        if (!have_states)
        {
            note_substitution(guid, "render state of matl",
                              "native render state unavailable (linked snapshot package not loaded)");
            out.warnings.push_back("Model material native render state is unavailable; opaque blending assumed.");
        }
        const auto shader = impl_->pixel_shader(material.shader_set, &p);
        const bool editor_only = !shader->error.empty();
        const bool depth_only = editor_only && shader->error == kEmptyPixelPermutation;
        out.depth_only = depth_only;
        out.shadow_only = depth_only;
        if (editor_only)
        {
            note_substitution(material.shader_set, "pixel shader of shds", shader->error);
            out.warnings.push_back("Pixel shader unavailable (" + shader->error +
                                   "); editor shader with authored texture slot order used.");
        }
        // Alpha test in the depth prepass: the engine cuts the surface with the $depthPrepassMaterial (its PS
        // discards) and draws colour at equal depth, so a colour PS without a discard still shows only the covered
        // texels (sky and vista cards, cut-depth world materials). That prepass material owns the coverage and its
        // alpha reference.
        bool prepass_cut = false;
        float prepass_cutoff = -1.f;
        if (!editor_only && !shader->discards)
            if (const auto pass = material.pass_materials[unsigned(MaterialPass::depth_prepass)]; pass && pass != guid)
                try
                {
                    const auto located = impl_->find(pass, "matl", &p);
                    const auto prepass = material_preview_info(impl_->packages, *located.package, *located.asset);
                    const auto cut = impl_->pixel_shader(prepass.shader_set, located.package);
                    if (cut->error.empty() && cut->discards && cut->reflection)
                    {
                        prepass_cut = true;
                        Parameters reflected;
                        const auto bytes = std::span<const std::uint8_t>(prepass.uber);
                        for (unsigned i = 0; i < cut->desc.ConstantBuffers; ++i)
                        {
                            auto *cb = cut->reflection->GetConstantBufferByIndex(i);
                            D3D11_SHADER_BUFFER_DESC bd{};
                            if (FAILED(cb->GetDesc(&bd)) || !material_constant_buffer(lower(bd.Name ? bd.Name : "")))
                                continue;
                            for (unsigned j = 0; j < bd.Variables; ++j)
                            {
                                auto *variable = cb->GetVariableByIndex(j);
                                D3D11_SHADER_VARIABLE_DESC vd{};
                                if (SUCCEEDED(variable->GetDesc(&vd)) && (vd.uFlags & D3D_SVF_USED))
                                    parameters(variable->GetType(), vd.StartOffset, vd.Name ? vd.Name : "", bytes,
                                               reflected);
                            }
                        }
                        prepass_cutoff = reflected.options[1];
                        // The cut draw itself: its own game PS, textures and constants (a discarding PS never owns a
                        // prepass of its own, so this cannot recurse).
                        if (auto cut_binding = resolve_locked(pass); cut_binding)
                            out.prepass = std::make_shared<const ModelMaterialBinding>(std::move(cut_binding));
                    }
                }
                catch (const std::exception &e)
                {
                    out.warnings.push_back(std::string("Depth prepass material unavailable: ") + e.what());
                }
        const auto &code = shader->code;
        if (const char *dir = rsr::env_setting("RSR_MATERIAL_DISASM"); dir && !editor_only)
        {
            ComPtr<ID3DBlob> text;
            if (SUCCEEDED(D3DDisassemble(code.data(), code.size(), 0, nullptr, &text)))
            {
                std::string file = std::string(dir) + "/" + std::to_string(guid) + ".asm";
                if (FILE *f = std::fopen(file.c_str(), "wb"))
                {
                    std::fwrite(text->GetBufferPointer(), 1, text->GetBufferSize(), f);
                    std::fclose(f);
                }
            }
            if (!shader->vcode.empty())
            {
                ComPtr<ID3DBlob> vtext;
                if (SUCCEEDED(D3DDisassemble(shader->vcode.data(), shader->vcode.size(), 0, nullptr, &vtext)))
                {
                    std::string file = std::string(dir) + "/" + std::to_string(guid) + ".vs.asm";
                    if (FILE *f = std::fopen(file.c_str(), "wb"))
                    {
                        std::fwrite(vtext->GetBufferPointer(), 1, vtext->GetBufferSize(), f);
                        std::fclose(f);
                    }
                }
            }
            else
                std::fprintf(stderr, "[material-vs] %s\n", shader->vertex_error.c_str());
        }
        ID3D11ShaderReflection *reflection = shader->reflection.Get();
        const D3D11_SHADER_DESC &sd = shader->desc;
        // The material slot list spans the PS and VS stages, so its length is not bounded by one stage's 128 SRV
        // slots; every reflected bind point is checked against it before indexing.
        const auto count = material.textures.size();
        auto value = std::make_shared<ModelMaterialBinding::Impl>();
        value->material_textures = material.textures;
        Parameters params;
        unsigned flags = 0;
        std::string reflectedTextures;
        std::set<int> roles;
        const char *off = rsr::env_setting("RSR_NATIVE_SHADERS");
        const bool native_enabled = !editor_only && (!off || std::string_view(off) != "0");
        NativeDisplacement disp{};
        std::array<std::shared_future<DisplacementView>, 3> pending;
        std::string why, discovery_error;
        bool displaced = false;
        // Overlap VS dependencies with PS reflection, texture setup and buffer creation.
        if (native_enabled)
            try
            {
                if (shader->vcode.empty())
                    throw Error(shader->vertex_error.empty() ? "vertex shader unavailable" : shader->vertex_error);
                std::array<int, 3> slots{};
                displaced = cached_native_displacement(shader->vcode, disp, slots, why);
                if (displaced)
                {
                    auto first = shader->ps_texture_count;
                    if (shader->total_texture_count != count || first > count)
                    {
                        const auto span = std::size_t(*std::max_element(slots.begin(), slots.end()) + 1);
                        first = count >= span ? count - span : count;
                    }
                    for (unsigned k = 0; k <= disp.distortion_maps; ++k)
                    {
                        if (slots[k] < 0 || std::size_t(slots[k]) >= count - first ||
                            !material.textures[first + slots[k]])
                            throw Error("Missing displacement VS texture at t" + std::to_string(slots[k]));
                        pending[k] = impl_->displacement_view(material.textures[first + slots[k]]);
                    }
                }
            }
            catch (const std::exception &e)
            {
                discovery_error = e.what();
            }
        static constexpr const char *role_names[9]{"albedo txtr",  "normal txtr",     "emissive txtr", "gloss txtr",
                                                   "albedo2 txtr", "layerblend txtr", "detail txtr", "spec txtr",
                                                   "opacity txtr"};
        auto load = [&](std::uint64_t id, int role) -> std::optional<GpuTexture> {
            try
            {
                return impl_->texture(id);
            }
            catch (const std::exception &e)
            {
                note_substitution(id, role_names[role], e.what());
                out.warnings.push_back(std::string("Missing ") + role_names[role] + " 0x" + hex64(id) +
                                       " replaced by a neutral default: " + e.what());
                return std::nullopt;
            }
        };
        if (editor_only)
        {
            // Without the PS there are no reflected semantics. Apex material slots author albedo at 0 and normal at 1;
            // accept them only when their formats agree with that role.
            const auto two_channel = [](DXGI_FORMAT f) {
                return f == DXGI_FORMAT_BC5_UNORM || f == DXGI_FORMAT_BC5_SNORM || f == DXGI_FORMAT_BC4_UNORM ||
                       f == DXGI_FORMAT_BC4_SNORM || f == DXGI_FORMAT_R8G8_UNORM;
            };
            if (count && material.textures[0])
                if (auto t = load(material.textures[0], 0); t && !two_channel(t->format))
                {
                    value->textures[0] = *t;
                    out.texture_guids[0] = material.textures[0];
                }
            if (count > 1 && material.textures[1])
                if (auto t = load(material.textures[1], 1);
                    t && (t->format == DXGI_FORMAT_BC5_UNORM || t->format == DXGI_FORMAT_BC5_SNORM))
                {
                    value->textures[1] = *t;
                    out.texture_guids[1] = material.textures[1];
                    if (t->format == DXGI_FORMAT_BC5_SNORM)
                        params.options[2] = 1;
                    flags |= 2;
                }
            if (!value->textures[0].has_view())
                value->textures[0] = impl_->default_texture(0xff808080u);
            flags |= 1;
        }
        else
        {
            for (unsigned i = 0; i < sd.BoundResources; ++i)
            {
                D3D11_SHADER_INPUT_BIND_DESC desc{};
                check(reflection->GetResourceBindingDesc(i, &desc), "Model shader resource reflection failed");
                if (desc.Type != D3D_SIT_TEXTURE)
                    continue;
                reflectedTextures += (desc.Name ? desc.Name : "?") + std::string(" ");
                if (rsr::env_setting("RSR_MATERIAL_REFLECT"))
                    std::fprintf(stderr, "[material-texture] %s bind=%u\n", desc.Name ? desc.Name : "?",
                                 desc.BindPoint);
                const auto role = texture_role(desc.Name ? desc.Name : "");
                if (role < 0)
                    continue;
                if (!roles.insert(role).second)
                    throw Error("Model material has multiple textures with the same viewer role");
                if (desc.BindCount != 1 || desc.Dimension != D3D_SRV_DIMENSION_TEXTURE2D || desc.BindPoint >= count)
                { /* not an authored 2D material slot: engine-bound resource (as in the native path), no viewer role */
                    roles.erase(role);
                    continue;
                }
                const auto id = material.textures[desc.BindPoint];
                if (!id)
                {
                    if (role == 0)
                        throw Error("Model albedo texture handle is zero");
                    continue;
                }
                auto loaded = load(id, role);
                if (!loaded)
                { /* mid-grey albedo; other roles stay off (flat normal, default gloss, no emission/layer/detail) */
                    if (role == 0)
                    {
                        value->textures[0] = impl_->default_texture(0xff808080u);
                        flags |= 1;
                    }
                    continue;
                }
                value->textures[role] = *loaded;
                if (role < 4)
                    out.texture_guids[role] = id;
                if (role == 1)
                {
                    const auto format = value->textures[role].format;
                    if (format == DXGI_FORMAT_BC5_SNORM)
                        params.options[2] = 1;
                    else if (format != DXGI_FORMAT_BC5_UNORM && format != DXGI_FORMAT_R8G8_UNORM &&
                             format != DXGI_FORMAT_BC1_UNORM && format != DXGI_FORMAT_BC3_UNORM &&
                             format != DXGI_FORMAT_BC7_UNORM)
                    { /* Respawn BC1/BC3/BC7 normals keep tangent XY in RG (Z reconstructed), as BC5_UNORM. */
                        out.warnings.push_back("Normal texture encoding is outside the verified BC5/RG8 viewer "
                                               "profile; normal contribution omitted.");
                        continue;
                    }
                }
                // Roles 4-6 have presence in layer1[3]/detail_xf1[3]; bits 16/32/64 mean unlit/selfillum.
                if (role < 4)
                    flags |= 1u << role;
                if (role == 7)
                    flags |= 4096u; // specular colour (F0) at t27
                if (role == 8)
                    flags |= 8192u; // opacity multiply at t29 (map layers t30-t32): coverage = albedo.a * r
            }
            if (const auto *family = material_shader_family(material.shader_family);
                family && family->vertex_modulation)
                for (unsigned i = 0; i < sd.InputParameters; ++i)
                {
                    D3D11_SIGNATURE_PARAMETER_DESC input{};
                    check(reflection->GetInputParameterDesc(i, &input), "Model modulation reflection failed");
                    if (lower(input.SemanticName ? input.SemanticName : "") == "texcoord" &&
                        input.SemanticIndex == kMaterialVertexColorSemanticIndex)
                    {
                        if (input.ReadWriteMask & 8)
                            flags |= 256;
                        if (input.ReadWriteMask & 7)
                            flags |= 512;
                    }
                }
            if (!(flags & 1))
            { // No authored albedo slot (e.g. engine-bound or unauthored material): mid-grey albedo, the same as an
              // unloadable one.
                if (!value->textures[0].has_view())
                    value->textures[0] = impl_->default_texture(0xff808080u);
                flags |= 1;
            }
            const auto bytes = std::span<const std::uint8_t>(material.uber);
            for (unsigned i = 0; i < sd.ConstantBuffers; ++i)
            {
                auto *cb = reflection->GetConstantBufferByIndex(i);
                D3D11_SHADER_BUFFER_DESC bd{};
                check(cb->GetDesc(&bd), "Model constant buffer reflection failed");
                const auto name = lower(bd.Name ? bd.Name : "");
                // A reflected buffer larger than the authored Uber (shared shader, shorter material) binds only the
                // overlapping variables; parameters() skips the rest.
                if (!material_constant_buffer(name))
                    continue;
                if (rsr::env_setting("RSR_MATERIAL_REFLECT"))
                    std::fprintf(stderr, "[material-params-of] %016llx\n", static_cast<unsigned long long>(guid));
                for (unsigned j = 0; j < bd.Variables; ++j)
                {
                    auto *variable = cb->GetVariableByIndex(j);
                    D3D11_SHADER_VARIABLE_DESC vd{};
                    check(variable->GetDesc(&vd), "Model variable reflection failed");
                    if (vd.uFlags & D3D_SVF_USED)
                        parameters(variable->GetType(), vd.StartOffset, vd.Name ? vd.Name : "", bytes, params);
                }
            }
        }
        flags |= unsigned(params.options[0]);
        const std::uint32_t preview_blend =
            have_states ? std::uint32_t(material.render_states.front().blend_states[0]) : 0u;
        if (((preview_blend >> 1) & 1) && D3D11_BLEND(((preview_blend >> 2) & 31) + 1) == D3D11_BLEND_ONE)
            flags |= 128;
        const auto *family = material_shader_family(material.shader_family);
        if (family && family->unlit)
            flags |= 16;
        if (value->textures[4].has_view())
            params.layer1[3] = 1;
        const bool uv2 =
            params.detail_row0[0] * params.detail_row0[0] + params.detail_row0[1] * params.detail_row0[1] > 0;
        const bool world_family = family && family->world_space;
        const bool uv1_on_mesh = shader->uv1_on_mesh;
        if (value->textures[6].has_view())
        { // Detail placement per game shaders: wld = c_uv1 over world (x,-y); world-scale uv1 = same coords as albedo;
          // else raw mesh UV.
            const float s = std::abs(params.uv_row0[0]) + std::abs(params.uv_row0[1]);
            if (world_family && s > 0)
            {
                for (int k = 0; k < 3; ++k)
                {
                    params.detail_xf0[k] = params.uv_row0[k];
                    params.detail_xf1[k] = params.uv_row1[k];
                }
                params.detail_xf1[3] = uv1_on_mesh ? 4.f : 3.f;
            }
            else
                params.detail_xf1[3] = (s > 0 && s < 1.f / 64) ? 2.f : 1.f;
        }
        if (!world_family && shader->uv1_scrolls)
            flags |= 16384u; // c_uv1Translate is a velocity: the viewport adds translate * time (Camera preview.w)
        if (world_family)
        { /* wld albedo samples the raw vertex UV (the VS passes it through) */
            const float r0[4]{1, 0, 0, 0}, r1[4]{0, 1, 0, 0};
            std::copy_n(r0, 4, params.uv_row0);
            std::copy_n(r1, 4, params.uv_row1);
        }
        if (value->textures[4].has_view() && uv2)
            params.detail_row0[3] = 1;
        { // Opaque model materials (foliage cards) keep coverage in albedo alpha without an alpha-test constant:
          // cut at 50%.
            const auto f = value->textures[0].format;
            const bool alpha_format = value->textures[8].has_view() || // separate opacity slot
                                      f == DXGI_FORMAT_BC2_UNORM || f == DXGI_FORMAT_BC2_UNORM_SRGB ||
                                      f == DXGI_FORMAT_BC3_UNORM || f == DXGI_FORMAT_BC3_UNORM_SRGB ||
                                      f == DXGI_FORMAT_BC7_UNORM || f == DXGI_FORMAT_BC7_UNORM_SRGB ||
                                      f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                                      f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
            // The game shaders decide alpha testing: a discard in the colour PS or in the depth prepass PS (see
            // prepass_cut); with neither it never clips, whatever the albedo alpha or an alpha reference constant
            // hold. Only without game bytecode is an alpha albedo treated as a cutout.
            if (prepass_cut)
                params.options[1] = prepass_cutoff >= 0 ? prepass_cutoff : alpha_format ? .5f : -1.f;
            else if (!editor_only && !shader->discards)
                params.options[1] = -1.f;
            else if (params.options[1] < 0 && alpha_format && !((preview_blend >> 1) & 1) && !world_family)
                params.options[1] = .5f;
        }
        params.options[0] = float(flags);
        out.alpha_tested = (flags & 1u) && params.options[1] >= 0;
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = sizeof(params);
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA data{&params, 0, 0};
        check(impl_->device->CreateBuffer(&bd, &data, &value->constants), "Model material constants upload failed");
        if (native_enabled)
            try
            {
                auto info = std::make_shared<NativeShaderInfo>();
                std::string key;
                for (unsigned i = 0; i < sd.InputParameters; ++i)
                {
                    D3D11_SIGNATURE_PARAMETER_DESC d{};
                    check(reflection->GetInputParameterDesc(i, &d), "Native input reflection failed");
                    info->inputs.push_back({d.SemanticName ? d.SemanticName : "", d.SemanticIndex, d.Register, d.Mask,
                                            unsigned(d.ComponentType), unsigned(d.SystemValueType)});
                    key += info->inputs.back().semantic + std::to_string(d.SemanticIndex) + ":" +
                           std::to_string(d.Register) + ":" + std::to_string(d.Mask) + ":" +
                           std::to_string(unsigned(d.ComponentType)) + ";";
                }
                info->outputs = sd.OutputParameters;
                info->key = key;
                bool uber = false;
                for (unsigned i = 0; i < sd.BoundResources; ++i)
                {
                    D3D11_SHADER_INPUT_BIND_DESC d{};
                    check(reflection->GetResourceBindingDesc(i, &d), "Native resource reflection failed");
                    const std::string name = d.Name ? d.Name : "";
                    if (d.Type == D3D_SIT_CBUFFER)
                    {
                        auto *cb = reflection->GetConstantBufferByName(d.Name);
                        D3D11_SHADER_BUFFER_DESC bd2{};
                        check(cb->GetDesc(&bd2), "Native cbuffer reflection failed");
                        if (lower(name) == "cbufuberstatic")
                        {
                            std::vector<std::uint8_t> raw(
                                std::max<std::size_t>((bd2.Size + 15) & ~15u,
                                                      (material.uber.size() + 15) & ~std::size_t(15)),
                                0);
                            std::copy(material.uber.begin(), material.uber.end(), raw.begin());
                            D3D11_BUFFER_DESC ub{};
                            ub.ByteWidth = UINT(raw.size());
                            ub.Usage = D3D11_USAGE_IMMUTABLE;
                            ub.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                            D3D11_SUBRESOURCE_DATA ud{raw.data(), 0, 0};
                            check(impl_->device->CreateBuffer(&ub, &ud, &value->native_uber),
                                  "Native uber upload failed");
                            value->native_uber_slot = d.BindPoint;
                            value->native_uber_bytes = std::move(raw);
                            value->native_reflection = {shader, reflection};
                            uber = true;
                        }
                        else
                        {
                            NativeShaderBufferInfo b{name, d.BindPoint, bd2.Size, {}};
                            for (unsigned j = 0; j < bd2.Variables; ++j)
                            {
                                auto *var = cb->GetVariableByIndex(j);
                                D3D11_SHADER_VARIABLE_DESC vd{};
                                if (FAILED(var->GetDesc(&vd)))
                                    continue;
                                native_flatten(var->GetType(), vd.StartOffset, vd.Name ? vd.Name : "", b.variables);
                            }
                            info->buffers.push_back(std::move(b));
                        }
                    }
                    else if (d.Type == D3D_SIT_SAMPLER)
                        info->samplers.push_back({name, d.BindPoint, unsigned(d.Type), 0, 0, 0});
                    else if (d.Type == D3D_SIT_TEXTURE && d.Dimension == D3D_SRV_DIMENSION_TEXTURE2D &&
                             d.BindPoint < count)
                    {
                        const auto id = material.textures[d.BindPoint];
                        ComPtr<ID3D11ShaderResourceView> view;
                        GpuTexture streamed;
                        if (id)
                        {
                            try
                            {
                                streamed = impl_->texture(id);
                                view = streamed.view;
                            }
                            catch (const std::exception &e)
                            {
                                note_substitution(id, "native txtr", e.what());
                                out.warnings.push_back("Missing native " + name + " txtr 0x" + hex64(id) +
                                                       " replaced by a default: " + e.what());
                            }
                        }
                        if (!streamed.has_view())
                            view = impl_->native_default(native_default_color(name));
                        if (const char *t = rsr::env_setting("RSR_MATERIAL_TRACE"); t && std::string_view(t) == "2")
                            std::fprintf(stderr, "[material-trace] %016llx %s %s tex %s slot %u id %016llx\n",
                                         static_cast<unsigned long long>(guid), material.name.c_str(),
                                         material.shader_family.c_str(), name.c_str(), d.BindPoint,
                                         static_cast<unsigned long long>(id));
                        if (!streamed.stream)
                            streamed.view = view;
                        value->native_textures.push_back({d.BindPoint, streamed});
                        value->native_texture_names.push_back(name);
                    }
                    else
                    {
                        if (const char *t = rsr::env_setting("RSR_MATERIAL_TRACE");
                            d.Type == D3D_SIT_TEXTURE && t && std::string_view(t) == "2")
                            std::fprintf(stderr, "[material-trace] %016llx %s %s engine %s slot %u dim %u count %zu\n",
                                         static_cast<unsigned long long>(guid), material.name.c_str(),
                                         material.shader_family.c_str(), name.c_str(), d.BindPoint,
                                         unsigned(d.Dimension), count);
                        info->resources.push_back({name, d.BindPoint, unsigned(d.Type), unsigned(d.Dimension),
                                                   d.NumSamples, unsigned(d.ReturnType)});
                    }
                }
                if (!uber)
                    throw Error("no CBufUberStatic");
                if (!shader->ps)
                    throw Error(shader->ps_error.empty() ? "Native pixel shader creation failed" : shader->ps_error);
                value->native_ps = shader->ps;
                try
                {
                    if (!discovery_error.empty())
                        throw Error(discovery_error);
                    if (displaced)
                    {
                        D3D11_BUFFER_DESC have{};
                        if (value->native_uber)
                            value->native_uber->GetDesc(&have);
                        if (!value->native_uber || have.ByteWidth < disp.uber_registers * 16u ||
                            material.uber.size() < disp.scale_offset + 4u ||
                            (!disp.normal_direction && material.uber.size() < disp.direction_offset + 12u))
                            out.warnings.push_back(
                                "Vertex displacement disabled: uber buffer is smaller than the VS reads");
                        else
                        {
                            float amplitude = 0, dir[3]{1, 0, 0};
                            std::memcpy(&amplitude, material.uber.data() + disp.scale_offset, 4);
                            if (!disp.normal_direction)
                                std::memcpy(dir, material.uber.data() + disp.direction_offset, 12);
                            const float len = disp.normal_direction
                                                  ? 1.f
                                                  : std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                            disp.max_extent =
                                std::isfinite(amplitude * len) ? std::abs(amplitude) * std::max(1.f, len) : 0.f;
                            if (disp.max_extent > 0)
                            {
                                std::array<DisplacementView, 3> complete{};
                                const map::PermitPause pause; // an upload needs a core of its own
                                for (unsigned k = 0; k <= disp.distortion_maps; ++k)
                                    complete[k] = pending[k].get();
                                value->native_vs_textures = std::move(complete);
                                info->displacement = disp;
                            }
                        }
                        if (rsr::env_setting("RSR_NATIVE_DISPLACEMENT_LOG"))
                            std::fprintf(stderr, "[material-vs] %016llx displacement %s extent %g\n",
                                         static_cast<unsigned long long>(guid),
                                         info->displacement.enabled ? info->displacement.key.c_str() : "disabled",
                                         double(info->displacement.max_extent));
                    }
                    else if (!why.empty())
                    {
                        out.warnings.push_back("Vertex displacement not reproduced: " + why);
                        if (rsr::env_setting("RSR_NATIVE_DISPLACEMENT_LOG"))
                            std::fprintf(stderr, "[material-vs] %016llx refused: %s\n",
                                         static_cast<unsigned long long>(guid), why.c_str());
                    }
                }
                catch (const std::exception &e)
                {
                    out.warnings.push_back(std::string("Vertex displacement unavailable: ") + e.what());
                }
                if (shader->indexed_ps)
                {
                    auto variant = std::make_shared<NativeShaderInfo>(*info);
                    for (auto &in : variant->inputs)
                        for (const auto &[from, to] : shader->indexed.moved_inputs)
                            if (in.reg == from && (in.system_value == 9 || in.system_value == 10))
                            {
                                in.reg = to;
                                break;
                            }
                    variant->inputs.push_back({kIndexedRecordSemantic, 0, shader->indexed.record_register, 1,
                                               unsigned(D3D_REGISTER_COMPONENT_UINT32), 0});
                    std::string vkey;
                    for (const auto &in : variant->inputs)
                        vkey += in.semantic + std::to_string(in.index) + ":" + std::to_string(in.reg) + ":" +
                                std::to_string(in.mask) + ":" + std::to_string(in.component) + ";";
                    variant->key = vkey;
                    value->native_indexed_ps = shader->indexed_ps;
                    out.native_indexed = std::move(variant);
                }
                // Time-driven game PS: reflection marks c_gameTime / c_gameTimeLastFrame as used (D3D_SVF_USED);
                // VS displacement animates with the same clock.
                for (const char *name : {"c_gameTime", "c_gameTimeLastFrame"})
                {
                    auto *variable = reflection->GetVariableByName(name);
                    D3D11_SHADER_VARIABLE_DESC vd{};
                    if (variable && SUCCEEDED(variable->GetDesc(&vd)) && (vd.uFlags & D3D_SVF_USED))
                        info->time_driven = true;
                }
                if (info->displacement.enabled)
                    info->time_driven = true;
                out.native = info;
                out.animated = info->time_driven;
                if (rsr::env_setting("RSR_MATERIAL_REFLECT"))
                {
                    std::string list;
                    for (const auto &r : info->resources)
                        list += r.name + "@t" + std::to_string(r.slot) + " ";
                    for (const auto &b : info->buffers)
                    {
                        list += b.name + "@b" + std::to_string(b.slot) + "{";
                        for (const auto &v : b.variables)
                            list += v.name + " ";
                        list += "} ";
                    }
                    std::fprintf(stderr, "[material-native] %s time=%d: %s\n", out.name.c_str(), int(info->time_driven),
                                 list.c_str());
                }
            }
            catch (const std::exception &e)
            {
                value->native_ps.Reset();
                value->native_indexed_ps.Reset();
                value->native_textures.clear();
                value->native_texture_names.clear();
                out.native.reset();
                out.native_indexed.reset();
                out.warnings.push_back(std::string("Native game shader unavailable: ") + e.what());
            }
        value->sampler = material_sampler(impl_->device.Get(), "Model material sampler creation failed");
        const std::uint32_t packed =
            have_states ? std::uint32_t(material.render_states.front().blend_states[0]) : (15u << 28);
        D3D11_BLEND_DESC blend{};
        auto &rt = blend.RenderTarget[0];
        rt.BlendEnable = (packed >> 1) & 1;
        rt.SrcBlend = D3D11_BLEND(((packed >> 2) & 31) + 1);
        rt.DestBlend = D3D11_BLEND(((packed >> 7) & 31) + 1);
        rt.BlendOp = D3D11_BLEND_OP(((packed >> 12) & 7) + 1);
        rt.SrcBlendAlpha = D3D11_BLEND(((packed >> 15) & 31) + 1);
        rt.DestBlendAlpha = D3D11_BLEND(((packed >> 20) & 31) + 1);
        rt.BlendOpAlpha = D3D11_BLEND_OP(((packed >> 25) & 7) + 1);
        rt.RenderTargetWriteMask = static_cast<UINT8>((packed >> 28) & 15);
        if (depth_only)
        { /* retail draws these (depth_prepass/depth_shadow) without a pixel shader: depth only, no colour */
            rt.RenderTargetWriteMask = 0;
            rt.BlendEnable = FALSE;
            out.warnings.push_back("Shader set has no pixel shader (depth-only material); colour writes disabled.");
        }
        if (rt.BlendEnable)
        {
            if (rt.SrcBlend > D3D11_BLEND_INV_SRC1_ALPHA || rt.DestBlend > D3D11_BLEND_INV_SRC1_ALPHA ||
                rt.SrcBlendAlpha > D3D11_BLEND_INV_SRC1_ALPHA || rt.DestBlendAlpha > D3D11_BLEND_INV_SRC1_ALPHA ||
                rt.BlendOp > D3D11_BLEND_OP_MAX || rt.BlendOpAlpha > D3D11_BLEND_OP_MAX)
                throw Error("Model material blend equation is invalid");
        }
        else
        {
            rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_ONE;
            rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_ZERO;
            rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        }
        check(impl_->device->CreateBlendState(&blend, &value->blend), "Model material blend state creation failed");
        if (rsr::env_setting("RSR_NATIVE_BLEND_LOG"))
            std::fprintf(
                stderr,
                "[material-blend] %016llx %llu enable %d src %d dst %d op %d srcA %d dstA %d mask %x native %d\n",
                static_cast<unsigned long long>(guid), static_cast<unsigned long long>(guid), int(rt.BlendEnable),
                int(rt.SrcBlend), int(rt.DestBlend), int(rt.BlendOp), int(rt.SrcBlendAlpha), int(rt.DestBlendAlpha),
                unsigned(rt.RenderTargetWriteMask), out.native ? 1 : 0);
        out.additive = rt.BlendEnable && rt.DestBlend == D3D11_BLEND_ONE && rt.BlendOp == D3D11_BLEND_OP_ADD;
        out.decal =
            have_states && (material.render_states.front().rasterizer_flags & kMaterialRasterizerDepthBias) != 0;
        {
            const auto mode =
                have_states ? material_rasterizer_cull(material.render_states.front().rasterizer_flags) : 0u;
            if (mode >= unsigned(D3D11_CULL_NONE) && mode <= unsigned(D3D11_CULL_BACK))
                out.cull = D3D11_CULL_MODE(mode);
        }
        out.transparent = rt.BlendEnable != FALSE;
        out.textured = true;
        out.normal_mapped = (flags & 2) != 0;
        out.emissive = (flags & 4) != 0;
        out.implementation = std::move(value);
        out.warnings.push_back("Textured material preview: loaded shader texture semantics and Uber parameters, local "
                               "lighting. Native game shader/lighting parity, layered masks and material proxies are "
                               "not asserted.");
    }
    catch (const std::exception &e)
    {
        out.blocker = e.what();
    }
    // RSR_MATERIAL_TRACE=1: one line per material (bindings are cached per GUID) naming every fallback taken.
    if (rsr::env_setting("RSR_MATERIAL_TRACE") && (!out.blocker.empty() || !out.warnings.empty()))
    {
        std::string why = out.blocker.empty() ? std::string() : "BLOCKED: " + out.blocker;
        for (const auto &w : out.warnings)
        {
            if (w.starts_with("Textured material preview:"))
                continue; /* informational, not a fallback */
            if (!why.empty())
                why += " | ";
            why += w;
        }
        if (!why.empty())
            std::fprintf(stderr, "[material-fallback-trace] matl %016llx %s [%s]: %s\n",
                         static_cast<unsigned long long>(guid), out.name.c_str(), out.shader_family.c_str(),
                         why.c_str());
    }
    impl_->bindings.emplace(guid, out);
    return out;
}

std::vector<std::string> model_material_candidates(std::string_view material_name,
                                                   std::span<const std::string> search_paths)
{
    std::vector<std::string> names;
    for (const auto &dir : search_paths)
        names.push_back(material_key(dir + ((dir.empty() || dir.back() == '/' || dir.back() == '\\') ? "" : "/") +
                                     std::string(material_name)));
    names.push_back(material_key(std::string(material_name)));
    // TF2 MDL53 stores the base material identity, whereas native MATL12 assets
    // include their authored skinning variant. Resolve only exact known variants.
    std::vector<std::string> variants;
    for (const auto &name : names)
        for (const auto &family : material_shader_families())
            if (family.model_surface)
                variants.push_back(name + "_" + std::string(family.code));
    names.insert(names.end(), variants.begin(), variants.end());
    return names;
}
ModelMaterialBinding ModelMaterialLibrary::resolve_vpk(std::string_view material_name,
                                                       std::span<const std::string> search_paths,
                                                       bool allow_native_lookup)
{
    // Reuse exact-name recovery from our Alpha material patch. A named loaded
    // RPAK material remains a native material; it is never assigned a synthetic GUID.
    auto names = model_material_candidates(material_name, search_paths);
    if (allow_native_lookup)
        for (const auto &name : names)
        {
            const auto found = impl_->index->material_names.find(name);
            if (found != impl_->index->material_names.end())
            {
                if (found->second.size() != 1)
                {
                    ModelMaterialBinding blocked;
                    blocked.name = std::string(material_name);
                    blocked.blocker = "Loaded material name is ambiguous: " + name;
                    return blocked;
                }
                return resolve(*found->second.begin());
            }
        }
    std::lock_guard lock(impl_->mutex);
    std::string cache = allow_native_lookup ? "native-or-vpk:" : "exact-vpk:";
    cache += material_name;
    for (const auto &path : search_paths)
        cache += '\n' + path;
    if (auto found = impl_->vpk_bindings.find(cache); found != impl_->vpk_bindings.end())
        return found->second;
    ModelMaterialBinding out;
    out.name = std::string(material_name);
    try
    {
        std::vector<std::string> candidates;
        for (auto path : search_paths)
        {
            std::replace(path.begin(), path.end(), '\\', '/');
            if (!path.empty() && path.back() != '/')
                path += '/';
            candidates.push_back(material_path(path + std::string(material_name), ".vmt"));
        }
        candidates.push_back(material_path(std::string(material_name), ".vmt"));
        std::string selected;
        for (const auto &candidate : candidates)
            if (impl_->index->members.contains(candidate))
            {
                selected = candidate;
                break;
            }
        if (selected.empty())
            throw Error("VMT not loaded in model's declared material search paths: " + std::string(material_name));
        out.name = selected;
        std::set<std::string> stack;
        auto [shader, node] = impl_->vmt(selected, stack);
        out.shader_family = shader;
        if (shader != "vertexlitgeneric" && shader != "unlitgeneric" && shader != "basic" && shader != "skinned" &&
            shader != "skin")
            out.warnings.push_back(
                "Static declared base-texture preview for " + shader +
                ". Specialized shader math, additional texture stages and gameplay proxies are not simulated.");
        auto value = std::make_shared<ModelMaterialBinding::Impl>();
        Parameters params;
        unsigned flags = 0;
        const auto base = node.values.find("$basetexture");
        if (base == node.values.end())
            throw Error("VMT has no $basetexture");
        value->textures[0] = impl_->vpk_texture(material_path(base->second, ".vtf"), true, allow_native_lookup);
        flags |= 1;
        value->albedo_frames = impl_->vpk_texture_frames(material_path(base->second, ".vtf"), true);
        auto normal = node.values.find("$bumpmap");
        if (normal == node.values.end())
            normal = node.values.find("$normalmap");
        if (normal != node.values.end())
        {
            value->textures[1] = impl_->vpk_texture(material_path(normal->second, ".vtf"), false, allow_native_lookup);
            params.options[2] = value->textures[1].format == DXGI_FORMAT_BC5_UNORM ? 0.f : 2.f;
            flags |= 2;
        }
        vmt_color(node, "$color", params.tint);
        vmt_color(node, "$color2", params.tint);
        vmt_color(node, "$selfillumtint", params.emission);
        params.tint[3] = vmt_scalar(node, "$alpha", 1);
        if (params.tint[3] < 0 || params.tint[3] > 1)
            throw Error("VMT alpha is outside 0..1");
        if (shader == "unlitgeneric" || shader == "basic")
            flags |= 16;
        if (vmt_scalar(node, "$vertexalpha", 0) != 0)
            flags |= 256;
        if (vmt_scalar(node, "$vertexcolor", 0) != 0)
            flags |= 512;
        if (vmt_scalar(node, "$selfillum", 0) != 0)
        {
            flags |= 32;
            auto mask = node.values.find("$selfillummask");
            if (mask != node.values.end())
            {
                value->textures[2] =
                    impl_->vpk_texture(material_path(mask->second, ".vtf"), false, allow_native_lookup);
                flags |= 64;
            }
        }
        if (vmt_scalar(node, "$alphatest", 0) != 0)
        {
            params.options[1] = vmt_scalar(node, "$alphatestreference", .5f);
            if (params.options[1] < 0 || params.options[1] > 1)
                throw Error("VMT alpha test reference is outside 0..1");
        }
        params.options[0] = float(flags);
        out.alpha_tested = params.options[1] >= 0;
        // Proxy program over the VMT's own numeric variables, in authored order. It runs when proxies exist, the base
        // texture holds several frames ($frame selects one; AnimatedTexture advances it) or a texture transform is
        // declared.
        std::vector<std::string> unevaluated;
        bool time_dependent = false;
        {
            auto program = std::make_shared<VmtProxyProgram>();
            // Frame counts of every texture var this binding loaded (AnimatedTexture wraps by its texture's frames).
            // Most $vars are not paths: a value material_path() rejects is simply not a loaded texture.
            for (const auto &[var, text] : node.values)
                if (var.starts_with("$") && !text.empty())
                {
                    std::size_t frames = 0;
                    try
                    {
                        frames = impl_->vpk_frame_count(material_path(text, ".vtf"));
                    }
                    catch (const std::exception &)
                    {
                    }
                    if (frames)
                        program->texture_frames.emplace(lower(var), unsigned(frames));
                }
            for (const auto &[name, text] : node.values)
                if (name.starts_with("$"))
                    if (auto parsed = VmtProxyProgram::parse(text))
                        program->initial.emplace(name, *parsed);
            if (auto block = node.blocks.find("proxies"); block != node.blocks.end())
            {
                const auto &proxies = block->second;
                std::map<std::string, std::size_t> seen;
                for (const auto &name : proxies.block_order)
                {
                    auto range = proxies.blocks.equal_range(name);
                    auto it = range.first;
                    for (std::size_t k = seen[name]++; k && it != range.second; --k)
                        ++it;
                    if (it == range.second)
                        continue;
                    if (!VmtProxyProgram::supported(name))
                    {
                        if (std::find(unevaluated.begin(), unevaluated.end(), name) == unevaluated.end())
                            unevaluated.push_back(name);
                        continue;
                    }
                    time_dependent |= VmtProxyProgram::time_source(name);
                    program->proxies.push_back({name, it->second.values});
                }
            }
            const bool transform =
                program->initial.contains("$basetexturetransform") || program->initial.contains("$bumptransform") ||
                std::any_of(program->proxies.begin(), program->proxies.end(), [](const auto &p) {
                    for (const char *key : {"resultvar", "texturescrollvar"})
                        if (auto f = p.fields.find(key);
                            f != p.fields.end() &&
                            (lower(f->second) == "$basetexturetransform" || lower(f->second) == "$bumptransform"))
                            return true;
                    return false;
                });
            if (!program->proxies.empty() || value->albedo_frames.size() > 1 || transform)
            {
                value->proxies = program;
                value->base = params; /* time 0 state is the authored state, also for draws without a material clock */
                params = evaluate_vmt_proxies(*program, params, value->albedo_frames.size(), value->frame, 0);
            }
        }
        out.animated = time_dependent;
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = sizeof(params);
        bd.Usage = value->proxies ? D3D11_USAGE_DEFAULT : D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA data{&params, 0, 0};
        check(impl_->device->CreateBuffer(&bd, &data, &value->constants), "VMT constants upload failed");
        value->sampler = material_sampler(impl_->device.Get(), "VMT sampler creation failed");
        D3D11_BLEND_DESC blend{};
        auto &rt = blend.RenderTarget[0];
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_ONE;
        rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_ZERO;
        rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        const bool additive = vmt_scalar(node, "$additive", 0) != 0;
        rt.BlendEnable = additive || vmt_scalar(node, "$translucent", 0) != 0 || params.tint[3] < 1;
        if (rt.BlendEnable)
        {
            rt.SrcBlend = D3D11_BLEND_SRC_ALPHA;
            rt.DestBlend = additive ? D3D11_BLEND_ONE : D3D11_BLEND_INV_SRC_ALPHA;
            rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        }
        check(impl_->device->CreateBlendState(&blend, &value->blend), "VMT blend state creation failed");
        out.additive = additive;
        out.decal = vmt_scalar(node, "$decal", 0) != 0;
        out.cull = vmt_scalar(node, "$nocull", 0) != 0 ? D3D11_CULL_NONE : D3D11_CULL_BACK;
        out.transparent = rt.BlendEnable != FALSE;
        out.textured = true;
        out.normal_mapped = (flags & 2) != 0;
        out.emissive = (flags & 32) != 0;
        out.implementation = std::move(value);
        out.warnings.push_back(
            "Original VMT/VTF local material preview. Native game lighting and advanced masks are not executed.");
        if (!unevaluated.empty())
        {
            std::string listed;
            for (const auto &n : unevaluated)
                listed += (listed.empty() ? "" : ", ") + n;
            out.warnings.push_back("VMT proxies that need game state keep their authored values: " + listed + ".");
        }
    }
    catch (const std::exception &error)
    {
        out.blocker = error.what();
    }
    impl_->vpk_bindings.emplace(cache, out);
    return out;
}

std::string_view model_material_shader()
{
    return R"HLSL(
cbuffer Model:register(b0){row_major float4x4 viewProjection;float4 color;float4 options;};
cbuffer Material:register(b1){float4 baseTint;float4 emissiveTint;float4 materialOptions;float4 bmLayer0;
    float4 bmLayer1;float4 uvRow0;float4 uvRow1;float4 bumpRow0;float4 bumpRow1;};
cbuffer SceneLighting:register(b2){float4 sceneEye;float4 keyDirection;float4 keyLight;float4 ambientLight;
    float4 environmentOptions;};
TextureCube environmentMap:register(t4);SamplerState environmentSampler:register(s1);
Texture2D albedoMap:register(t0);Texture2D normalMap:register(t1);Texture2D emissionMap:register(t2);
Texture2D glossMap:register(t3);Texture2D specMap:register(t27);SamplerState materialSampler:register(s0);
Texture2D opacityMap:register(t29);
struct BoneMatrix{float4 row0,row1,row2;};
struct Influence{uint bone;float weight;};
StructuredBuffer<BoneMatrix> boneMatrices:register(t8);
StructuredBuffer<Influence> boneInfluences:register(t9);
struct Input{float3 position:POSITION;float3 normal:NORMAL;float2 uv:TEXCOORD;uint2 influence:TEXCOORD2;
    float4 vertexColor:COLOR;};
struct Pixel{float4 position:SV_POSITION;float3 normal:NORMAL;float2 uv:TEXCOORD;float3 world:TEXCOORD1;
    float4 vertexColor:COLOR;};
Pixel vs(Input i){
    float3 position=i.position,normal=i.normal;
    if(options.y>.5&&i.influence.y>0){
        float3 p=0,n=0;float sum=0;
        [loop] for(uint index=0;index<i.influence.y;++index){
            Influence weight=boneInfluences[i.influence.x+index];BoneMatrix bone=boneMatrices[weight.bone];
            float4 vertexPoint=float4(i.position,1);
            p+=float3(dot(bone.row0,vertexPoint),dot(bone.row1,vertexPoint),dot(bone.row2,vertexPoint))*weight.weight;
            n+=float3(dot(bone.row0.xyz,i.normal),dot(bone.row1.xyz,i.normal),dot(bone.row2.xyz,i.normal))
                *weight.weight;
            sum+=weight.weight;
        }
        position=p/max(sum,1e-8);float normalLength=dot(n,n);if(normalLength>1e-12)normal=n*rsqrt(normalLength);
    }
    Pixel o;o.position=mul(float4(position,1),viewProjection);o.normal=normal;o.uv=i.uv;o.world=position;
    o.vertexColor=i.vertexColor;return o;
}
float3 safeNormal(float3 n){return n*rsqrt(max(dot(n,n),1e-12));}
float3 diffuseLight(float3 n){
    return ambientLight.rgb+keyLight.rgb*saturate(dot(n,safeNormal(keyDirection.xyz)))
        +keyDirection.w*saturate(dot(n,safeNormal(float3(.74,.21,-.64))));
}
// f0: specular colour at normal incidence (the material's specTexture, else the .04 dielectric default).
// environmentOptions.w>0: no environment cube is bound; reflect the scene's sky and key radiance instead.
float3 reflectedLight(float3 n,float3 position,float gloss,float3 f0){
    float3 view=safeNormal(sceneEye.xyz-position);float roughness=clamp(1-gloss,.04,.98);
    float3 reflection=reflect(-view,n);
    float3 environment=environmentOptions.w>0?(ambientLight.rgb+keyLight.rgb*saturate(dot(reflection,
        safeNormal(keyDirection.xyz)))*(1-roughness)*.25)*environmentOptions.w
        :environmentMap.SampleLevel(environmentSampler,reflection,roughness*environmentOptions.y).rgb*environmentOptions.x;
    float3 fresnel=f0+(1-f0)*pow(1-saturate(dot(n,view)),5);
    float3 halfVector=safeNormal(view+safeNormal(keyDirection.xyz));float power=lerp(8,256,gloss);
    float3 specular=keyLight.rgb*pow(saturate(dot(n,halfVector)),power)*f0*(1+gloss*3.75);
    return environment*fresnel+specular;
}
float4 ps(Pixel i):SV_Target{
 if(options.x>.5)return color;
 uint flags=(uint)materialOptions.x;float3 n=safeNormal(i.normal);
 // flags 1024: the material supplies a texture transform (VMT $basetexturetransform, static or
 // proxy-animated).
 // flags 2048: VMT $bumptransform for the normal map (applied to the mesh UV, as Source does).
 const float2 bumpUv=(flags&2048)?float2(dot(float3(i.uv,1),bumpRow0.xyz),dot(float3(i.uv,1),bumpRow1.xyz)):i.uv;
 if(flags&1024){float3 st=float3(i.uv,(flags&16384)?0:1);i.uv=float2(dot(st,uvRow0.xyz),dot(st,uvRow1.xyz));}
 if(!(flags&1))return float4(color.rgb*diffuseLight(n)+reflectedLight(n,i.world,.3,.04),1);
 float4 base=albedoMap.Sample(materialSampler,i.uv)*baseTint;
 if(flags&8192)base.a*=opacityMap.Sample(materialSampler,i.uv).r;
 // Vertex modulation the game pixel shader proves it reads (flags 512 rgb, 256 alpha), as in the ReBuild
 // material path.
 if(flags&512)base.rgb*=pow(saturate(i.vertexColor.rgb),2.2);if(flags&256)base.a*=i.vertexColor.a;
 if(materialOptions.y>=0)clip(base.a-materialOptions.y);
 if(flags&2){
  float3 sampled=normalMap.Sample(materialSampler,bumpUv).rgb;float2 xy=sampled.rg;
  if(materialOptions.z<.5)xy=xy*2-1;xy*=materialOptions.w;
  float3 local=materialOptions.z>1.5?sampled*2-1:float3(xy,sqrt(saturate(1-dot(xy,xy))));
  float3 p1=ddx(i.world),p2=ddy(i.world);float2 uv1=ddx(i.uv),uv2=ddy(i.uv);
  float3 tangent=p1*uv2.y-p2*uv1.y,bitangent=-p1*uv2.x+p2*uv1.x;
  float frameScale=rsqrt(max(max(dot(tangent,tangent),dot(bitangent,bitangent)),1e-12));
  n=safeNormal(tangent*frameScale*local.x+bitangent*frameScale*local.y+n*local.z);
 }
 float3 result=base.rgb;
 if(!(flags&16)){
  float gloss=(flags&8)?saturate(glossMap.Sample(materialSampler,i.uv).a):.45;
  const float3 f0=(flags&4096)?specMap.Sample(materialSampler,i.uv).rgb:.04;
  result=base.rgb*diffuseLight(n)+reflectedLight(n,i.world,gloss,f0);
 }
 if(flags&32){
  float mask=(flags&64)?emissionMap.Sample(materialSampler,i.uv).r:base.a;
  result=lerp(result,base.rgb*emissiveTint.rgb,saturate(mask));
 }
 if(flags&4)result+=emissionMap.Sample(materialSampler,i.uv).rgb*emissiveTint.rgb;
 if(flags&128)result*=base.a;return float4(result,base.a);
}
)HLSL";
}
}

// ---- Material texture slots named by the material's own game pixel shader (rsr/material_texture_slots.hpp)
#include "formats/material_texture_slots.hpp"
namespace rsr
{
namespace
{
// The copy of a shader set or stage that an asset of package `owner` (one of `loaded`, or null) is drawn with: the
// same rule the map packer applies.
Located shader_copy(std::span<const Package> loaded, const LoadedGuidIndex &index, std::uint64_t id, const char *type,
                    const Package *owner)
{
    std::size_t at = 0;
    while (at < loaded.size() && &loaded[at] != owner)
        ++at;
    const auto refs = index.find(id);
    const auto chosen = dependency_provider(loaded, refs, at);
    if (chosen == SIZE_MAX || loaded[refs[chosen].first].assets[refs[chosen].second].type != type)
        throw Error(std::string(type) + " 0x" + hex64(id) + " is not loaded");
    return {&loaded[refs[chosen].first], &loaded[refs[chosen].first].assets[refs[chosen].second]};
}
Located shader_stage(std::span<const Package> loaded, std::uint64_t shader_set, const char *stage_key,
                     const Package *owner)
{
    const auto index = loaded_guid_index(loaded);
    const auto set = shader_copy(loaded, *index, shader_set, "shds", owner);
    return shader_copy(loaded, *index, shaderset_pixel(set, stage_key), "shdr", set.package);
}
}
std::vector<MaterialTextureSlot> material_texture_slots(std::span<const Package> loaded, const Package &package,
                                                        const Asset &asset, std::string *note)
{
    const auto material = material_preview_info(loaded, package, asset);
    std::vector<MaterialTextureSlot> out;
    out.reserve(material.textures.size());
    for (std::size_t i = 0; i < material.textures.size(); ++i)
        out.push_back({unsigned(i), material.textures[i], {}});
    try
    {
        if (!material.shader_set)
            throw Error("Material has no shader set");
        const auto code = pixel_code(shader_stage(loaded, material.shader_set, "\"pixelShader\":", &package));
        Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
        if (FAILED(D3DReflect(code.data(), code.size(), __uuidof(ID3D11ShaderReflection),
                              reinterpret_cast<void **>(reflection.GetAddressOf()))))
            throw Error("Material pixel shader reflection failed");
        D3D11_SHADER_DESC desc{};
        if (FAILED(reflection->GetDesc(&desc)))
            throw Error("Material pixel shader descriptor reflection failed");
        for (unsigned i = 0; i < desc.BoundResources; ++i)
        {
            D3D11_SHADER_INPUT_BIND_DESC bind{};
            if (FAILED(reflection->GetResourceBindingDesc(i, &bind)) || bind.Type != D3D_SIT_TEXTURE || !bind.Name)
                continue;
            for (unsigned k = 0; k < std::max(1u, bind.BindCount); ++k)
            {
                const unsigned slot = bind.BindPoint + k;
                if (slot < out.size() && out[slot].name.empty())
                    out[slot].name = bind.BindCount > 1 ? std::string(bind.Name) + "[" + std::to_string(k) + "]"
                                                        : std::string(bind.Name);
            }
        }
    }
    catch (const std::exception &e)
    {
        if (note)
            *note = e.what();
    }
    return out;
}
}

// ---- Role readers for the material index (rsr/map_material_roles.hpp): same SHDS/MSW3/VMT readers as the preview.
#include "formats/map_material_roles.hpp"
namespace rsr
{
Bytes native_pixel_shader_code(std::span<const Package> loaded, std::uint64_t shader_set, const Package *owner)
{
    try
    {
        return pixel_code(shader_stage(loaded, shader_set, "\"pixelShader\":", owner));
    }
    catch (const std::exception &e)
    {
        if (std::string_view(e.what()) == kEmptyPixelPermutation)
            return Bytes{};
        throw;
    }
}
Bytes native_vertex_shader_code(std::span<const Package> loaded, std::uint64_t shader_set,
                                std::span<const Package> fallback, const Package *owner)
{
    // The SHDS names its stages by GUID; a stage may live in another package than the set (shared vertex shaders).
    const auto own = loaded_guid_index(loaded);
    const auto other = fallback.empty() ? nullptr : loaded_guid_index(fallback);
    auto locate = [&](std::uint64_t id, const char *type, const Package *from) -> Located {
        if (other && own->find(id).empty())
            return shader_copy(fallback, *other, id, type, from);
        return shader_copy(loaded, *own, id, type, from);
    };
    const auto set = locate(shader_set, "shds", owner);
    return pixel_code(locate(shaderset_pixel(set, "\"vertexShader\":"), "shdr", set.package), 1);
}
std::uint64_t native_vertex_shader_guid(std::span<const Package> loaded, std::uint64_t shader_set)
{
    const auto index = loaded_guid_index(loaded);
    for (const auto &[p, a] : index->find(shader_set))
        if (loaded[p].assets[a].type == "shds")
            return shaderset_pixel({&loaded[p], &loaded[p].assets[a]}, "\"vertexShader\":");
    throw Error("shds 0x" + hex64(shader_set) + " is not loaded");
}
bool native_vertex_shader_asset(const Package &package, const Asset &asset)
{
    return asset.type == "shdr" && package.view().u8(asset.header.offset + 8) == 1;
}
std::pair<std::string, std::map<std::string, std::string>>
resolve_vmt_values(const std::string &path, const std::function<Bytes(const std::string &)> &read)
{
    std::set<std::string> stack;
    auto [shader, node] = resolve_vmt(material_path(path, ".vmt"), stack, read);
    return {std::move(shader), std::move(node.values)};
}
}
