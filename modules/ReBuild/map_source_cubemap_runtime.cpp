// Original native runtime cubemap attachment. S3 and
// TF|2 read L2A16-byte int3 rows, sample order equals cube-array order.
#include "modules/ReBuild/map_source_cubemap_runtime.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include "modules/ReBuild/map_cubemap_vtf.hpp"
#include "foundation/map_naming.hpp"
#include "formats/map_bsp.hpp"
#include "foundation/core.hpp"
#include "rapidjson/document.h"
#include <string_view>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <sstream>
namespace rsr::map
{
namespace
{
// Input files and staged text are bounded by free physical memory, not fixed caps.
std::size_t ram_budget()
{
    return std::size_t(rsr::available_physical_memory());
}
using Path = std::filesystem::path;
// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool pass, const char *why)
{
    if (!pass)
        throw Error(std::string(why));
}
void need(bool pass, const std::string &why)
{
    if (!pass)
        throw Error(std::string(why));
}
Bytes load(const Path &p, std::size_t cap)
{
    need(std::filesystem::is_regular_file(p) && std::filesystem::file_size(p) <= cap,
         "Runtime cube input absent/excessive");
    auto b = read_file(p);
    need(b.size() <= cap, "Runtime cube input grew beyond budget");
    return b;
}
std::string text(const rapidjson::Value &v, const char *key)
{
    need(v.IsObject() && v.HasMember(key) && v[key].IsString() && v[key].GetStringLength() <= 32768,
         "Runtime cube receipt string absent/excessive");
    std::string s(v[key].GetString(), v[key].GetStringLength());
    need(s.find('\0') == s.npos, "NUL in runtime cube receipt");
    return s;
}
std::uint32_t count(const rapidjson::Value &v, const char *key)
{
    need(v.IsObject() && v.HasMember(key) && v[key].IsUint(), "Runtime cube receipt count absent");
    return v[key].GetUint();
}
void write(const Path &p, std::span<const std::uint8_t> b)
{
    need(!std::filesystem::exists(p), "Runtime cube output exists");
    std::ofstream f(p, std::ios::binary);
    need(bool(f), "Cannot create runtime cube output");
    f.write(reinterpret_cast<const char *>(b.data()), std::streamsize(b.size()));
    f.close();
    need(bool(f), "Cannot finish runtime cube output");
}
void write(const Path &p, const std::string &b)
{
    write(p, std::span(reinterpret_cast<const std::uint8_t *>(b.data()), b.size()));
}
}
int run_map_source_cubemap_runtime_cli(const std::vector<std::string> &args)
{
    need(args.size() == 4 && args[0] == "map-source-cubemaps",
         "Usage: map-source-cubemaps INPUT.bsp CUBEMAPS.json NEW_OUT_DIR");
    const auto input = std::filesystem::canonical(path_utf8(args[1])),
               receipt = std::filesystem::canonical(path_utf8(args[2]));
    auto output = std::filesystem::absolute(path_utf8(args[3])).lexically_normal();
    need(!output.filename().empty() && output.filename() != "." && output.filename() != "..",
         "Runtime cube output needs fresh directory name");
    output = std::filesystem::canonical(output.parent_path()) / output.filename();
    need(!std::filesystem::exists(output), "Runtime cube output directory exists");
    const auto json = load(receipt, ram_budget());
    rapidjson::Document d;
    d.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(
        reinterpret_cast<const char *>(json.data()), json.size());
    need(!d.HasParseError() && d.IsObject() && text(d, "schema") == "resource-map-runtime-cubemaps-v1",
         "Runtime cube source receipt differs");
    const auto map = text(d, "map"), sha = text(d, "source_sha256");
    need(map_name_valid(map), "Runtime cube source: " + map_name_problem(map));
    need(sha.size() == 64, "Runtime cube source identity invalid");
    const auto samples = load(path_utf8(text(d, "samples_file")), lightmap_format().max_cubemaps * 16u);
    const auto n = count(d, "sample_count");
    need(n && n <= lightmap_format().max_cubemaps && samples.size() == std::size_t(n) * 16 && sha256_hex(samples) == text(d, "samples_sha256"),
         "Runtime cube source sample count/hash differs");
    // S3 reads the samples' texture only as materials/maps/<map>/cubemaps.hdr.vtf, 1 frame per sample, so the
    // samples are written only beside the source VTF that the mod package delivers in the map VPK.
    need(d.HasMember("source_vtf") && d["source_vtf"].IsObject(),
         "Runtime cube samples need the source cubemaps.hdr.vtf they index");
    const auto vtf = load(path_utf8(text(d["source_vtf"], "path")), ram_budget());
    need(sha256_hex(vtf) == text(d["source_vtf"], "sha256"), "Runtime cube source VTF changed");
    // VTF header: magic, then the frame count at +24.
    need(vtf.size() >= 80 && std::equal(vtf.begin(), vtf.begin() + 4, "VTF") &&
             (std::size_t(vtf[24]) | std::size_t(vtf[25]) << 8) == n,
         "Runtime cube VTF frame count differs from source sample order");
    const auto bytes = load(input, ram_budget());
    bsp::Container image;
    std::string error;
    need(bsp::parse_container(bytes, image, error, bsp::ContainerProfilePolicy::source_analysis), error);
    need(image.version == 47 && image.max_lump == 127, "Runtime cubes require native S3 BSP47");
    // This stage owns only the native sample stream; no lighting/geometry rewrite.
    image.lumps[42] = {samples, 0, 0};
    Bytes encoded;
    need(bsp::encode_container(image, encoded, error, bsp::ContainerProfilePolicy::source_analysis), error);
    std::vector<std::pair<std::string, Bytes>> sidecars;
    const auto &partitions = image.lumps[24].bytes;
    std::string names(reinterpret_cast<const char *>(partitions.data()), partitions.size());
    if (!names.empty() && names.back() == 0)
        names.pop_back();
    need(names.starts_with("01*"), "Runtime cube input partition header differs");
    std::istringstream names_stream(names.substr(3));
    std::string part;
    while (names_stream >> part)
    {
        need((!part.empty() && part.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string::npos),
             "Unknown runtime cube input entity partition");
        const auto suffix = "_" + part + ".ent";
        sidecars.emplace_back(suffix, load(input.parent_path() / (input.stem().string() + suffix), ram_budget()));
    }
    need(std::filesystem::create_directory(output), "Cannot reserve runtime cube output");
    const auto bsp_path = output / "cubemaps.bsp";
    write(bsp_path, encoded);
    for (const auto &[suffix, data] : sidecars)
        write(output / ("cubemaps" + suffix), data);
    std::ostringstream r;
    r << "{\"schema\":\"resource-source-runtime-cubemaps-v1\",\"source_sha256\":" << json_string(sha)
      << ",\"map\":" << json_string(map) << ",\"input\":" << json_string(path_text(input))
      << ",\"input_sha256\":" << json_string(sha256_hex(bytes)) << ",\"output\":" << json_string(path_text(bsp_path))
      << ",\"sha256\":" << json_string(sha256_hex(encoded)) << ",\"cubemap_assets\":" << json_string(path_text(receipt))
      << ",\"cubemap_assets_sha256\":" << json_string(sha256_hex(json)) << ",\"sample_count\":" << n
      << ",\"samples_sha256\":" << json_string(sha256_hex(samples))
      << ",\"runtime_vtf\":" << json_string(map_cubemap_vtf_route(map))
      << ",\"source_vtf_sha256\":" << json_string(text(d["source_vtf"], "sha256"))
      << ",\"owned_lumps\":[42],\"sidecars\":[";
    for (std::size_t i = 0; i < sidecars.size(); ++i)
    {
        if (i)
            r << ',';
        const auto &[suffix, data] = sidecars[i];
        r << "{\"suffix\":" << json_string(suffix)
          << ",\"path\":" << json_string(path_text(output / ("cubemaps" + suffix)))
          << ",\"sha256\":" << json_string(sha256_hex(data)) << '}';
    }
    r << "],\"geometry_lighting_collision_and_entities_unchanged\":true,\"engine_ready\":false}\n";
    write(output / "cubemap-runtime.json", r.str());
    std::cout << r.str();
    return 0;
}
}
