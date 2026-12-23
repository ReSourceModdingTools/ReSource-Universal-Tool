// Direction of a material's opacity over the vertex alpha (see shader_vertex_alpha.hpp).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <wrl/client.h>
#include "formats/shader_vertex_alpha.hpp"
#include <algorithm>
#include <array>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <map>
#include <string_view>
#include <utility>
#include <vector>
namespace rsr
{
namespace
{
// Bits: 1 rises with the alpha, 2 falls with it, both when it does either, 0 does not depend on it.
using Slope = unsigned;
constexpr Slope both = 3;
constexpr std::string_view axes = "xyzw";
constexpr Slope flipped(Slope s)
{
    return (s & 1) << 1 | s >> 1;
}
using Registers = std::map<std::string, std::array<Slope, 4>, std::less<>>;
using Signature = std::map<std::pair<std::string, unsigned>, std::pair<std::string, unsigned>>; // semantic: register, mask
struct Shader
{
    std::vector<std::string> lines;
    Signature inputs, outputs;
};
struct Operand
{
    std::string base, swizzle;
    std::vector<double> literal;
    bool negated{}, absolute{};
};
struct Value
{
    Slope slope{};
    bool negative{};
};
Shader read_shader(const Bytes &code, char output_register)
{
    Shader out;
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
    Microsoft::WRL::ComPtr<ID3DBlob> text;
    D3D11_SHADER_DESC desc{};
    if (FAILED(D3DReflect(code.data(), code.size(), __uuidof(ID3D11ShaderReflection),
                          reinterpret_cast<void **>(reflection.GetAddressOf()))) ||
        FAILED(reflection->GetDesc(&desc)) || FAILED(D3DDisassemble(code.data(), code.size(), 0, nullptr, &text)))
        throw Error("Shader bytecode could not be read");
    const auto add = [](Signature &to, const D3D11_SIGNATURE_PARAMETER_DESC &d, char kind) {
        if (d.SemanticName && d.Register != UINT_MAX)
            to[{lower(d.SemanticName), d.SemanticIndex}] = {kind + std::to_string(d.Register), d.Mask};
    };
    for (unsigned i = 0; i < desc.InputParameters; ++i)
        if (D3D11_SIGNATURE_PARAMETER_DESC d{}; SUCCEEDED(reflection->GetInputParameterDesc(i, &d)))
            add(out.inputs, d, 'v');
    for (unsigned i = 0; i < desc.OutputParameters; ++i)
        if (D3D11_SIGNATURE_PARAMETER_DESC d{}; SUCCEEDED(reflection->GetOutputParameterDesc(i, &d)))
            add(out.outputs, d, output_register);
    std::string_view rest(static_cast<const char *>(text->GetBufferPointer()), text->GetBufferSize());
    while (!rest.empty())
    {
        const auto end = rest.find('\n');
        auto line = rest.substr(0, end);
        rest.remove_prefix(end == rest.npos ? rest.size() : end + 1);
        line.remove_prefix(std::min(line.find_first_not_of(' '), line.size()));
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r' || line.back() == '\0'))
            line.remove_suffix(1);
        if (!line.empty() && !line.starts_with("//") && !line.starts_with("dcl_"))
            out.lines.emplace_back(line);
    }
    return out;
}
std::vector<Operand> operands(std::string_view text)
{
    std::vector<Operand> out;
    int depth = 0;
    std::size_t from = 0;
    for (std::size_t i = 0; i <= text.size(); ++i)
    {
        if (i < text.size() && (text[i] != ',' || depth))
        {
            depth += text[i] == '(' || text[i] == '[';
            depth -= text[i] == ')' || text[i] == ']';
            continue;
        }
        auto part = text.substr(from, i - from);
        from = i + 1;
        part.remove_prefix(std::min(part.find_first_not_of(' '), part.size()));
        Operand o;
        if (part.starts_with('-'))
            o.negated = true, part.remove_prefix(1);
        if (part.starts_with('|'))
            o.absolute = true, part.remove_prefix(1);
        if (part.ends_with('|'))
            part.remove_suffix(1);
        if (part.starts_with("l("))
        {
            const std::string values(part.substr(2));
            for (const char *at = values.c_str(); *at && *at != ')';)
            {
                char *next{};
                o.literal.push_back(std::strtod(at, &next));
                at = next == at ? at + 1 : next;
                while (*at && *at != ',' && *at != ')')
                    ++at;
                at += *at == ',';
            }
        }
        else if (const auto dot = part.rfind('.'); dot != part.npos)
        {
            o.base = part.substr(0, dot);
            o.swizzle = part.substr(dot + 1);
            if (o.swizzle.empty() || o.swizzle.find_first_not_of(axes) != o.swizzle.npos)
                o.swizzle.clear();
        }
        else
            o.base = part;
        out.push_back(std::move(o));
    }
    return out;
}
Value read_value(const Registers &registers, const Operand &o, std::size_t component)
{
    if (!o.literal.empty())
        return {0, (o.literal[std::min(component, o.literal.size() - 1)] < 0) != o.negated};
    Value v{0, o.negated};
    if (const auto it = registers.find(o.base); it != registers.end() && !o.swizzle.empty())
        v.slope = it->second[axes.find(o.swizzle[std::min(component, o.swizzle.size() - 1)])];
    if (o.absolute && v.slope)
        v.slope = both;
    if (o.negated)
        v.slope = flipped(v.slope);
    return v;
}
Slope product(const Value &a, const Value &b)
{
    return (b.negative ? flipped(a.slope) : a.slope) | (a.negative ? flipped(b.slope) : b.slope);
}
// The slope of 1 component of an instruction's result; args[0] is the destination.
Slope result(std::string_view op, const Registers &registers, const std::vector<Operand> &args, std::size_t component)
{
    const auto at = [&](std::size_t i) { return read_value(registers, args[i], component); };
    const auto any = [&](std::size_t first) {
        Slope s = 0;
        for (std::size_t i = first; i < args.size(); ++i)
            s |= at(i).slope;
        return s;
    };
    const auto is = [&](std::initializer_list<std::string_view> names) {
        return std::find(names.begin(), names.end(), op) != names.end();
    };
    if (is({"mov", "add", "max", "min", "sqrt", "exp", "log", "round_ni", "round_pi", "round_z", "round_ne"}))
        return any(1);
    if (op == "mul" && args.size() == 3)
        return product(at(1), at(2));
    if (op == "mad" && args.size() == 4)
        return product(at(1), at(2)) | at(3).slope;
    if (op == "div" && args.size() == 3)
        return product(at(1), {flipped(at(2).slope), at(2).negative});
    if (is({"rsq", "rcp"}))
        return flipped(at(1).slope);
    if (op == "movc" && args.size() == 4)
        return at(1).slope ? both : at(2).slope | at(3).slope;
    if (is({"dp2", "dp3", "dp4"}) && args.size() == 3)
    {
        Slope s = 0;
        for (std::size_t i = 0; i < std::size_t(op[2] - '0'); ++i)
            s |= product(read_value(registers, args[1], i), read_value(registers, args[2], i));
        return s;
    }
    // A texture or buffer read depends on every component of its address.
    if (op.starts_with("sample") || op.starts_with("gather") || op.starts_with("ld"))
    {
        for (std::size_t i = 1; i < args.size(); ++i)
            for (std::size_t k = 0; k < args[i].swizzle.size(); ++k)
                if (read_value(registers, args[i], k).slope)
                    return both;
        return 0;
    }
    return any(1) ? both : 0; // comparisons, bit and integer work: no direction to follow
}
void run(const Shader &shader, Registers &registers)
{
    struct Loop
    {
        std::size_t start;
        Registers before;
    };
    std::vector<Loop> loops;
    int conditional = 0;
    for (std::size_t n = 0; n < shader.lines.size(); ++n)
    {
        const std::string_view line = shader.lines[n];
        // Resource types in brackets belong to the instruction: ld_structured_indexable(structured_buffer, stride=16)
        std::size_t space = 0;
        for (int depth = 0; space < line.size() && (depth || line[space] != ' '); ++space)
            depth += (line[space] == '(') - (line[space] == ')');
        auto op = line.substr(0, space);
        if (op == "loop")
            loops.push_back({n, registers});
        if (op == "loop" || op == "switch" || op.starts_with("if_"))
            ++conditional;
        if (op == "endloop" && !loops.empty() && registers != loops.back().before)
        {
            // Values carried into the next pass: slopes only gain bits here, so this settles.
            loops.back().before = registers;
            n = loops.back().start;
            continue;
        }
        if (op == "endloop" && !loops.empty())
            loops.pop_back();
        if (op == "endloop" || op == "endswitch" || op == "endif")
            --conditional;
        if (space >= line.size())
            continue;
        auto rest = line.substr(space + 1);
        if (rest.starts_with("[precise"))
            rest.remove_prefix(std::min(rest.find(']') + 1, rest.size()));
        const auto args = operands(rest);
        if (args.size() < 2)
            continue;
        op = op.substr(0, op.find('('));
        if (op.ends_with("_sat"))
            op.remove_suffix(4);
        const auto two = {std::string_view("sincos"), std::string_view("udiv"),  std::string_view("umul"),
                          std::string_view("imul"),   std::string_view("swapc"), std::string_view("uaddc"),
                          std::string_view("usubb")};
        const std::size_t destinations = std::find(two.begin(), two.end(), op) != two.end() ? 2 : 1;
        std::vector<std::pair<std::string, std::array<Slope, 4>>> made;
        for (std::size_t d = 0; d < destinations; ++d)
        {
            const auto &to = args[d];
            if (to.swizzle.empty() || (to.base[0] != 'r' && to.base[0] != 'o' && to.base[0] != 'x'))
                continue;
            const auto held = registers.find(to.base);
            auto value = held == registers.end() ? std::array<Slope, 4>{} : held->second;
            for (const char c : to.swizzle)
            {
                const auto k = axes.find(c);
                Slope s = 0;
                if (destinations == 1)
                    s = result(op, registers, args, k);
                else
                    for (std::size_t i = destinations; i < args.size(); ++i)
                        s |= read_value(registers, args[i], k).slope ? both : 0;
                value[k] = s | (conditional > 0 ? value[k] : 0);
            }
            made.emplace_back(to.base, value);
        }
        for (auto &[base, value] : made)
            registers[base] = value;
    }
}
}
bool shader_discards(const Bytes &pixel_shader)
{
    if (pixel_shader.empty())
        return false;
    Microsoft::WRL::ComPtr<ID3DBlob> text;
    if (FAILED(D3DDisassemble(pixel_shader.data(), pixel_shader.size(), 0, nullptr, &text)))
        throw Error("Shader bytecode could not be read");
    return std::string_view(static_cast<const char *>(text->GetBufferPointer()), text->GetBufferSize())
               .find("discard") != std::string_view::npos;
}
namespace
{
// Follows values back through a shader to the instructions and constants that made them.
struct Origins
{
    struct Made
    {
        std::size_t line{}, component{};
        std::string_view op;
        std::vector<Operand> args; // empty: nothing in the shader wrote it
    };
    Shader shader;
    std::map<unsigned, std::string> buffers; // constant buffers by slot

    explicit Origins(const Bytes &code) : shader(read_shader(code, 'o'))
    {
        Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
        D3D11_SHADER_DESC desc{};
        if (FAILED(D3DReflect(code.data(), code.size(), __uuidof(ID3D11ShaderReflection),
                              reinterpret_cast<void **>(reflection.GetAddressOf()))) ||
            FAILED(reflection->GetDesc(&desc)))
            throw Error("Shader bytecode could not be read");
        for (unsigned i = 0; i < desc.BoundResources; ++i)
            if (D3D11_SHADER_INPUT_BIND_DESC bind{}; SUCCEEDED(reflection->GetResourceBindingDesc(i, &bind)) &&
                                                     bind.Type == D3D_SIT_CBUFFER && bind.Name)
                buffers.emplace(bind.BindPoint, lower(bind.Name));
    }
    static std::pair<std::string_view, std::vector<Operand>> split(std::string_view line)
    {
        std::size_t space = 0;
        for (int depth = 0; space < line.size() && (depth || line[space] != ' '); ++space)
            depth += (line[space] == '(') - (line[space] == ')');
        auto op = line.substr(0, space);
        op = op.substr(0, op.find('('));
        auto rest = space < line.size() ? line.substr(space + 1) : std::string_view{};
        if (rest.starts_with("[precise"))
            rest.remove_prefix(std::min(rest.find(']') + 1, rest.size()));
        return {op, operands(rest)};
    }
    static std::size_t axis(const Operand &o, std::size_t component)
    {
        return o.swizzle.empty() ? component : axes.find(o.swizzle[std::min(component, o.swizzle.size() - 1)]);
    }
    std::optional<ShaderFloat> constant(const Operand &o, std::size_t component) const
    {
        if (o.absolute)
            return std::nullopt;
        if (!o.literal.empty())
        {
            const auto value = float(o.literal[std::min(component, o.literal.size() - 1)]);
            return ShaderFloat{o.negated ? -value : value, {}, 0};
        }
        unsigned slot = 0, row = 0;
        if (o.negated || sscanf_s(o.base.c_str(), "cb%u[%u]", &slot, &row) != 2 || !buffers.contains(slot))
            return std::nullopt;
        return ShaderFloat{std::nullopt, buffers.at(slot), unsigned(row * 16 + axis(o, component) * 4)};
    }
    // The instruction before a line that wrote 1 component of a register.
    Made maker(const Operand &o, std::size_t component, std::size_t before) const
    {
        const auto name = axes[axis(o, component)];
        for (auto n = before; n-- > 0;)
        {
            auto [op, args] = split(shader.lines[n]);
            if (args.size() < 2 || args[0].base != o.base || args[0].swizzle.find(name) == std::string::npos)
                continue;
            return Made{n, axes.find(name), op, std::move(args)};
        }
        return Made{};
    }
};
}
std::vector<ShaderFloat> discard_references(const Bytes &pixel_shader)
{
    std::vector<ShaderFloat> out;
    if (!shader_discards(pixel_shader))
        return out;
    const Origins origins(pixel_shader);
    // drops: the pixel goes when the value is true, else when it is false.
    const auto follow = [&](auto &&self, const Operand &value, std::size_t component, std::size_t before,
                            bool drops) -> void {
        const auto made = origins.maker(value, component, before);
        if (made.args.empty())
            return;
        const auto k = made.component;
        if (made.args.size() == 3 && made.op == (drops ? "or" : "and"))
        {
            self(self, made.args[1], k, made.line, drops);
            self(self, made.args[2], k, made.line, drops);
            return;
        }
        if (made.args.size() != 3 || made.op != (drops ? "lt" : "ge"))
            return;
        auto limit = origins.constant(made.args[2], k);
        if (!limit || made.args[1].base.empty() || made.args[1].base[0] != 'r')
            return;
        if (limit->value && *limit->value == 0)
        {
            // clip(opacity - reference), alone or as the end of the product that makes the opacity
            const auto sum = origins.maker(made.args[1], k, made.line);
            if (!(sum.op == "add" && sum.args.size() == 3) && !(sum.op == "mad" && sum.args.size() == 4))
                return;
            for (std::size_t i = sum.op == "mad" ? 3 : 1; i < sum.args.size(); ++i)
            {
                auto taken = sum.args[i];
                taken.negated = !taken.negated;
                if (const auto reference = origins.constant(taken, sum.component))
                {
                    out.push_back(*reference);
                    return;
                }
            }
            return;
        }
        out.push_back(*limit);
    };
    for (std::size_t n = 0; n < origins.shader.lines.size(); ++n)
        if (const auto [op, args] = Origins::split(origins.shader.lines[n]); op.starts_with("discard") && args.size() == 1)
            follow(follow, args[0], 0, n, op.ends_with("_nz"));
    return out;
}
std::optional<std::array<TextureAxis, 2>> texture_placement(const Bytes &pixel_shader, unsigned texture_slot)
{
    const Origins origins(pixel_shader);
    const auto texture = "t" + std::to_string(texture_slot);
    // The product of the mesh coordinate a value contains, with the still constant added to it.
    const auto follow = [&](auto &&self, const Operand &value, std::size_t component, std::size_t before,
                            TextureAxis &out) -> bool {
        const auto made = origins.maker(value, component, before);
        const auto k = made.component;
        if (made.op == "dp2" && made.args.size() == 3)
            for (const std::size_t mesh : {1, 2})
            {
                const auto &uv = made.args[mesh], &row = made.args[3 - mesh];
                const auto x = origins.constant(row, 0), y = origins.constant(row, 1);
                if (uv.base.starts_with('v') && !uv.negated && Origins::axis(uv, 0) == 0 && Origins::axis(uv, 1) == 1 &&
                    x && y)
                {
                    out.scale = {*x, *y};
                    return true;
                }
            }
        if (made.op != "mov" && made.op != "add" && made.op != "mad")
            return false;
        // The last term first: a mad adds it to what usually is a small distortion.
        for (std::size_t i = made.args.size(); --i > 0;)
            if (made.args[i].base.starts_with('r') && !made.args[i].negated &&
                self(self, made.args[i], k, made.line, out))
            {
                if (made.op == "add")
                    if (const auto moved = origins.constant(made.args[3 - i], k))
                        out.offset = moved;
                return true;
            }
        return false;
    };
    for (std::size_t n = 0; n < origins.shader.lines.size(); ++n)
    {
        const auto [op, args] = Origins::split(origins.shader.lines[n]);
        if (!op.starts_with("sample") || args.size() < 3 || args[2].base != texture)
            continue;
        std::array<TextureAxis, 2> out;
        for (std::size_t k = 0; k < 2; ++k)
            if (!args[1].base.starts_with('r') || !follow(follow, args[1], k, n, out[k]))
                return std::nullopt;
        return out;
    }
    return std::nullopt;
}
VertexAlphaOpacity vertex_alpha_opacity(const Bytes &vertex_shader, const Bytes &pixel_shader)
{
    if (pixel_shader.empty())
        return VertexAlphaOpacity::Unused;
    const auto vertex = read_shader(vertex_shader, 'o'), pixel = read_shader(pixel_shader, 'o');
    const auto color = vertex.inputs.find({"color", 0});
    const auto target = pixel.outputs.find({"sv_target", 0});
    if (color == vertex.inputs.end() || target == pixel.outputs.end())
        return VertexAlphaOpacity::Unused;
    Registers registers;
    registers[color->second.first][3] = 1;
    run(vertex, registers);
    // Interpolants meet by semantic; 2 of them may share a register, each with its own components.
    Registers inputs;
    for (const auto &[semantic, to] : pixel.inputs)
        if (const auto from = vertex.outputs.find(semantic); from != vertex.outputs.end())
            if (const auto held = registers.find(from->second.first); held != registers.end())
            {
                std::array<unsigned, 4> source{};
                unsigned count = 0;
                for (unsigned k = 0; k < 4; ++k)
                    if (from->second.second >> k & 1)
                        source[count++] = k;
                for (unsigned k = 0, n = 0; k < 4 && n < count; ++k)
                    if (to.second >> k & 1)
                        inputs[to.first][k] = held->second[source[n++]];
            }
    run(pixel, inputs);
    const auto drawn = inputs.find(target->second.first);
    const Slope slope = drawn == inputs.end() ? 0 : drawn->second[3];
    return slope == 0   ? VertexAlphaOpacity::Unused
           : slope == 1 ? VertexAlphaOpacity::Rises
           : slope == 2 ? VertexAlphaOpacity::Falls
                        : VertexAlphaOpacity::Unknown;
}
}
