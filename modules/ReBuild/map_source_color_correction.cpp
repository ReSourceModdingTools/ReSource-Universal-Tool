// Original append-only restoration of authored point color-correction entities.
#include "modules/ReBuild/map_source_color_correction.hpp"
#include "formats/map_bsp.hpp"
#include "modules/ReBuild/map_entity_partition_header.hpp"
#include "foundation/core.hpp"
#include "rapidjson/document.h"
#include <string_view>
#include <charconv>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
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
void need(bool good, const char *why)
{
    if (!good)
        throw Error(std::string(why));
}
void need(bool good, const std::string &why)
{
    if (!good)
        throw Error(std::string(why));
}
Bytes load(const Path &p, std::size_t limit)
{
    need(std::filesystem::is_regular_file(p) && std::filesystem::file_size(p) <= limit,
         "Color-correction input missing/excessive");
    auto b = read_file(p);
    need(b.size() <= limit, "Color-correction input grew");
    return b;
}
std::string text(const rapidjson::Value &row, const char *key)
{
    need(row.IsObject() && row.HasMember(key) && row[key].IsString() && row[key].GetStringLength() <= 32768,
         "Missing/excessive color-correction field");
    std::string out(row[key].GetString(), row[key].GetStringLength());
    need(out.find('\0') == out.npos, "NUL in color-correction field");
    return out;
}
void write(const Path &p, std::span<const std::uint8_t> b)
{
    need(!std::filesystem::exists(p), "Color-correction output already exists");
    std::ofstream f(p, std::ios::binary);
    need(bool(f), "Cannot create color-correction output");
    f.write(reinterpret_cast<const char *>(b.data()), std::streamsize(b.size()));
    f.close();
    need(bool(f), "Cannot finish color-correction output");
}
void write(const Path &p, const std::string &s)
{
    write(p, std::span(reinterpret_cast<const std::uint8_t *>(s.data()), s.size()));
}
std::string entity(const rapidjson::Value &row)
{
    need(row.IsObject() && text(row, "classname") == "color_correction" && row.HasMember("properties") &&
             row["properties"].IsArray(),
         "Unsupported color-correction entity");
    std::string out = "{\n", classname, filename;
    std::set<std::string> keys;
    for (const auto &pair : row["properties"].GetArray())
    {
        need(pair.IsArray() && pair.Size() == 2 && pair[0].IsString() && pair[1].IsString(),
             "Invalid color-correction property");
        const std::string key(pair[0].GetString(), pair[0].GetStringLength()),
            value(pair[1].GetString(), pair[1].GetStringLength());
        need(!key.empty() && keys.insert(key).second && !key.starts_with('*') && !key.starts_with("_resource_") &&
                 key != "model",
             "Unsupported color-correction property ownership");
        for (const auto &s : {key, value})
            for (const unsigned char c : s)
                need(c >= 32 && c != '"' && c != '\\', "Unsupported color-correction entity escaping");
        if (key == "classname")
            classname = value;
        if (key == "filename")
            filename = value;
        out += '"' + key + "\" \"" + value + "\"\n";
    }
    need(classname == "color_correction" && !filename.empty(), "Source color correction lacks class or filename");
    return out + "}\n";
}
}
int run_map_source_color_correction_cli(const std::vector<std::string> &args)
{
    need(
        (args.size() == 4 || args.size() == 6) && args[0] == "map-source-color-correction",
        "Usage: map-source-color-correction INPUT.bsp COLOR_CORRECTION.json NEW_OUT_DIR [--input-stage "
        "PREVIOUS_STAGE.json]");
    const auto input_path = std::filesystem::canonical(path_utf8(args[1])),
               control_path = std::filesystem::canonical(path_utf8(args[2]));
    const auto output = std::filesystem::absolute(path_utf8(args[3])).lexically_normal();
    need(!output.filename().empty() && output.filename() != "." && output.filename() != ".." &&
             !std::filesystem::exists(output) && std::filesystem::is_directory(output.parent_path()),
         "Color-correction output must be a fresh directory");
    const auto input_bytes = load(input_path, ram_budget()), control_bytes = load(control_path, ram_budget());
    rapidjson::Document control;
    control.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(
        reinterpret_cast<const char *>(control_bytes.data()), control_bytes.size());
    need(!control.HasParseError() && control.IsObject() &&
             text(control, "schema") == "resource-map-source-color-correction-v1",
         "Invalid color-correction source document");
    need(control.HasMember("entities") && control["entities"].IsArray() && control["entities"].Size() > 0,
         "Color-correction entities absent/excessive");
    std::map<std::string, std::pair<Path, std::string>> overrides;
    Path input_stage;
    std::string input_stage_sha;
    if (args.size() == 6)
    {
        need(args[4] == "--input-stage", "Unknown color-correction option");
        input_stage = std::filesystem::canonical(path_utf8(args[5]));
        const auto bytes = load(input_stage, ram_budget());
        input_stage_sha = sha256_hex(bytes);
        rapidjson::Document stage;
        stage.Parse(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        need(!stage.HasParseError() && stage.IsObject() && text(stage, "schema") == "resource-map-workflow-stage-v1" &&
                 stage.HasMember("native") && stage["native"].IsObject(),
             "Invalid preceding color-correction stage");
        const auto &native = stage["native"];
        need(std::filesystem::canonical(path_utf8(text(native, "output"))) == input_path &&
                 text(native, "sha256") == sha256_hex(input_bytes),
             "Preceding stage does not own actual input BSP");
        need(native.HasMember("sidecars") && native["sidecars"].IsArray() && native["sidecars"].Size() <= 5,
             "Preceding stage sidecars absent/excessive");
        for (const auto &row : native["sidecars"].GetArray())
            need(overrides
                     .emplace(text(row, "suffix"),
                              std::pair{std::filesystem::canonical(path_utf8(text(row, "path"))), text(row, "sha256")})
                     .second,
                 "Duplicate preceding sidecar");
    }
    bsp::Container input;
    std::string error;
    need(bsp::parse_container(input_bytes, input, error, bsp::ContainerProfilePolicy::source_analysis), error);
    const auto &partitions = input.lumps[24].bytes;
    need(!partitions.empty() && !partitions.back(), "Color correction requires native entity partitions");
    std::istringstream parser(std::string(partitions.begin(), partitions.end() - 1));
    std::string marker, token;
    parser >> marker;
    need(marker == "01*", "Unsupported entity partition marker");
    std::set<std::string> declared;
    std::vector<bsp::EntitySidecar> sidecars;
    std::string header, body;
    while (parser >> token)
    {
        need(((!token.empty() &&
               token.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string::npos)) &&
                 declared.insert(token).second,
             "Unsupported/duplicate entity partition");
        const auto suffix = "_" + token + ".ent";
        const auto found = overrides.find(suffix);
        auto bytes = load(found == overrides.end() ? input_path.parent_path() / (input_path.stem().string() + suffix)
                                                   : found->second.first,
                          ram_budget());
        if (found != overrides.end())
            need(sha256_hex(bytes) == found->second.second, "Preceding sidecar changed");
        // Any header the engine reads. The model count belongs to the map: this stage neither judges it nor compares
        // the files with each other, and the environment file it rewrites keeps its own header line.
        const auto file = bsp::read_entity_partition_file(bytes);
        need(file.has_value(),
             "Existing sidecar does not start with an entity header the game reads, or is not NUL terminated");
        if (token == "env")
        {
            header = file->line;
            body = file->body;
        }
        else
            sidecars.push_back({suffix, std::move(bytes)});
    }
    need(declared.contains("env"), "Color correction requires an existing environment sidecar");
    need(body.find("\"classname\" \"color_correction\"") == body.npos,
         "Color correction already restored; reuse its existing stage");
    std::set<unsigned> ids;
    for (const auto &row : control["entities"].GetArray())
    {
        need(row.IsObject() && row.HasMember("source_entity") && row["source_entity"].IsUint() &&
                 ids.insert(row["source_entity"].GetUint()).second,
             "Duplicate color-correction source identity");
        body += entity(row);
    }
    need(body.size() <= ram_budget(), "Color-correction environment exceeds 512 MiB");
    auto content = header + body;
    content.push_back(0);
    sidecars.push_back({"_env.ent", Bytes(content.begin(), content.end())});
    need(std::filesystem::create_directory(output), "Cannot reserve color-correction output");
    // This stage changes only env text. It reuses the actual input BSP rather
    // than copying/rebuilding world geometry, collision, lighting or audio.
    for (const auto &sidecar : sidecars)
        write(output / ("color-correction" + sidecar.suffix), sidecar.bytes);
    std::ostringstream report;
    report << "{\"schema\":\"resource-source-color-correction-assembly-v1\",\"source_sha256\":"
           << json_string(text(control, "source_sha256")) << ",\"input\":" << json_string(path_text(input_path))
           << ",\"input_sha256\":" << json_string(sha256_hex(input_bytes))
           << ",\"output\":" << json_string(path_text(input_path))
           << ",\"sha256\":" << json_string(sha256_hex(input_bytes))
           << ",\"color_correction\":" << json_string(path_text(control_path))
           << ",\"color_correction_sha256\":" << json_string(sha256_hex(control_bytes))
           << ",\"color_correction_entities\":" << ids.size() << ",\"lut_transformed\":"
           << (control.HasMember("lut_transformed") && control["lut_transformed"].IsBool() &&
                       control["lut_transformed"].GetBool()
                   ? "true"
                   : "false")
           << ",\"runtime_verified\":false,\"sidecars\":[";
    for (std::size_t n = 0; n < sidecars.size(); ++n)
    {
        if (n)
            report << ',';
        report << "{\"suffix\":" << json_string(sidecars[n].suffix)
               << ",\"path\":" << json_string(path_text(output / ("color-correction" + sidecars[n].suffix)))
               << ",\"sha256\":" << json_string(sha256_hex(sidecars[n].bytes)) << '}';
    }
    report << "]}\n";
    write(output / "color-correction.json", report.str());
    std::cout << report.str();
    return 0;
}
}
