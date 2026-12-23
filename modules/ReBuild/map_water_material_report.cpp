// Original Universal Tool metadata investigation; no target code is executed.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <wrl/client.h>
#include "modules/ReBuild/map_water_material_report.hpp"
#include "formats/material.hpp"
#include "formats/shader.hpp"
#include <rapidjson/document.h>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <locale>
#include <streambuf>

namespace rsr
{
namespace
{
class BoundedText : public std::streambuf
{
    std::size_t limit;
    std::string value;
    std::streamsize xsputn(const char *data, std::streamsize count) override
    {
        if (count < 0 || std::uint64_t(count) > limit - value.size())
            throw Error("Metadata output exceeds its byte budget");
        value.append(data, std::size_t(count));
        return count;
    }
    int_type overflow(int_type c) override
    {
        if (traits_type::eq_int_type(c, traits_type::eof()))
            return traits_type::not_eof(c);
        if (value.size() == limit)
            throw Error("Metadata output exceeds its byte budget");
        value.push_back(traits_type::to_char_type(c));
        return c;
    }

  public:
    explicit BoundedText(std::size_t bytes) : limit(bytes) {}
    const std::string &str() const { return value; }
};
void shader_admission(const Package &package, const Asset &asset, unsigned expected_stage = 1)
{
    // The report intentionally admits the exact S3 SHDR12 vertex profile only.
    // Reject oversized declared permutations before the existing exporter allocates.
    if (asset.version != 12 || asset.header.size != 32)
        throw Error("Water vertex metadata admission requires native SHDR12/header32");
    auto v = package.view();
    auto h = asset.header.offset;
    v.require(h, 32);
    if (expected_stage > 1 || v.u8(h + 8) != expected_stage)
        throw Error("Water shader GUID does not match admitted vertex/pixel stage");
    unsigned count = v.u8(h + 9);
    if (count == 255)
    {
        count = v.u8(h + 10) ? 2 : 1;
        for (unsigned n : {11u, 12u, 15u})
            if (v.u8(h + n))
                count *= 2;
    }
    else if (count > 127)
        throw Error("Invalid S3 signed shader permutation count");
    if (count > 255)
        throw Error("Shader permutation admission exceeds 255");
    const unsigned native_stride = expected_stage == 1 ? 24 : 16;
    v.require(asset.data.offset, std::uint64_t(count) * native_stride);
    std::uint64_t bytes = 21 + std::uint64_t(count) * 24;
    for (unsigned i = 0; i < count; ++i)
    {
        auto size = v.u32(asset.data.offset + std::uint64_t(i) * native_stride + 8);
        if (size <= 0x7fffffffu)
        {
            if (size > 64 * 1024 * 1024 - bytes)
                throw Error("Declared shader bytecode exceeds 64MiB metadata budget");
            bytes += size;
        }
    }
}
struct Located
{
    const Package *package{};
    const Asset *asset{};
};
Located locate(std::span<const Package> packages, const Package &owner, std::uint64_t guid, const char *type)
{
    for (const auto &asset : owner.assets)
        if (asset.guid == guid)
        {
            if (asset.type != type)
                throw Error("Owner dependency type differs from requested type");
            return {&owner, &asset};
        }
    Located found;
    for (const auto &package : packages)
        for (const auto &asset : package.assets)
            if (asset.guid == guid)
            {
                if (asset.type != type)
                    throw Error("Dependency GUID has an incompatible type");
                if (found.asset &&
                    shader_preview_json(*found.package, *found.asset) != shader_preview_json(package, asset))
                    throw Error("Dependency GUID has conflicting shader metadata providers");
                found = {&package, &asset};
            }
    if (!found.asset)
        throw Error(std::string("Missing loaded ") + type + " provider 0x" + hex64(guid));
    return found;
}
std::uint64_t json_guid(const rapidjson::Document &doc, const char *field)
{
    if (!doc.HasMember(field) || !doc[field].IsString())
        throw Error("Shader set GUID metadata is absent");
    const auto text = doc[field].GetString();
    std::size_t end{};
    auto value = std::stoull(text, &end, 16);
    if (end != std::string(text).size())
        throw Error("Shader set GUID metadata is invalid");
    return value;
}
std::string vertex_inputs(const Package &package, const Asset &asset)
{
    shader_admission(package, asset);
    const auto exported = export_shader(package, asset);
    if (exported.files.size() != 1)
        throw Error("Shader memory container count mismatch");
    const auto &bytes = exported.files[0].bytes;
    if (bytes.size() > 64 * 1024 * 1024)
        throw Error("Shader metadata input exceeds 64MiB");
    View v{bytes};
    v.require(0, 21);
    if (v.u32(0) != 0x0357534d || v.u8(4) != 0)
        throw Error("Unexpected bounded shader memory framing");
    auto count = v.u64(12);
    if (count > 255)
        throw Error("Shader metadata permutation count exceeds 255");
    v.require(21, count * 24);
    BoundedText buffer(4 * 1024 * 1024);
    std::ostream out(&buffer);
    out.imbue(std::locale::classic());
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << '[';
    for (std::uint64_t i = 0; i < count; ++i)
    {
        if (i)
            out << ',';
        auto at = 21 + i * 24;
        auto length = v.u32(at), offset = v.u32(at + 4);
        out << "{\"permutation\":" << i;
        if (!offset || length == UINT32_MAX || offset == UINT32_MAX)
        {
            out << ",\"referenceOrEmpty\":true}";
            continue;
        }
        v.require(at + offset, length);
        Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
        auto code = v.slice(at + offset, length).bytes;
        if (FAILED(D3DReflect(code.data(), code.size(), IID_PPV_ARGS(&reflection))))
        {
            out << ",\"reflection\":\"unavailable\"}";
            continue;
        }
        D3D11_SHADER_DESC desc{};
        if (FAILED(reflection->GetDesc(&desc)))
            throw Error("Shader reflection descriptor unavailable");
        if (desc.InputParameters > 64)
            throw Error("Shader signature exceeds 64 parameters");
        out << ",\"inputParameters\":[";
        for (unsigned n = 0; n < desc.InputParameters; ++n)
        {
            D3D11_SIGNATURE_PARAMETER_DESC input{};
            if (FAILED(reflection->GetInputParameterDesc(n, &input)))
                throw Error("Shader input descriptor unavailable");
            if (n)
                out << ',';
            out << "{\"semantic\":" << json_string(input.SemanticName ? input.SemanticName : "")
                << ",\"index\":" << input.SemanticIndex << ",\"register\":" << input.Register
                << ",\"systemValue\":" << input.SystemValueType << ",\"componentType\":" << input.ComponentType
                << ",\"mask\":" << unsigned(input.Mask) << ",\"readWriteMask\":" << unsigned(input.ReadWriteMask)
                << '}';
        }
        out << "]}";
    }
    out << ']';
    return buffer.str();
}

std::string shader_analysis(const Package &package, const Asset &asset)
{
    auto header = package.view();
    header.require(asset.header.offset, 32);
    auto stage = header.u8(asset.header.offset + 8);
    shader_admission(package, asset, stage);
    auto exported = export_shader(package, asset);
    if (exported.files.size() != 1)
        throw Error("Shader analysis memory container count mismatch");
    const auto &bytes = exported.files[0].bytes;
    if (bytes.size() > 64 * 1024 * 1024)
        throw Error("Shader analysis input exceeds 64MiB");
    View v{bytes};
    v.require(0, 21);
    if (v.u32(0) != 0x0357534d || v.u8(4) != 0)
        throw Error("Unexpected shader analysis memory framing");
    auto count = v.u64(12);
    if (count > 255)
        throw Error("Shader analysis permutation admission exceeds 255");
    v.require(21, count * 24);
    BoundedText buffer(4 * 1024 * 1024);
    std::ostream out(&buffer);
    out.imbue(std::locale::classic());
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << "{\"guid\":" << json_string(hex64(asset.guid)) << ",\"stage\":" << json_string(stage ? "vertex" : "pixel")
        << ",\"derivedInstructionText\":true,\"metadata\":" << shader_preview_json(package, asset)
        << ",\"permutations\":[";
    for (std::uint64_t i = 0; i < count; ++i)
    {
        if (i)
            out << ',';
        auto at = 21 + i * 24;
        auto length = v.u32(at), offset = v.u32(at + 4);
        out << "{\"index\":" << i;
        if (!offset || length == UINT32_MAX || offset == UINT32_MAX)
        {
            out << ",\"referenceOrEmpty\":true}";
            continue;
        }
        v.require(at + offset, length);
        auto code = v.slice(at + offset, length).bytes;
        Microsoft::WRL::ComPtr<ID3DBlob> text;
        if (FAILED(D3DDisassemble(code.data(), code.size(), D3D_DISASM_ENABLE_INSTRUCTION_NUMBERING, nullptr,
                                  text.GetAddressOf())) ||
            !text)
            throw Error("Shader static instruction analysis unavailable");
        if (text->GetBufferSize() > 1024 * 1024)
            throw Error("Shader static text exceeds 1MiB per permutation");
        auto begin = static_cast<const char *>(text->GetBufferPointer());
        auto size = text->GetBufferSize();
        if (size && begin[size - 1] == 0)
            --size;
        out << ",\"bytecodeSha256\":" << json_string(sha256_hex(code))
            << ",\"staticInstructions\":" << json_string(std::string(begin, size)) << '}';
    }
    out << "]}";
    return buffer.str();
}

}
int run_water_material_report(const std::vector<std::string> &args)
{
    fs::path destination;
    std::vector<fs::path> paths;
    std::set<std::uint64_t> analysis_guids;
    for (std::size_t i = 1; i < args.size(); ++i)
    {
        if (args[i] == "--out")
        {
            if (++i == args.size())
                throw Error("Missing metadata report path");
            destination = path_utf8(args[i]);
        }
        else if (args[i] == "--shader-analysis")
        {
            if (++i == args.size() || analysis_guids.size() >= 4)
                throw Error("Shader analysis requires up to 4 exact GUIDs");
            auto text = args[i];
            if (text.starts_with("0x"))
                text.erase(0, 2);
            if (text.empty() || text.size() > 16 ||
                text.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
                throw Error("Invalid shader analysis GUID");
            analysis_guids.insert(std::stoull(text, nullptr, 16));
        }
        else
            paths.push_back(path_utf8(args[i]));
    }
    if (paths.empty() || paths.size() > 4 || destination.empty())
        throw Error("water-material-report PACKAGE.rpak [up to 4 packages] --out NEW_REPORT.json");
    if (fs::exists(destination))
        throw Error("Water material metadata report already exists");
    std::uint64_t total_memory = 0, total_assets = 0;
    for (const auto &path : paths)
    {
        auto stored = fs::file_size(path);
        if (stored < 128 || stored > 2ull * 1024 * 1024 * 1024)
            throw Error("Water metadata package stored size is outside admission bounds");
        auto bytes = read_range(path, 0, 128);
        View header{bytes};
        if (header.u32(0) != 0x6b615052 || header.u16(4) != 8)
            throw Error("Water metadata requires an RPAK version8 package");
        auto decoded = header.u64(48);
        auto assets = header.u32(88);
        if (decoded < 128 || decoded > 2ull * 1024 * 1024 * 1024 || assets > 262144)
            throw Error("Declared RPAK decoded size/asset count exceeds water metadata bounds");
        if (stored + decoded > 4ull * 1024 * 1024 * 1024 - total_memory || assets > 524288 - total_assets)
            throw Error("Aggregate water metadata package memory/asset admission exceeded");
        total_memory += stored + decoded;
        total_assets += assets;
    }
    std::vector<Package> packages;
    for (const auto &path : paths)
        packages.push_back(open_rpak(path));
    BoundedText buffer(16 * 1024 * 1024);
    std::ostream out(&buffer);
    out.imbue(std::locale::classic());
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << "{\"schema\":\"resource-water-material-metadata-v1\",\"payloadsExported\":false,"
           "\"inputRequirementsMeaning\":\"Reflected shader semantics, not an engine vertex-buffer layout or proof of "
           "native water rendering\",\"materials\":[";
    bool comma = false;
    std::size_t matched = 0, decoded = 0;
    for (const auto &package : packages)
        for (const auto &asset : package.assets)
            if (asset.type == "matl" && lower(asset.name).find("material/world/water/") != std::string::npos)
            {
                if (++matched > 256)
                    throw Error("Water material report exceeds 256 selected rows");
                if (comma)
                    out << ',';
                comma = true;
                out << "{\"package\":" << json_string(path_text(package.path.filename()))
                    << ",\"guid\":" << json_string(hex64(asset.guid)) << ",\"name\":" << json_string(asset.name)
                    << ",\"version\":" << asset.version;
                try
                {
                    if (asset.version != 15 || asset.header.size != 256)
                        throw Error("Water metadata material admission requires S3 MATL15/header256");
                    package.view().require(asset.data.offset, 16);
                    if (package.view().u32(asset.data.offset + 8) > 1024 * 1024)
                        throw Error("Material Uber metadata input exceeds 1MiB");
                    const auto info = material_preview_info(packages, package, asset);
                    out << ",\"shaderFamily\":" << json_string(info.shader_family)
                        << ",\"shaderSet\":" << json_string(hex64(info.shader_set))
                        << ",\"glueFlags\":" << info.glue_flags << ",\"glueFlags2\":" << info.glue_flags2
                        << ",\"samplers\":" << info.samplers << ",\"width\":" << info.width
                        << ",\"height\":" << info.height << ",\"textureCount\":" << info.textures.size()
                        << ",\"renderStates\":[";
                    for (std::size_t i = 0; i < info.render_states.size(); ++i)
                    {
                        if (i)
                            out << ',';
                        const auto &state = info.render_states[i];
                        out << "{\"targets\":" << state.targets << ",\"blendMask\":" << state.blend_mask
                            << ",\"depthStencilFlags\":" << state.depth_stencil_flags
                            << ",\"rasterizerFlags\":" << state.rasterizer_flags << ",\"blendStates\":[";
                        for (unsigned n = 0; n < state.targets && n < state.blend_states.size(); ++n)
                        {
                            if (n)
                                out << ',';
                            out << state.blend_states[n];
                        }
                        out << "]}";
                    }
                    out << ']';
                    auto set = locate(packages, package, info.shader_set, "shds");
                    auto text = shader_preview_json(*set.package, *set.asset);
                    rapidjson::Document doc;
                    doc.Parse(text.data(), text.size());
                    if (doc.HasParseError() || !doc.IsObject())
                        throw Error("Shader set metadata JSON is invalid");
                    out << ",\"shaderSetMetadata\":" << text;
                    auto vertex = locate(packages, *set.package, json_guid(doc, "vertexShader"), "shdr");
                    auto input_metadata = vertex_inputs(*vertex.package, *vertex.asset);
                    out << ",\"vertexShaderGuid\":" << json_string(hex64(vertex.asset->guid))
                        << ",\"vertexShaderVersion\":" << vertex.asset->version
                        << ",\"vertexInputs\":" << input_metadata;
                    ++decoded;
                }
                catch (const std::exception &exception)
                {
                    out << ",\"blocker\":" << json_string(exception.what());
                }
                out << '}';
            }
    out << "],\"shaderAnalyses\":[";
    bool analysis_comma = false;
    for (auto id : analysis_guids)
    {
        if (analysis_comma)
            out << ',';
        analysis_comma = true;
        auto found = locate(packages, packages.front(), id, "shdr");
        out << shader_analysis(*found.package, *found.asset);
    }
    out << "],\"matched\":" << matched << ",\"decodedVertexSignatures\":" << decoded << "}\n";
    const auto &text = buffer.str();
    if (text.size() > 16 * 1024 * 1024)
        throw Error("Water material metadata output exceeds 16MiB");
    fs::create_directories(fs::absolute(destination).parent_path());
    HANDLE file =
        CreateFileW(destination.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        throw Error("Cannot reserve fresh water metadata report");
    DWORD written{};
    bool good =
        WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size();
    CloseHandle(file);
    if (!good)
        throw Error("Cannot finish water metadata report");
    std::cout << "{\"report\":" << json_string(path_text(destination)) << ",\"matched\":" << matched
              << ",\"decodedVertexSignatures\":" << decoded << ",\"payloadsExported\":false}\n";
    return 0;
}
}
