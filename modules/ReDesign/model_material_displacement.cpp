// Game VS vertex-displacement classifier (reflection + disassembly guards). Covers the S3
// displacement VS families F1..F4 (VS2/3/6/11/15 world noise with mesh-UV distortion, VS19 mesh-UV
// noise, VS21 world noise along the normal, VS22 world noise without vertex alpha). All read
// vertexDisplacementTexture at LOD 0, scale it by c_vertexDisplacementScale (and COLOR.a when the
// next instruction multiplies by it), and add it along the world direction stored in
// c_L0_transmittanceIntensityScaleAndVertexDisplacementDirection.yzw (or along the normal).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/model_material_displacement.hpp"
#include "formats/settings.hpp"
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <wrl/client.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace rsr
{
namespace
{
using Microsoft::WRL::ComPtr;
std::string lowered(std::string s)
{
    for (auto &c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
bool ends_with(const std::string &s, const char *tail)
{
    const std::string t(tail);
    return s.size() >= t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0;
}
std::string trim(const std::string &s)
{
    const auto a = s.find_first_not_of(" \t\r");
    if (a == std::string::npos)
        return {};
    return s.substr(a, s.find_last_not_of(" \t\r") - a + 1);
}
}

bool reflect_native_displacement(std::span<const std::uint8_t> code, NativeDisplacement &out, std::array<int, 3> &slots,
                                 std::string &why)
{
    out = {};
    slots = {-1, -1, -1};
    why.clear();
    ComPtr<ID3D11ShaderReflection> r;
    if (code.empty() || FAILED(D3DReflect(code.data(), code.size(), IID_PPV_ARGS(&r))))
    {
        why = "VS reflection failed";
        return false;
    }
    D3D11_SHADER_DESC sd{};
    if (FAILED(r->GetDesc(&sd)))
    {
        why = "VS description failed";
        return false;
    }
    if (sd.Version >> 16 != D3D11_SHVER_VERTEX_SHADER)
        return false;
    int uber_bind = -1;
    bool skinned = false;
    for (UINT i = 0; i < sd.BoundResources; ++i)
    {
        D3D11_SHADER_INPUT_BIND_DESC d{};
        if (FAILED(r->GetResourceBindingDesc(i, &d)) || !d.Name)
            continue;
        const std::string n = d.Name;
        if (d.Type == D3D_SIT_TEXTURE && d.Dimension == D3D_SRV_DIMENSION_TEXTURE2D)
        {
            if (n == "vertexDisplacementTexture")
                slots[0] = int(d.BindPoint);
            else if (n == "uvDistortionTexture")
                slots[1] = int(d.BindPoint);
            else if (n == "uvDistortion2Texture")
                slots[2] = int(d.BindPoint);
        }
        if (n.find("boneMatrix") != std::string::npos)
            skinned = true;
        if (d.Type == D3D_SIT_CBUFFER && lowered(n) == "cbufuberstatic")
            uber_bind = int(d.BindPoint);
    }
    if (slots[0] < 0)
        return false; // no displacement in this VS
    if (skinned)
    {
        why = "skinned displacement VS is not supported";
        return false;
    }
    if (uber_bind < 0)
    {
        why = "displacement VS lacks CBufUberStatic";
        return false;
    }
    if (slots[2] >= 0 && slots[1] < 0)
    {
        why = "uvDistortion2Texture without uvDistortionTexture";
        return false;
    }
    // CBufUberStatic variables the VS really reads.
    std::vector<unsigned> records;
    int scale = -1, direction = -1, dist1 = -1, dist2 = -1;
    unsigned max_end = 0;
    if (auto *cb = r->GetConstantBufferByName("CBufUberStatic"))
    {
        D3D11_SHADER_BUFFER_DESC bd{};
        if (SUCCEEDED(cb->GetDesc(&bd)))
            for (UINT j = 0; j < bd.Variables; ++j)
            {
                auto *v = cb->GetVariableByIndex(j);
                D3D11_SHADER_VARIABLE_DESC vd{};
                if (FAILED(v->GetDesc(&vd)) || !vd.Name || !(vd.uFlags & D3D_SVF_USED))
                    continue;
                const std::string n = vd.Name;
                max_end = std::max(max_end, vd.StartOffset + vd.Size);
                if (n.size() > 5 && n.starts_with("c_uv") && ends_with(n, "RotScaleX"))
                    records.push_back(vd.StartOffset);
                else if (n == "c_vertexDisplacementScale")
                    scale = int(vd.StartOffset);
                else if (ends_with(n, "VertexDisplacementDirection"))
                    direction = int(vd.StartOffset) + (vd.Size >= 16 ? 4 : 0);
                else if (n == "c_uvDistortionIntensity")
                    dist1 = int(vd.StartOffset);
                else if (n == "c_uvDistortion2Intensity")
                    dist2 = int(vd.StartOffset);
            }
    }
    std::sort(records.begin(), records.end());
    if (scale < 0)
    {
        why = "c_vertexDisplacementScale is not read";
        return false;
    }
    const unsigned maps = slots[2] >= 0 ? 2u : slots[1] >= 0 ? 1u : 0u;
    if (maps)
    {
        if (records.size() != 2)
        {
            why = "distortion VS expects 2 UV records, found " + std::to_string(records.size());
            return false;
        }
        if (dist1 < 0 || (maps == 2 && dist2 < 0))
        {
            why = "distortion intensity is not read";
            return false;
        }
        out.dist_record = records[0];
        out.disp_record = records[1];
    }
    else
    {
        if (records.size() != 1)
        {
            why = "displacement VS expects 1 UV record, found " + std::to_string(records.size());
            return false;
        }
        out.disp_record = records[0];
    }
    out.distortion_maps = maps;
    out.scale_offset = unsigned(scale);
    out.normal_direction = direction < 0;
    out.direction_offset = direction < 0 ? 0u : unsigned(direction);
    out.dist1_offset = dist1 < 0 ? 0u : unsigned(dist1);
    out.dist2_offset = dist2 < 0 ? 0u : unsigned(dist2);
    out.uber_registers = std::max(1u, (max_end + 15) / 16);
    // World-space noise reads c_cameraOrigin (P = relative + origin); mesh-UV noise does not.
    if (auto *cb = r->GetConstantBufferByName("CBufCommonPerCamera"))
    {
        D3D11_SHADER_BUFFER_DESC bd{};
        if (SUCCEEDED(cb->GetDesc(&bd)))
            for (UINT j = 0; j < bd.Variables; ++j)
            {
                auto *v = cb->GetVariableByIndex(j);
                D3D11_SHADER_VARIABLE_DESC vd{};
                if (SUCCEEDED(v->GetDesc(&vd)) && vd.Name && std::string(vd.Name) == "c_cameraOrigin")
                    out.world_uv = (vd.uFlags & D3D_SVF_USED) != 0;
            }
    }
    int color_reg = -1;
    bool color_w = false;
    for (UINT i = 0; i < sd.InputParameters; ++i)
    {
        D3D11_SIGNATURE_PARAMETER_DESC p{};
        if (SUCCEEDED(r->GetInputParameterDesc(i, &p)) && p.SemanticName && lowered(p.SemanticName) == "color" &&
            p.SemanticIndex == 0)
        {
            color_reg = int(p.Register);
            color_w = (p.ReadWriteMask & 8) != 0;
        }
    }
    // Disassembly guards: the displacement texture is sampled, and vertex alpha weighting is a
    // multiply by COLOR.w directly after each multiply by the displacement scale (a plain
    // COLOR.w pass-through must not be mistaken for alpha weighting).
    ComPtr<ID3DBlob> text;
    if (FAILED(D3DDisassemble(code.data(), code.size(), 0, nullptr, &text)) || !text)
    {
        why = "VS disassembly failed";
        return false;
    }
    std::vector<std::string> lines;
    {
        std::istringstream in(std::string(static_cast<const char *>(text->GetBufferPointer()), text->GetBufferSize()));
        std::string l;
        while (std::getline(in, l))
            lines.push_back(trim(l));
    }
    const std::string tex = ", t" + std::to_string(slots[0]) + ".";
    char reg[64];
    std::snprintf(reg, sizeof reg, "cb%d[%u].%c", uber_bind, out.scale_offset / 16,
                  "xyzw"[(out.scale_offset % 16) / 4]);
    const std::string alpha = color_reg >= 0 ? "v" + std::to_string(color_reg) + ".w" : std::string("\x01");
    unsigned samples = 0, scaled = 0, weighted = 0;
    for (std::size_t i = 0; i < lines.size(); ++i)
    {
        const auto &l = lines[i];
        if (l.starts_with("sample_l") && l.find(tex) != std::string::npos)
            ++samples;
        if (l.starts_with("mul ") && l.find(reg) != std::string::npos)
        {
            ++scaled;
            // The COLOR.w multiply follows the scale either directly or, when several scaled components are weighted
            // together (mul r0.xy, r0.xyxx, v2.wwww), within a few instructions reading the scaled register.
            const auto dst = l.substr(4, l.find('.') == std::string::npos ? 0 : l.find('.') - 4);
            for (std::size_t j = i + 1; j < lines.size() && j <= i + 4; ++j)
            {
                const auto &n = lines[j];
                if (n.starts_with("mul ") && n.find(alpha) != std::string::npos &&
                    (j == i + 1 || (!dst.empty() && n.find(", " + dst + ".") != std::string::npos)))
                {
                    ++weighted;
                    break;
                }
            }
        }
    }
    if (!samples)
    {
        why = "vertexDisplacementTexture is never sampled";
        return false;
    }
    if (!scaled)
    {
        why = "displacement scale multiply not found";
        return false;
    }
    out.vertex_alpha = weighted > 0;
    if (out.vertex_alpha && weighted != scaled)
    {
        why = "inconsistent vertex-alpha weighting";
        if (const char *dir = rsr::env_setting("RSR_DISPLACEMENT_DUMP"))
        {
            std::uint64_t h = 1469598103934665603ull;
            for (auto b : code)
                h = (h ^ b) * 1099511628211ull;
            char name[32];
            std::snprintf(name, sizeof name, "/vs_%016llx.txt", (unsigned long long)h);
            const std::string file = std::string(dir) + name;
            if (FILE *f = std::fopen(file.c_str(), "wb"))
            {
                std::fwrite(text->GetBufferPointer(), 1, text->GetBufferSize(), f);
                std::fclose(f);
            }
        }
        return false;
    }
    if (color_w && !out.vertex_alpha)
    {
        // COLOR.w is read: fine only when it is a plain pass-through (mov oN.w, vR.w).
        bool passthrough = false;
        for (const auto &l : lines)
            if (l.starts_with("mov o") && l.find(alpha) != std::string::npos)
                passthrough = true;
        if (!passthrough)
        {
            why = "COLOR.w is read but not as displacement weight or pass-through";
            return false;
        }
    }
    // Matrix UV record (S3 opaque_v2 676798828129451867 VS: dp2 vN.xy with cbU[R].xy and cbU[R].zw, then
    // + cbU[R+1].xy*gameTime): rows RotScaleX/RotScaleY and translate, instead of the packed angle/pivot form.
    // The dp2 source is a mesh UV input; its TEXCOORD index picks the UV set (2 = VG uv2).
    if (!maps && !out.world_uv && out.disp_record % 16 == 0)
    {
        const std::string row = "cb" + std::to_string(uber_bind) + "[" + std::to_string(out.disp_record / 16) + "]";
        std::string src_x, src_y;
        for (const auto &l : lines)
        {
            if (!l.starts_with("dp2 "))
                continue;
            std::vector<std::string> ops;
            {
                std::size_t a = l.find(' ');
                while (a != std::string::npos)
                {
                    std::size_t b = l.find(", ", a + 1);
                    ops.push_back(trim(l.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1)));
                    a = b == std::string::npos ? b : b + 1;
                }
            }
            if (ops.size() != 3)
                continue;
            for (int k = 1; k <= 2; ++k)
            {
                const auto &o = ops[k], other = ops[3 - k];
                if (o == row + ".xyxx")
                    src_x = other;
                else if (o == row + ".zwzz")
                    src_y = other;
            }
        }
        if (!src_x.empty() && src_x == src_y && src_x.size() > 1 && src_x[0] == 'v')
        {
            const unsigned vreg = unsigned(std::strtoul(src_x.c_str() + 1, nullptr, 10));
            int index = -1;
            for (UINT i = 0; i < sd.InputParameters; ++i)
            {
                D3D11_SIGNATURE_PARAMETER_DESC p{};
                if (SUCCEEDED(r->GetInputParameterDesc(i, &p)) && p.SemanticName && p.Register == vreg &&
                    lowered(p.SemanticName) == "texcoord")
                    index = int(p.SemanticIndex);
            }
            if (index != 0 && index != 2)
            {
                why = "matrix displacement UV reads unsupported input " + src_x;
                return false;
            }
            out.matrix_uv = true;
            out.second_uv = index == 2;
        }
    }
    char key[200];
    std::snprintf(key, sizeof key, "w%dn%da%dx%dq%dr%ud%um%us%uv%ui%uj%uu%u", int(out.world_uv),
                  int(out.normal_direction), int(out.vertex_alpha), int(out.matrix_uv), int(out.second_uv),
                  out.disp_record, out.dist_record, out.distortion_maps, out.scale_offset, out.direction_offset,
                  out.dist1_offset, out.dist2_offset, out.uber_registers);
    out.key = key;
    out.enabled = true;
    return true;
}
}
