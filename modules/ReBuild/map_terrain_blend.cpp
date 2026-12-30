// Painted terrain layers -> generated two-layer world blend materials (see map_terrain_blend.hpp).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <wrl/client.h>
#include "modules/ReBuild/map_terrain_blend.hpp"
#include "modules/ReBuild/map_skin_variants.hpp"
#include "foundation/guid.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/studio_model.hpp"
#include "engine/ui_thumbnails.hpp"
#include "formats/map_asset_isolation.hpp"
#include "formats/map_material_names.hpp"
#include "formats/map_material_roles.hpp"
#include "formats/material.hpp"
#include "formats/rpak.hpp"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <set>
#include <map>
#include <memory>
#include <mutex>
#include <string_view>
#include <unordered_map>

namespace rsr::map
{
TerrainTriangleLayers terrain_triangle_layers(const TerrainMesh &mesh, const TerrainTriangle &triangle)
{
    std::array<TerrainLayerWeights, 3> corners;
    for (std::size_t c = 0; c < 3; ++c)
        corners[c] = mesh.vertices.at(triangle.indices[c]).material_weights;
    return terrain_triangle_layers(corners, mesh.material_layers.size());
}
TerrainTriangleLayers terrain_triangle_layers(const std::array<TerrainLayerWeights, 3> &corners, std::size_t layers)
{
    TerrainTriangleLayers out;
    if (layers == 0)
        return out;
    // The layers the corners hold, with their summed shares. Equal sums go to the lower layer.
    struct Held
    {
        std::size_t layer{};
        double sum{};
    };
    std::array<Held, 3 * std::tuple_size_v<std::remove_cvref_t<decltype(corners[0].shares())>>> held{};
    std::size_t count = 0;
    for (const auto &w : corners)
        for (const auto &share : w.shares())
        {
            if (!(share.weight > 0) || share.layer >= layers)
                continue;
            auto *end = held.data() + count;
            auto *at = std::find_if(held.data(), end, [&](const Held &h) { return h.layer == share.layer; });
            if (at == end)
                *at = {share.layer, 0}, ++count;
            at->sum += share.weight;
        }
    const auto strongest = [&](std::size_t except) {
        const Held *best = nullptr;
        for (std::size_t i = 0; i < count; ++i)
            if (const auto &h = held[i]; h.layer != except && (!best || h.sum > best->sum ||
                                                               (h.sum == best->sum && h.layer < best->layer)))
                best = &h;
        return best ? best->layer : kNoTerrainLayer;
    };
    std::size_t first = strongest(kNoTerrainLayer);
    if (first == kNoTerrainLayer)
        first = 0;
    out.strongest = out.base = first;
    const std::size_t second = strongest(first);
    if (second == kNoTerrainLayer)
        return out;
    out.base = std::min(first, second);
    out.top = std::max(first, second);
    for (std::size_t c = 0; c < 3; ++c)
    {
        const auto &w = corners[c];
        double total = 0;
        for (const auto &share : w.shares())
            if (share.layer < layers)
                total += std::max(0.f, share.weight);
        const double pair = std::max(0.f, w[out.base]) + std::max(0.f, w[out.top]);
        out.top_weight[c] = pair > 0 ? float(std::max(0.f, w[out.top]) / pair) : 0.f;
        if (total > 0)
            out.dropped = std::max(out.dropped, float((total - pair) / total));
    }
    return out;
}
std::array<std::size_t, std::tuple_size_v<TerrainDrawWeights>> terrain_layer_order(const TerrainTriangleLayers &pair,
                                                                                   std::size_t layers)
{
    std::array<std::size_t, std::tuple_size_v<TerrainDrawWeights>> order;
    order.fill(kNoTerrainLayer);
    if (pair.top == kNoTerrainLayer)
    {
        order[0] = pair.strongest;
        return order;
    }
    order[0] = pair.top;
    order[1] = pair.base;
    std::size_t next = 2;
    for (std::size_t l = 0; l < layers && next < order.size(); ++l)
        if (l != pair.top && l != pair.base)
            order[next++] = l;
    return order;
}
TerrainDrawWeights terrain_layer_vertex_weights(const TerrainTriangleLayers &pair, const TerrainLayerWeights &painted,
                                                std::size_t corner, std::size_t layers)
{
    TerrainDrawWeights out{};
    if (pair.top == kNoTerrainLayer)
    {
        out[0] = 1;
        return out;
    }
    const auto order = terrain_layer_order(pair, layers);
    const float sum = std::max(0.f, painted[pair.top]) + std::max(0.f, painted[pair.base]);
    out[0] = pair.top_weight[corner];
    if (sum > 0)
        out[1] = std::max(0.f, painted[pair.base]) / sum;
    bool rest = false;
    for (const auto &share : painted.shares())
        if (share.weight > 0 && share.layer < layers && share.layer != pair.top && share.layer != pair.base)
        {
            const auto place = std::find(order.begin() + 2, order.end() - 1, std::size_t(share.layer)) - order.begin();
            out[place] += share.weight / (sum > 0 ? sum : 1.f);
            rest = true;
        }
    if (!(sum > 0) && !rest)
        out[1] = 1; // an unpainted corner shows the base layer, as COLOR.a 0 does
    return out;
}

namespace
{
struct Variable
{
    unsigned offset{}, size{};
};
struct Reflection
{
    bool ok{};
    std::map<std::string, unsigned> textures; // reflected PS texture name -> bind point (= MATL texture slot)
    std::string buffer;                        // the material constant buffer
    std::map<std::string, Variable> constants; // its variables
    // Every named part of that buffer: its variables, and the names other shaders give to parts of them (see
    // name_fields). A shader can declare 2 values as 1 variable that another shader declares apart.
    std::map<std::string, Variable> fields;
    struct Uv
    {
        std::set<std::string, std::less<>> inputs;  // interpolants its UV is made from ("TEXCOORD0")
        std::set<std::string, std::less<>> records; // material UV transforms it passes through ("c_uv1")
    };
    std::map<unsigned, Uv> uvs; // by texture bind point
    // How each texture reaches the shader's results (reflect_reach). A scale is 1 float of the material constant
    // buffer, by its index; at 0 it takes the texture out of the result.
    struct Reach
    {
        bool known{};
        std::map<unsigned, std::set<int>> scales;   // by texture: the scale on each way to a result; -1: none
        std::map<int, std::set<unsigned>> scaled;   // by scale: every texture in the values it multiplies
        std::set<int> shared;                       // constants that also do more than scale textures
    } reach;
};
// The parts of a material UV transform, named "<record><part>" (c_uv1RotScaleX): float2 each, with the identity.
struct UvPart
{
    std::string_view name;
    std::array<float, 2> identity;
};
constexpr std::array<UvPart, 3> uv_parts{{{"RotScaleX", {1, 0}}, {"RotScaleY", {0, 1}}, {"Translate", {0, 0}}}};
struct ShaderOperand
{
    std::string base, swizzle; // "r3" or "cb2[7]", "xyxx"
};
std::vector<ShaderOperand> shader_operands(std::string_view s)
{
    std::vector<ShaderOperand> out;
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
            while (!part.empty() && (part.front() == ' ' || part.front() == '-' || part.front() == '|'))
                part.remove_prefix(1);
            const auto dot = part.starts_with("l(") ? part.npos : part.rfind('.');
            ShaderOperand o{std::string(part.substr(0, dot)), {}};
            if (dot != part.npos)
            {
                const auto swizzle = part.substr(dot + 1);
                o.swizzle = swizzle.substr(0, swizzle.find_first_not_of("xyzw"));
            }
            out.push_back(std::move(o));
            from = i + 1;
        }
    }
    return out;
}
std::string disassemble(const Bytes &code)
{
    Microsoft::WRL::ComPtr<ID3DBlob> text;
    if (FAILED(D3DDisassemble(code.data(), code.size(), 0, nullptr, &text)))
        return {};
    return {static_cast<const char *>(text->GetBufferPointer()), text->GetBufferSize()};
}
struct ShaderLine
{
    std::string op; // without the resource description that follows a texture read
    std::vector<ShaderOperand> args;
};
std::vector<ShaderLine> shader_lines(std::string_view rest)
{
    std::vector<ShaderLine> out;
    while (!rest.empty())
    {
        const auto end = rest.find('\n');
        auto line = rest.substr(0, end);
        rest.remove_prefix(end == rest.npos ? rest.size() : end + 1);
        line.remove_prefix(std::min(line.find_first_not_of(' '), line.size()));
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r' || line.back() == '\0'))
            line.remove_suffix(1);
        if (line.empty() || line.starts_with("//") || line.starts_with("dcl_") || !std::isalpha(static_cast<unsigned char>(line[0])))
            continue;
        std::size_t space = 0;
        for (int depth = 0; space < line.size() && (depth || line[space] != ' '); ++space)
            depth += line[space] == '(' ? 1 : line[space] == ')' ? -1 : 0;
        ShaderLine l{std::string(line.substr(0, std::min(space, line.find('(')))), {}};
        if (space < line.size())
            l.args = shader_operands(line.substr(space + 1));
        out.push_back(std::move(l));
    }
    return out;
}
// Follows every texture through the shader to its results (outputs, discards, branches and the coordinates of other
// reads) and records which material constants scale it on the way. Whatever is not understood counts as unscaled.
void reflect_reach(std::string_view text, std::optional<unsigned> material_buffer, Reflection::Reach &out)
{
    using Taint = std::set<std::pair<unsigned, int>>; // texture, scale
    constexpr std::string_view axes = "xyzw";
    const auto lines = shader_lines(text);
    if (lines.empty())
        return;
    std::map<std::string, std::array<Taint, 4>, std::less<>> registers;
    const auto component = [&](const ShaderOperand &o, unsigned k) {
        return unsigned(axes.find(o.swizzle[std::min<std::size_t>(k, o.swizzle.size() - 1)]));
    };
    // Indexed registers (x0[r1.x + 2]) are 1 register.
    const auto storage = [](const std::string &base) { return base.starts_with('x') ? base.substr(0, base.find('[')) : base; };
    const auto taint = [&](const ShaderOperand &o, unsigned k) -> Taint {
        if (o.swizzle.empty())
            return {};
        const auto it = registers.find(storage(o.base));
        return it == registers.end() ? Taint{} : it->second[component(o, k)];
    };
    bool unclear = false;
    const auto material = "cb" + (material_buffer ? std::to_string(*material_buffer) : std::string("?")) + "[";
    const auto constant = [&](const ShaderOperand &o, unsigned k) -> int {
        if (!o.base.starts_with(material) || o.swizzle.empty())
            return -1;
        unsigned row = 0;
        const auto *from = o.base.data() + material.size(), *to = o.base.data() + o.base.size() - 1;
        if (const auto parsed = std::from_chars(from, to, row); parsed.ec != std::errc{} || parsed.ptr != to)
        {
            unclear = true; // an indexed read can reach any constant
            return -1;
        }
        return int(row * 4 + component(o, k));
    };
    const auto unscaled = [](const Taint &from) {
        Taint made;
        for (const auto &[texture, scale] : from)
            made.insert({texture, -1});
        return made;
    };
    const auto reaches = [&](const Taint &from) {
        for (const auto &[texture, scale] : from)
            out.scales[texture].insert(scale);
    };
    // The values an instruction combines without scaling: a constant among them does more than scale.
    const auto plain = [&](const ShaderOperand &o, unsigned k) {
        if (const auto c = constant(o, k); c >= 0)
            out.shared.insert(c);
        return taint(o, k);
    };
    const auto product = [&](const ShaderOperand &a, const ShaderOperand &b, unsigned k) {
        const int ca = constant(a, k), cb = constant(b, k);
        auto made = taint(a, k), other = taint(b, k);
        const auto scale = ca >= 0 ? ca : cb;
        made.merge(other);
        if ((ca >= 0) == (cb >= 0) || made.empty())
        {
            for (const auto c : {ca, cb})
                if (c >= 0)
                    out.shared.insert(c);
            return made;
        }
        Taint scaled;
        for (const auto &[texture, held] : made)
        {
            out.scaled[scale].insert(texture);
            scaled.insert({texture, held < 0 ? scale : held});
        }
        return scaled;
    };
    std::vector<std::pair<std::size_t, bool>> loops; // first line, and whether a pass through it changed anything
    unsigned depth = 0;
    const auto write = [&](const ShaderOperand &to, const std::array<Taint, 4> &made) {
        if (to.base.starts_with("null"))
            return;
        if (!to.base.starts_with('r') && !to.base.starts_with('x'))
        {
            for (const auto &one : made)
                reaches(one);
            return;
        }
        auto &held = registers[storage(to.base)];
        for (const char c : to.swizzle)
        {
            const auto k = axes.find(c);
            if (!depth && to.base.starts_with('r'))
            {
                held[k] = made[k];
                continue;
            }
            // Written on some ways through the shader only.
            const auto before = held[k].size();
            held[k].insert(made[k].begin(), made[k].end());
            if (held[k].size() != before)
                for (auto &loop : loops)
                    loop.second = true;
        }
    };
    for (std::size_t n = 0; n < lines.size(); ++n)
    {
        const auto &[full, args] = lines[n];
        const auto op = full.substr(0, full.find('_'));
        if (op == "loop")
        {
            loops.push_back({n, false});
            ++depth;
            continue;
        }
        if (op == "endloop")
        {
            if (loops.empty() || !depth)
                return;
            if (loops.back().second)
            {
                loops.back().second = false;
                n = loops.back().first;
                continue;
            }
            loops.pop_back();
            --depth;
            continue;
        }
        if (op == "endif" || op == "endswitch")
        {
            if (!depth)
                return;
            --depth;
            continue;
        }
        const bool opens = op == "if" || op == "switch";
        if (opens || op == "breakc" || op == "continuec" || op == "retc" || op == "discard")
        {
            for (const auto &o : args)
                for (unsigned k = 0; k < o.swizzle.size(); ++k)
                    reaches(plain(o, k));
            depth += opens;
            continue;
        }
        if (op == "call" || op == "callc" || op == "label" || op == "fcall")
            return; // subroutines: not followed
        if (args.size() < 2)
            continue;
        std::array<Taint, 4> made;
        if (full.starts_with("sample") || full.starts_with("gather4") || full.starts_with("ld") ||
            op == "resinfo" || op == "lod" || op == "bufinfo" || op == "sampleinfo")
        {
            std::optional<unsigned> texture;
            for (std::size_t i = 1; i < args.size(); ++i)
            {
                const auto &o = args[i];
                if (!texture && o.base.size() > 1 && o.base[0] == 't' &&
                    std::isdigit(static_cast<unsigned char>(o.base[1])))
                    texture = unsigned(std::strtoul(o.base.c_str() + 1, nullptr, 10));
                else
                    for (unsigned k = 0; k < o.swizzle.size(); ++k)
                        reaches(plain(o, k));
            }
            if (texture)
                for (auto &one : made)
                    one.emplace(*texture, -1);
            write(args[0], made);
            continue;
        }
        if (op == "sincos" || op == "swapc" || op == "udiv" || op == "umul" || op == "imul" || op == "uaddc" ||
            op == "usubb")
        {
            for (std::size_t i = 2; i < args.size(); ++i)
                for (unsigned k = 0; k < 4; ++k)
                    for (auto &one : made)
                        one.merge(unscaled(plain(args[i], k)));
            write(args[0], made);
            write(args[1], made);
            continue;
        }
        const unsigned dots = op == "dp2" ? 2 : op == "dp3" ? 3 : op == "dp4" ? 4 : 0;
        for (const char c : args[0].swizzle.empty() ? std::string_view("x") : std::string_view(args[0].swizzle))
        {
            const auto k = unsigned(axes.find(c));
            auto &to = made[k];
            if ((op == "mul" && args.size() == 3) || (op == "mad" && args.size() == 4))
            {
                to = product(args[1], args[2], k);
                if (args.size() == 4)
                    to.merge(plain(args[3], k));
                continue;
            }
            for (std::size_t i = 1; i < args.size(); ++i)
                for (unsigned j = dots ? 0 : k, last = dots ? dots : k + 1; j < last; ++j)
                {
                    auto from = plain(args[i], j);
                    // At 0 these have no usable result, so a scale of 0 does not take the texture out.
                    if (op == "rcp" || op == "rsq" || op == "log" || (op == "div" && i == 2))
                        from = unscaled(from);
                    to.merge(from);
                }
        }
        write(args[0], made);
    }
    out.known = !unclear;
}
// What the UV of each sampled texture is made from, followed through the shader's arithmetic. A texture read ends the
// trail: a UV bent by a texture's colour still belongs to the UV that was bent.
void reflect_uvs(std::string_view rest, ID3D11ShaderReflection *reflection, const D3D11_SHADER_DESC &desc, Reflection &r)
{
    if (rest.empty())
        return;
    using Origins = std::map<std::string, std::array<Reflection::Uv, 4>, std::less<>>;
    Origins registers;
    constexpr std::string_view axes = "xyzw";
    for (unsigned i = 0; i < desc.InputParameters; ++i)
    {
        D3D11_SIGNATURE_PARAMETER_DESC d{};
        if (FAILED(reflection->GetInputParameterDesc(i, &d)) || !d.SemanticName)
            continue;
        for (unsigned k = 0; k < 4; ++k)
            if (d.Mask >> k & 1)
                registers["v" + std::to_string(d.Register)][k].inputs = {d.SemanticName +
                                                                         std::to_string(d.SemanticIndex)};
    }
    for (unsigned i = 0; i < desc.BoundResources; ++i)
    {
        D3D11_SHADER_INPUT_BIND_DESC bind{};
        if (FAILED(reflection->GetResourceBindingDesc(i, &bind)) || bind.Type != D3D_SIT_CBUFFER || !bind.Name ||
            !material_constant_buffer(lower(bind.Name)))
            continue;
        for (const auto &[name, variable] : r.constants)
            for (const auto &part : uv_parts)
                if (name.ends_with(part.name) && variable.size == sizeof(part.identity))
                    for (unsigned at = variable.offset; at < variable.offset + variable.size; at += 4)
                        registers["cb" + std::to_string(bind.BindPoint) + "[" + std::to_string(at / 16) + "]"]
                                 [at % 16 / 4]
                                     .records = {name.substr(0, name.size() - part.name.size())};
        break;
    }
    const auto add = [&](Reflection::Uv &to, const ShaderOperand &o, unsigned component) {
        const auto it = registers.find(o.base);
        if (it == registers.end() || o.swizzle.empty())
            return;
        const auto &from = it->second[axes.find(o.swizzle[std::min<std::size_t>(component, o.swizzle.size() - 1)])];
        to.inputs.insert(from.inputs.begin(), from.inputs.end());
        to.records.insert(from.records.begin(), from.records.end());
    };
    while (!rest.empty())
    {
        const auto end = rest.find('\n');
        auto line = rest.substr(0, end);
        rest.remove_prefix(end == rest.npos ? rest.size() : end + 1);
        line.remove_prefix(std::min(line.find_first_not_of(' '), line.size()));
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r' || line.back() == '\0'))
            line.remove_suffix(1);
        const auto space = line.find(' ');
        if (space == line.npos || line.starts_with("//") || line.starts_with("dcl_"))
            continue;
        const auto op = line.substr(0, space);
        const auto args = shader_operands(line.substr(space + 1));
        if (args.size() < 2 || args.front().swizzle.empty() || !args.front().base.starts_with('r'))
            continue;
        std::array<Reflection::Uv, 4> made;
        if (op.starts_with("sample") || op.starts_with("gather4") || op.starts_with("ld"))
        {
            for (std::size_t i = 2; i < args.size(); ++i)
                if (args[i].base.size() > 1 && args[i].base[0] == 't' && !args[i].swizzle.empty())
                {
                    auto &uv = r.uvs[unsigned(std::strtoul(args[i].base.c_str() + 1, nullptr, 10))];
                    add(uv, args[1], 0);
                    add(uv, args[1], 1);
                    break;
                }
        }
        else
        {
            const unsigned dots = op.size() > 2 && op.starts_with("dp") && op[2] >= '2' && op[2] <= '4' ? op[2] - '0' : 0;
            for (const char c : args.front().swizzle)
            {
                const auto k = unsigned(axes.find(c));
                // A select's condition decides which value is taken, not what it is made from.
                for (std::size_t i = op.starts_with("movc") ? 2 : 1; i < args.size(); ++i)
                    for (unsigned n = dots ? 0 : k, last = dots ? dots : k + 1; n < last; ++n)
                        add(made[k], args[i], n);
            }
        }
        auto &to = registers[args.front().base];
        for (const char c : args.front().swizzle)
            to[axes.find(c)] = std::move(made[axes.find(c)]);
    }
}
// owner: the package whose material draws with the shader set (its copy can bind textures to other slots).
Reflection reflect(std::span<const Package> loaded, std::uint64_t shader_set, const Package *owner = nullptr)
{
    Reflection r;
    try
    {
        const auto code = native_pixel_shader_code(loaded, shader_set, owner);
        if (code.empty())
            return r;
        Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
        D3D11_SHADER_DESC desc{};
        if (FAILED(D3DReflect(code.data(), code.size(), __uuidof(ID3D11ShaderReflection),
                              reinterpret_cast<void **>(reflection.GetAddressOf()))) ||
            FAILED(reflection->GetDesc(&desc)))
            return r;
        for (unsigned i = 0; i < desc.BoundResources; ++i)
        {
            D3D11_SHADER_INPUT_BIND_DESC bind{};
            if (SUCCEEDED(reflection->GetResourceBindingDesc(i, &bind)) && bind.Type == D3D_SIT_TEXTURE && bind.Name &&
                bind.BindCount == 1)
                r.textures.emplace(bind.Name, bind.BindPoint);
        }
        for (unsigned i = 0; i < desc.ConstantBuffers; ++i)
        {
            auto *buffer = reflection->GetConstantBufferByIndex(i);
            D3D11_SHADER_BUFFER_DESC bd{};
            if (!buffer || FAILED(buffer->GetDesc(&bd)) || !bd.Name || !material_constant_buffer(lower(bd.Name)))
                continue;
            r.buffer = bd.Name;
            for (unsigned v = 0; v < bd.Variables; ++v)
            {
                D3D11_SHADER_VARIABLE_DESC vd{};
                if (SUCCEEDED(buffer->GetVariableByIndex(v)->GetDesc(&vd)) && vd.Name)
                    r.constants.emplace(vd.Name, Variable{vd.StartOffset, vd.Size});
            }
            break;
        }
        const auto text = disassemble(code);
        reflect_uvs(text, reflection.Get(), desc, r);
        std::optional<unsigned> buffer;
        for (unsigned i = 0; i < desc.BoundResources && !buffer; ++i)
        {
            D3D11_SHADER_INPUT_BIND_DESC bind{};
            if (SUCCEEDED(reflection->GetResourceBindingDesc(i, &bind)) && bind.Type == D3D_SIT_CBUFFER && bind.Name &&
                r.buffer == bind.Name)
                buffer = bind.BindPoint;
        }
        reflect_reach(text, buffer, r.reach);
        r.ok = true;
    }
    catch (const std::exception &)
    {
    }
    return r;
}
constexpr std::string_view numbered_second_layer = "_L1_";
// Respawn shaders name a material's second layer "<role>2<suffix>" beside its first-layer "<role>...<suffix>"
// (albedo2Texture / albedoTexture, spec2Texture / specularTexture). Returns the unique first-layer name among
// `names` that a second-layer name stands for, or empty when it is not a second-layer name. Constants number their
// layers instead: c_L1_albedoTint is the second layer's c_L0_albedoTint.
template <class Names> std::string first_layer_name(const std::string &second, const Names &names)
{
    if (const auto at = second.find(numbered_second_layer); at != second.npos)
    {
        auto first = second;
        first[at + 2] = '0';
        if (names.contains(first))
            return first;
    }
    for (std::size_t i = 1; i < second.size(); ++i)
    {
        if (second[i] != '2' || !std::isalpha(static_cast<unsigned char>(second[i - 1])) ||
            (i + 1 < second.size() && std::isdigit(static_cast<unsigned char>(second[i + 1]))))
            continue;
        const auto prefix = second.substr(0, i), suffix = second.substr(i + 1);
        std::string found;
        std::size_t matches = 0;
        for (const auto &[name, value] : names)
        {
            (void)value;
            if (name != second && name.find('2') == std::string::npos &&
                name.size() >= prefix.size() + suffix.size() && name.starts_with(prefix) && name.ends_with(suffix))
            {
                found = name;
                ++matches;
            }
        }
        if (matches == 1)
            return found;
    }
    return {};
}
// The variables of each material constant buffer, by buffer name, as every shader read so far declares them. A name
// that 2 shaders place differently means nothing across shaders and has size 0.
using Layouts = std::map<std::string, std::map<std::string, Variable>>;
void add_layout(Layouts &layouts, const Reflection &r)
{
    if (r.buffer.empty())
        return;
    auto &names = layouts[r.buffer];
    for (const auto &[name, variable] : r.constants)
        if (const auto [it, added] = names.emplace(name, variable);
            !added && (it->second.offset != variable.offset || it->second.size != variable.size))
            it->second = {};
}
// The names a shader's constant buffer answers to: its own, and those other shaders use for parts it holds under
// another name ("c_L0_perfGlossAndL1_albedoTint" is c_L0_perfGloss and c_L1_albedoTint in 1 variable).
void name_fields(const Layouts &layouts, Reflection &r)
{
    r.fields = r.constants;
    const auto layout = layouts.find(r.buffer);
    if (layout == layouts.end())
        return;
    std::set<unsigned> held; // bytes whose meaning is the same in every shader
    for (const auto &[name, variable] : r.constants)
        if (const auto it = layout->second.find(name); it != layout->second.end() && it->second.size)
            for (unsigned at = 0; at < variable.size; ++at)
                held.insert(variable.offset + at);
    for (const auto &[name, variable] : layout->second)
    {
        bool all = variable.size;
        for (unsigned at = 0; all && at < variable.size; ++at)
            all = held.contains(variable.offset + at);
        if (all)
            r.fields.emplace(name, variable);
    }
}
// Whether a material with these constants shows nothing of a texture its shader reads.
bool scaled_out(const Reflection &r, const Bytes &constants, unsigned texture)
{
    if (!r.reach.known)
        return false;
    const auto it = r.reach.scales.find(texture);
    return it == r.reach.scales.end() || std::all_of(it->second.begin(), it->second.end(), [&](int scale) {
               float value = 1;
               if (scale >= 0 && (std::size_t(scale) + 1) * sizeof(value) <= constants.size())
                   std::memcpy(&value, constants.data() + std::size_t(scale) * sizeof(value), sizeof(value));
               return value == 0;
           });
}
struct Source
{
    std::size_t package{}, asset{};
    MaterialPreviewInfo info;
    const Reflection *reflection{};
};
struct Candidate
{
    Source source;
};
// The blend-capable materials of a loaded package set and the reflected shaders read so far. Built once per set, so
// asking for one more layer pair does not read every loaded material again.
struct Templates
{
    std::mutex mutex; // held while a pair is generated from it
    bool scanned{};
    std::vector<Candidate> candidates;
    // By providing package and shader set; nodes stay in place: Source points at them.
    std::map<std::pair<std::size_t, std::uint64_t>, Reflection> reflections;
    Layouts layouts;
};
std::shared_ptr<Templates> templates_of(const std::shared_ptr<const LoadedGuidIndex> &index)
{
    static std::mutex mutex;
    static std::vector<std::pair<std::weak_ptr<const LoadedGuidIndex>, std::shared_ptr<Templates>>> sets;
    std::lock_guard lock(mutex);
    std::erase_if(sets, [](const auto &set) { return set.first.expired(); });
    for (const auto &set : sets)
        if (set.first.lock() == index)
            return set.second;
    return sets.emplace_back(index, std::make_shared<Templates>()).second;
}
} // namespace

bool synthesize_terrain_blend_materials(std::span<const Package> loaded, std::string_view map_name,
                                        std::span<const std::array<std::string, 2>> pairs,
                                        std::span<const std::array<std::uint64_t, 2>> layer_guids,
                                        TerrainBlendSynthesis &out, std::string &error, const std::atomic_bool *cancel)
{
    error.clear();
    out = {};
    try
    {
        if (pairs.size() != layer_guids.size())
            throw Error("Terrain blend pairs and layer materials differ in count");
        if (pairs.empty())
            return true;
        const auto index = loaded_guid_index(loaded);
        const auto templates = templates_of(index);
        std::lock_guard templates_lock(templates->mutex);
        auto &reflections = templates->reflections;
        // The package whose copy of a shader set the materials of `owner` draw with; SIZE_MAX when none is loaded.
        auto shader_package = [&](std::uint64_t shader_set, std::size_t owner) {
            const auto refs = index->find(shader_set);
            const auto chosen = dependency_provider(loaded, refs, owner);
            return chosen == SIZE_MAX ? SIZE_MAX : refs[chosen].first;
        };
        auto reflection = [&](std::uint64_t shader_set, std::size_t owner) -> const Reflection & {
            const auto package = shader_package(shader_set, owner);
            const std::pair key{package, shader_set};
            auto it = reflections.find(key);
            if (it == reflections.end())
            {
                it = reflections
                         .emplace(key, reflect(loaded, shader_set, package == SIZE_MAX ? nullptr : &loaded[package]))
                         .first;
                if (templates->scanned)
                    name_fields(templates->layouts, it->second);
            }
            return it->second;
        };
        auto cancelled = [&] {
            if (cancel && cancel->load())
                throw Error("Terrain blend material generation cancelled");
        };
        // Blend-capable templates, from data: opaque world materials that draw by themselves and
        // whose pixel shader takes a second layer.
        const auto world_suffix = map_material_names().world_suffix();
        auto &candidates = templates->candidates;
        if (!templates->scanned)
            candidates.clear(); // an earlier scan was cancelled
        // The scan reads every loaded material and reflects the pixel shader of each opaque world material. Both only
        // read the packages, so the materials are read on all workers and so are the shaders they name; the candidates
        // are then listed in package and asset order, as when each was read after the one before.
        if (!templates->scanned)
        {
            struct Read
            {
                std::size_t package{}, asset{};
                std::optional<MaterialPreviewInfo> info; // set for an opaque world material that draws by itself
            };
            std::vector<Read> read;
            for (std::size_t pi = 0; pi < loaded.size(); ++pi)
            {
                cancelled();
                if (loaded[pi].format != "rpak")
                    continue;
                for (std::size_t ai = 0; ai < loaded[pi].assets.size(); ++ai)
                {
                    const auto &a = loaded[pi].assets[ai];
                    if (a.type != "matl")
                        continue;
                    const auto refs = index->find(a.guid);
                    const auto chosen = canonical_provider(loaded, refs);
                    if (chosen == SIZE_MAX || refs[chosen] != LoadedGuidIndex::Ref{pi, ai})
                        continue;
                    read.push_back({pi, ai, std::nullopt});
                }
            }
            ParallelOptions scanning;
            scanning.cancel = cancel;
            // A scan that did not run every job is not one to keep.
            const auto whole = [&](const ParallelStats &stats) {
                cancelled();
                if (stats.completed != stats.jobs)
                    throw Error("Terrain blend material generation cancelled");
            };
            whole(map_parallel_for(read.size(), scanning, [&](std::size_t i) {
                const auto &owner = loaded[read[i].package];
                MaterialPreviewInfo info;
                try
                {
                    info = material_preview_info(owner, owner.assets[read[i].asset]);
                }
                catch (const std::exception &)
                {
                    return;
                }
                if ("_" + info.shader_family != world_suffix || !info.shader_set || info.uber.empty() ||
                    info.textures.empty() || info.render_states.empty())
                    return;
                const auto &state = info.render_states.front();
                if (((state.blend_states[0] >> 1) & 1) || (state.rasterizer_flags & kMaterialRasterizerDepthBias) ||
                    !material_draws_alone(info))
                    return;
                read[i].info = std::move(info);
            }));
            // Each shader once, under the key reflection() keeps it by.
            std::vector<std::pair<std::size_t, std::uint64_t>> unread;
            std::set<std::pair<std::size_t, std::uint64_t>> asked;
            for (const auto &material : read)
                if (material.info)
                {
                    const std::pair key{shader_package(material.info->shader_set, material.package),
                                        material.info->shader_set};
                    if (!reflections.contains(key) && asked.insert(key).second)
                        unread.push_back(key);
                }
            std::vector<Reflection> reflected(unread.size());
            whole(map_parallel_for(unread.size(), scanning, [&](std::size_t i) {
                const auto package = unread[i].first;
                reflected[i] = reflect(loaded, unread[i].second, package == SIZE_MAX ? nullptr : &loaded[package]);
            }));
            for (std::size_t i = 0; i < unread.size(); ++i)
                reflections.emplace(unread[i], std::move(reflected[i]));
            for (auto &material : read)
            {
                if (!material.info)
                    continue;
                auto &info = *material.info;
                const auto &r = reflection(info.shader_set, material.package);
                if (!r.ok)
                    continue;
                if (std::any_of(r.textures.begin(), r.textures.end(), [&](const auto &texture) {
                        return texture.second < info.textures.size() &&
                               !first_layer_name(texture.first, r.textures).empty();
                    }))
                    candidates.push_back({{material.package, material.asset, std::move(info), &r}});
            }
        }
        if (!templates->scanned)
        {
            for (const auto &[key, r] : reflections)
                add_layout(templates->layouts, r);
            for (auto &[key, r] : reflections)
                name_fields(templates->layouts, r);
        }
        templates->scanned = true;
        auto layer_source = [&](std::uint64_t guid) {
            const auto refs = index->find(guid);
            const auto chosen = canonical_provider(loaded, refs);
            if (chosen == SIZE_MAX)
                throw Error("Layer material " + hex64(guid) + " is not loaded");
            Source s{refs[chosen].first, refs[chosen].second, {}, nullptr};
            s.info = material_preview_info(loaded, loaded[s.package], loaded[s.package].assets[s.asset]);
            s.reflection = &reflection(s.info.shader_set, s.package);
            if (!s.reflection->ok)
                throw Error("its pixel shader cannot be reflected");
            return s;
        };
        for (std::size_t pair = 0; pair < pairs.size(); ++pair)
        {
            cancelled();
            const auto label = "\"" + pairs[pair][0] + "\" + \"" + pairs[pair][1] + "\"";
            if (candidates.empty())
            {
                out.problems.push_back({pairs[pair], "No loaded game material has a two-layer world blend shader, so layers " +
                                       label + " cannot blend"});
                continue;
            }
            Source base, top;
            try
            {
                base = layer_source(layer_guids[pair][0]);
                top = layer_source(layer_guids[pair][1]);
            }
            catch (const std::exception &e)
            {
                out.problems.push_back({pairs[pair], "Layers " + label + " cannot blend: " + e.what()});
                continue;
            }
            // Template mapping and score: first-layer slots take the base layer's texture of the same reflected
            // name, second-layer slots the top layer's first-layer texture.
            struct Plan
            {
                const Candidate *candidate{};
                MapAssetMaterialPatch patch;
                std::size_t first{}, second{};
                std::size_t misplaced{}; // layer textures drawn with another UV transform than in their own material
                std::size_t foreign{};   // the template's own textures, which neither layer replaces
                // What makes the base layer (0) or the top layer (1) look different from its own material: textures
                // of it the template has no place for, and textures of the template that cannot be taken out.
                std::array<std::size_t, 2> wrong{};
                std::string unfit;       // why the template cannot draw these layers
            };
            // Both layers put into one material of a template (the template itself, or its colour pass).
            auto layered = [&](const Source &target) {
                Plan plan;
                plan.patch.material = loaded[target.package].assets[target.asset].guid;
                const auto &tex = target.info.textures;
                using Transform = std::array<std::array<float, 2>, uv_parts.size()>;
                Transform identity;
                for (std::size_t i = 0; i < uv_parts.size(); ++i)
                    identity[i] = uv_parts[i].identity;
                std::map<std::string, Transform> transforms; // template UV record -> the layers' own transform
                // The template must sample a layer's texture from the interpolant the layer's own shader uses: a
                // tiling made for the mesh UV means nothing at a world position, and the other way round.
                auto place = [&](unsigned slot, const Source &from, unsigned from_slot) {
                    const auto to_uv = target.reflection->uvs.find(slot);
                    const auto from_uv = from.reflection->uvs.find(from_slot);
                    if (to_uv == target.reflection->uvs.end() || from_uv == from.reflection->uvs.end() ||
                        to_uv->second.inputs.empty() || from_uv->second.inputs.empty())
                        return;
                    const auto &to = to_uv->second, &own = from_uv->second;
                    if (std::none_of(own.inputs.begin(), own.inputs.end(),
                                     [&](const auto &input) { return to.inputs.contains(input); }))
                    {
                        plan.unfit = "a blend shader maps texture " + std::to_string(slot) +
                                     " from other coordinates than the layer's own shader";
                        return;
                    }
                    if (to.records.size() > 1 || own.records.size() > 1)
                    {
                        plan.misplaced += to.records != own.records || to.inputs != own.inputs;
                        return;
                    }
                    Transform wanted = identity;
                    if (!own.records.empty())
                        for (std::size_t i = 0; i < uv_parts.size(); ++i)
                        {
                            const auto it =
                                from.reflection->constants.find(*own.records.begin() + std::string(uv_parts[i].name));
                            if (it != from.reflection->constants.end() && it->second.size == sizeof(wanted[i]) &&
                                it->second.offset + sizeof(wanted[i]) <= from.info.uber.size())
                                std::memcpy(wanted[i].data(), from.info.uber.data() + it->second.offset,
                                            sizeof(wanted[i]));
                        }
                    const bool placed = to.records.empty()
                                            ? wanted == identity
                                            : transforms.emplace(*to.records.begin(), wanted).first->second == wanted;
                    plan.misplaced += !placed || to.inputs != own.inputs;
                };
                std::map<unsigned, unsigned> foreign; // template slot -> the layer it shows on
                std::array<std::set<unsigned>, 2> placed; // slots of the layers' own materials
                for (const auto &[name, slot] : target.reflection->textures)
                {
                    if (slot >= tex.size())
                        continue;
                    std::uint64_t value = 0;
                    auto first = first_layer_name(name, target.reflection->textures);
                    // A role the template has for its second layer only (detail2Texture without a detailTexture).
                    if (first.empty() && !base.reflection->textures.contains(name))
                        first = first_layer_name(name, top.reflection->textures);
                    if (!first.empty())
                    {
                        auto jt = top.reflection->textures.find(first);
                        if (jt != top.reflection->textures.end() && jt->second < top.info.textures.size() &&
                            (value = top.info.textures[jt->second]))
                        {
                            ++plan.second;
                            placed[1].insert(jt->second);
                            place(slot, top, jt->second);
                        }
                    }
                    else if (auto it = base.reflection->textures.find(name); it != base.reflection->textures.end())
                    {
                        if (it->second < base.info.textures.size() && (value = base.info.textures[it->second]))
                        {
                            ++plan.first;
                            placed[0].insert(it->second);
                            place(slot, base, it->second);
                        }
                    }
                    if (!value && tex[slot])
                    {
                        ++plan.foreign;
                        foreign.emplace(slot, first.empty() ? 0u : 1u);
                    }
                    if (value && value != tex[slot])
                        plan.patch.textures.push_back({slot, value});
                }
                if (!plan.first || !plan.second || !plan.unfit.empty())
                    return plan;
                for (unsigned layer = 0; layer < 2; ++layer)
                {
                    const auto &own = layer ? top : base;
                    for (const auto &[name, slot] : own.reflection->textures)
                        plan.wrong[layer] += slot < own.info.textures.size() && own.info.textures[slot] &&
                                             !placed[layer].contains(slot) &&
                                             !scaled_out(*own.reflection, own.info.uber, slot);
                }
                // Constants by reflected name: base layer's values for its names, top layer's for second-layer names.
                Bytes constants = target.info.uber;
                bool changed = false;
                auto copy = [&](const Variable &to, const Source &from, const std::string &name) {
                    auto it = from.reflection->fields.find(name);
                    if (it == from.reflection->fields.end() || it->second.size != to.size ||
                        it->second.offset + std::size_t(to.size) > from.info.uber.size() ||
                        to.offset + std::size_t(to.size) > constants.size())
                        return false;
                    std::copy_n(from.info.uber.begin() + it->second.offset, to.size, constants.begin() + to.offset);
                    changed = true;
                    return true;
                };
                // A variable can hold parts of both layers, so the larger ones come first and their parts replace them.
                std::vector<std::pair<std::string, Variable>> fields(target.reflection->fields.begin(),
                                                                     target.reflection->fields.end());
                std::stable_sort(fields.begin(), fields.end(), [&](const auto &a, const auto &b) {
                    if (a.second.size != b.second.size)
                        return a.second.size > b.second.size;
                    return !target.reflection->constants.contains(a.first) &&
                           target.reflection->constants.contains(b.first);
                });
                for (const auto &[name, variable] : fields)
                {
                    auto first = target.reflection->constants.contains(name)
                                     ? first_layer_name(name, target.reflection->constants)
                                     : std::string();
                    if (first.empty() && name.find(numbered_second_layer) != name.npos)
                        first = first_layer_name(name, target.reflection->fields);
                    if (first.empty())
                        copy(variable, base, name);
                    else if (!copy(variable, top, first) &&
                             variable.offset + std::size_t(variable.size) <= constants.size())
                        // Not a value of the base layer either: the larger variable may have brought that in.
                        std::copy_n(target.info.uber.begin() + variable.offset, variable.size,
                                    constants.begin() + variable.offset);
                }
                // Each UV transform of the template carries the one its layer textures have in their own material.
                for (const auto &[record, values] : transforms)
                    for (std::size_t i = 0; i < uv_parts.size(); ++i)
                        if (auto it = target.reflection->constants.find(record + std::string(uv_parts[i].name));
                            it != target.reflection->constants.end() && it->second.size == sizeof(values[i]) &&
                            it->second.offset + sizeof(values[i]) <= constants.size())
                        {
                            std::memcpy(constants.data() + it->second.offset, values[i].data(), sizeof(values[i]));
                            changed = true;
                        }
                // The game's weight is saturate(ramp * (mask - 1) + COLOR.a * (1 + ramp)): ramp 0 makes it exactly
                // the painted amount. The template's ramp and mask belong to its own two textures.
                for (const auto &[name, variable] : target.reflection->fields)
                    if (lower(name).ends_with("layerblendramp") && variable.size == sizeof(float) &&
                        variable.offset + sizeof(float) <= constants.size())
                    {
                        std::fill_n(constants.begin() + variable.offset, sizeof(float), std::uint8_t(0));
                        changed = true;
                    }
                // The template's own textures belong to another surface (its glow map, its distortion): each is scaled
                // to nothing where the shader has a scale for it that touches no texture of the layers.
                const auto &reach = target.reflection->reach;
                for (const auto &[slot, layer] : foreign)
                {
                    if (scaled_out(*target.reflection, constants, slot))
                        continue;
                    const auto ways = reach.scales.find(slot);
                    const bool removable =
                        reach.known && ways != reach.scales.end() &&
                        std::all_of(ways->second.begin(), ways->second.end(), [&](int scale) {
                            if (scale < 0 || reach.shared.contains(scale) ||
                                (std::size_t(scale) + 1) * sizeof(float) > constants.size())
                                return false;
                            const auto &with = reach.scaled.at(scale);
                            return std::all_of(with.begin(), with.end(),
                                               [&](unsigned texture) { return foreign.contains(texture); });
                        });
                    if (!removable)
                    {
                        ++plan.wrong[layer];
                        continue;
                    }
                    for (const auto scale : ways->second)
                        std::fill_n(constants.begin() + std::ptrdiff_t(std::size_t(scale) * sizeof(float)),
                                    sizeof(float), std::uint8_t(0));
                    changed = true;
                }
                if (changed)
                    plan.patch.constants = std::move(constants);
                return plan;
            };
            std::vector<Plan> plans;
            std::string unfit;
            for (const auto &c : candidates)
            {
                auto plan = layered(c.source);
                plan.candidate = &c;
                if (!plan.unfit.empty())
                    unfit = plan.unfit;
                else if (plan.first && plan.second)
                    plans.push_back(std::move(plan));
            }
            std::stable_sort(plans.begin(), plans.end(), [](const Plan &a, const Plan &b) {
                if (a.misplaced != b.misplaced)
                    return a.misplaced < b.misplaced;
                // Unpainted ground must look like the plain base material, then painted ground like the top one.
                if (a.wrong != b.wrong)
                    return a.wrong < b.wrong;
                // Wrong content on the surface: the template's own textures it still shows, and the layers' textures
                // it has no place for (their number is fixed, so placed ones count against it).
                const auto wrong = [](const Plan &p) {
                    return std::ptrdiff_t(p.foreign) - std::ptrdiff_t(p.first + p.second);
                };
                return wrong(a) < wrong(b);
            });
            std::string why = !plans.empty()  ? ""
                              : unfit.empty() ? "no loaded blend shader takes both layers' textures"
                                              : unfit;
            bool made = false;
            for (auto &plan : plans)
            {
                cancelled();
                const auto &c = *plan.candidate;
                const auto &tpl = loaded[c.source.package].assets[c.source.asset];
                MapAssetIsolationOptions options;
                options.map_name = std::string(map_name);
                options.identity_namespace =
                    std::string(map_name) + "/terrain-blend/" + pairs[pair][0] + "/" + pairs[pair][1];
                options.roots = {{c.source.package, tpl.guid}};
                options.material_patches = {std::move(plan.patch)};
                // The engine draws colour with the template's linked colour pass, so that one takes the same layers.
                if (const auto pass = c.source.info.pass_materials[unsigned(MaterialPass::colpass)];
                    pass && pass != tpl.guid)
                {
                    Plan colour;
                    std::size_t package = 0;
                    try
                    {
                        const auto source = layer_source(pass);
                        package = source.package;
                        colour = layered(source);
                    }
                    catch (const std::exception &e)
                    {
                        if (why.empty())
                            why = "the colour pass of " + tpl.name + " cannot be used: " + e.what();
                        continue;
                    }
                    if (!colour.first || !colour.second || !colour.unfit.empty())
                    {
                        if (why.empty())
                            why = "the colour pass of " + tpl.name + " does not take both layers" +
                                  (colour.unfit.empty() ? "" : ": " + colour.unfit);
                        continue;
                    }
                    options.roots.push_back({package, pass});
                    options.material_patches.push_back(std::move(colour.patch));
                }
                // Which copy of its shader set each root was read with. 1 package can only name 1 copy of a set.
                std::map<std::uint64_t, std::size_t> shaders;
                bool one_copy = true;
                for (const auto &root : options.roots)
                {
                    const auto refs = index->find(root.guid);
                    const auto at = std::find_if(refs.begin(), refs.end(),
                                                 [&](const auto &ref) { return ref.first == root.package_index; });
                    const auto set =
                        material_preview_info(loaded[root.package_index], loaded[at->first].assets[at->second]).shader_set;
                    const auto package = shader_package(set, root.package_index);
                    one_copy &= package != SIZE_MAX && shaders.emplace(set, package).first->second == package;
                }
                if (!one_copy)
                {
                    if (why.empty())
                        why = tpl.name + " and its colour pass use different copies of one shader set";
                    continue;
                }
                options.cancel = cancel;
                OutputFile file;
                std::vector<MapAssetPrivateIdentity> identities;
                std::string failure;
                if (!derive_map_asset_package(loaded, options, file, identities, failure) ||
                    identities.size() != options.roots.size())
                {
                    if (why.empty())
                        why = failure.empty() ? "the derived material has an unexpected asset set" : failure;
                    continue;
                }
                const auto drawn = std::find_if(identities.begin(), identities.end(),
                                                [&](const auto &x) { return x.source_guid == tpl.guid; });
                if (drawn == identities.end())
                {
                    if (why.empty())
                        why = "the derived material has an unexpected asset set";
                    continue;
                }
                out.packages.push_back(parse_normalized_rpak(fs::path(file.path), std::move(file.bytes)));
                for (const auto &[set, package] : shaders)
                    out.packages.back().dependency_origins.emplace_back(set, loaded[package].storage);
                out.materials.push_back(
                    {pairs[pair], drawn->private_guid, out.packages.size() - 1, tpl.name});
                made = true;
                break;
            }
            if (!made)
                out.problems.push_back({pairs[pair], "Layers " + label + " cannot blend: " + why});
        }
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
#include "map_skin_variants.inl"
