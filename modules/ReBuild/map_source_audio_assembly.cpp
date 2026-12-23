#include "formats/map_audio_entities.hpp"
// Original append-only restoration of source client sound entities and volumes.
#include "formats/map_bsp.hpp"
#include "foundation/map_entity_io_descriptor.hpp"
#include "modules/ReBuild/map_entity_partition_header.hpp"
#include "modules/ReBuild/map_tf2_s3_visibility.hpp"
#include "foundation/core.hpp"
#include "rapidjson/document.h"
#include <string_view>
#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <iostream>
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
using Bytes = std::vector<std::uint8_t>;
using Path = std::filesystem::path;
// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool good, const char *message)
{
    if (!good)
        throw Error(std::string(message));
}
void need(bool good, const std::string &message)
{
    if (!good)
        throw Error(std::string(message));
}
Bytes load(const Path &p, std::size_t limit)
{
    need(std::filesystem::is_regular_file(p) && std::filesystem::file_size(p) <= limit,
         "Audio input missing/excessive: " + path_text(p));
    auto b = read_file(p);
    need(b.size() <= limit, "Audio input grew beyond its limit");
    return b;
}
std::string text(const rapidjson::Value &v, const char *key)
{
    need(v.IsObject() && v.HasMember(key) && v[key].IsString() && v[key].GetStringLength() <= 32768,
         "Missing/excessive audio field");
    std::string s(v[key].GetString(), v[key].GetStringLength());
    need(s.find('\0') == s.npos, "NUL in audio field");
    return s;
}
std::uint32_t word(std::span<const std::uint8_t> b, std::size_t at)
{
    need(at <= b.size() && 4 <= b.size() - at, "Truncated audio model/header");
    return std::uint32_t(b[at]) | std::uint32_t(b[at + 1]) << 8 | std::uint32_t(b[at + 2]) << 16 |
           std::uint32_t(b[at + 3]) << 24;
}
void append(Bytes &b, std::uint32_t value)
{
    for (unsigned n = 0; n < 4; ++n)
        b.push_back(std::uint8_t(value >> (n * 8)));
}
void write(const Path &p, std::span<const std::uint8_t> b)
{
    need(!std::filesystem::exists(p), "Audio output already exists");
    std::ofstream f(p, std::ios::binary);
    need(bool(f), "Cannot create audio output");
    f.write(reinterpret_cast<const char *>(b.data()), std::streamsize(b.size()));
    f.close();
    need(bool(f), "Cannot finish audio output");
}
void write(const Path &p, const std::string &s)
{
    write(p, std::span(reinterpret_cast<const std::uint8_t *>(s.data()), s.size()));
}
std::string base64(std::span<const std::uint8_t> bytes)
{
    constexpr char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3)
    {
        auto n = std::uint32_t(bytes[i]) << 16;
        if (i + 1 < bytes.size())
            n |= std::uint32_t(bytes[i + 1]) << 8;
        if (i + 2 < bytes.size())
            n |= bytes[i + 2];
        out += digits[n >> 18];
        out += digits[(n >> 12) & 63];
        out += i + 1 < bytes.size() ? digits[(n >> 6) & 63] : '=';
        out += i + 2 < bytes.size() ? digits[n & 63] : '=';
    }
    return out;
}
std::string entity_text(const std::vector<std::pair<std::string, std::string>> &pairs)
{
    std::string out = "{\n";
    std::set<std::string> seen;
    for (const auto &[key, value] : pairs)
    {
        need(!key.empty() && (seen.insert(key).second || audio_output_key(key)), "Duplicate/excessive audio property");
        for (const auto &s : {key, value})
            for (unsigned char c : s)
                need(c >= 32 && c != '"' && c != '\\', "Unsupported audio text escaping");
        out += '"' + key + "\" \"" + value + "\"\n";
    }
    return out + "}\n";
}
}
int run_map_source_audio_assembly_cli(const std::vector<std::string> &args)
{
    need(args.size() == 4 && args[0] == "map-source-audio", "Usage: map-source-audio INPUT.bsp AUDIO.json NEW_OUT_DIR");
    const auto input_path = std::filesystem::canonical(path_utf8(args[1])),
               audio_path = std::filesystem::canonical(path_utf8(args[2]));
    auto output = std::filesystem::absolute(path_utf8(args[3])).lexically_normal();
    need(!output.filename().empty() && output.filename() != "." && output.filename() != ".." &&
             !std::filesystem::exists(output) && std::filesystem::is_directory(output.parent_path()),
         "Audio output must be a fresh directory");
    const auto input_bytes = load(input_path, ram_budget()), audio_bytes = load(audio_path, ram_budget());
    rapidjson::Document audio;
    audio.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(
        reinterpret_cast<const char *>(audio_bytes.data()), audio_bytes.size());
    need(!audio.HasParseError() && audio.IsObject() && text(audio, "schema") == "resource-map-source-audio-v1",
         "Invalid source audio document");
    need(audio.HasMember("entities") && audio["entities"].IsArray(), "Excessive/absent source audio entities");
    bsp::Container input;
    std::string error;
    need(bsp::parse_container(input_bytes, input, error, bsp::ContainerProfilePolicy::source_analysis), error);
    auto image = input;
    auto &models = image.lumps[14].bytes;
    need(models.size() >= 64 && models.size() % 64 == 0, "Audio requires bounded native model table");
    // The map's own model count (lump 0x7B +0x20), which a new .ent header carries. The volume models appended below
    // are bounds-only rows after the counted ones, so they leave it unchanged.
    const auto base_models = bsp::tf2_visibility::models_with_data(input.lumps[14].bytes);
    const auto &partition_bytes = input.lumps[24].bytes;
    need(!partition_bytes.empty() && !partition_bytes.back(), "Audio requires native entity partitions");
    std::string partitions(partition_bytes.begin(), partition_bytes.end() - 1);
    std::istringstream parser(partitions);
    std::string marker, token;
    parser >> marker;
    need(marker == "01*", "Unsupported audio entity partition marker");
    std::set<std::string> declared;
    std::vector<bsp::EntitySidecar> sidecars;
    // A sound file this stage creates gets the writer's header line. An existing one keeps its own.
    std::string sound_body, header = bsp::entity_partition_header_line(base_models);
    while (parser >> token)
    {
        need(((!token.empty() &&
               token.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string::npos)) &&
                 declared.insert(token).second,
             "Unsupported/duplicate existing partition");
        const auto suffix = "_" + token + ".ent";
        auto bytes = load(input_path.parent_path() / (input_path.stem().string() + suffix), ram_budget());
        // Any header the engine reads. The model count belongs to the map: this stage neither judges it nor compares
        // the files with each other.
        const auto file = bsp::read_entity_partition_file(bytes);
        need(file.has_value(),
             "Existing audio sidecar does not start with an entity header the game reads, or is not NUL terminated");
        if (token == "snd")
        {
            header = file->line;
            sound_body = file->body;
        }
        else
            sidecars.push_back({suffix, std::move(bytes)});
    }
    std::size_t ambient_count = 0, trigger_count = 0;
    std::set<std::uint32_t> source_ids;
    for (const auto &row : audio["entities"].GetArray())
    {
        need(row.IsObject() && row.HasMember("source_entity") && row["source_entity"].IsUint() &&
                 source_ids.insert(row["source_entity"].GetUint()).second,
             "Duplicate/invalid source audio identity");
        const auto classname = text(row, "classname");
        need(find_audio_entity(classname) != nullptr, "Unsupported source audio classname");
        need(row.HasMember("properties") && row["properties"].IsArray(), "Invalid audio property list");
        std::vector<std::pair<std::string, std::string>> properties;
        for (const auto &pair : row["properties"].GetArray())
        {
            need(pair.IsArray() && pair.Size() == 2 && pair[0].IsString() && pair[1].IsString(),
                 "Invalid audio KV pair");
            const std::string key(pair[0].GetString(), pair[0].GetStringLength()),
                value(pair[1].GetString(), pair[1].GetStringLength());
            need(key != "model" && !key.starts_with('*') && !key.starts_with("_resource_"),
                 "Source audio contains generated binding keys");
            properties.emplace_back(key, value);
        }
        auto class_value = std::find_if(properties.begin(), properties.end(),
                                        [](const auto &pair) { return pair.first == "classname"; });
        need(class_value != properties.end() && class_value->second == classname, "Audio property class differs");
        if (classname == "trigger_soundscape")
        {
            need(row.HasMember("collision") && row["collision"].IsObject(),
                 "Soundscape trigger has no compiled convex geometry");
            const auto &collision = row["collision"];
            const auto relative = path_utf8(text(collision, "path"));
            need(relative == relative.filename() && !relative.is_absolute(),
                 "Audio collision must be an adjacent owned file");
            const auto bytes = load(audio_path.parent_path() / relative, ram_budget());
            need(sha256_hex(bytes) == text(collision, "sha256") && bytes.size() >= 48 && word(bytes, 12) == 1,
                 "Soundscape collision payload differs or has unsupported groups");
            for (auto offset : {0u, 4u, 8u, 20u, 24u, 28u})
                need(word(bytes, offset) < bytes.size(), "Soundscape inline collision pointer exceeds payload");
            need(collision.HasMember("minimum") && collision.HasMember("maximum") && collision["minimum"].IsArray() &&
                     collision["maximum"].IsArray() && collision["minimum"].Size() == 3 &&
                     collision["maximum"].Size() == 3,
                 "Soundscape bounds are absent");
            const auto model = models.size() / 64;
            for (const char *key : {"minimum", "maximum"})
                for (const auto &number : collision[key].GetArray())
                {
                    need(number.IsNumber() && std::isfinite(number.GetDouble()) && std::abs(number.GetDouble()) <= 1e7,
                         "Invalid soundscape context bounds");
                    append(models, std::bit_cast<std::uint32_t>(float(number.GetDouble())));
                }
            models.insert(models.end(), 40, 0);
            properties.emplace_back("model", "*" + std::to_string(model));
            const auto encoded = base64(bytes);
            need(encoded.size() <= 0x7fffffffu, "Soundscape collision exceeds native text budget");
            for (std::size_t offset = 0, chunk = 0; offset < encoded.size(); offset += 160, ++chunk)
                properties.emplace_back("*coll" + std::to_string(chunk), encoded.substr(offset, 160));
            ++trigger_count;
        }
        else
            ++ambient_count;
        sound_body += entity_text(properties);
        need(sound_body.size() <= ram_budget(), "Audio entity sidecar exceeds 512 MiB");
    }
    need(ambient_count + trigger_count > 0, "Audio stage has no supported source entities");
    if (!declared.contains("snd"))
        partitions += " snd";
    // The marker read above says lump 0 is used. Reported in the import side's words, and like there never a refusal.
    if (const auto warning = entity_io::text_block_warning(declared.size() + (declared.contains("snd") ? 0 : 1), true))
        std::cerr << "warning: " << *warning << '\n';
    image.lumps[24].bytes.assign(partitions.begin(), partitions.end());
    image.lumps[24].bytes.push_back(0);
    auto sound = header + sound_body;
    sound.push_back(0);
    sidecars.push_back({"_snd.ent", Bytes(sound.begin(), sound.end())});
    Bytes encoded;
    need(bsp::encode_container(image, encoded, error, bsp::ContainerProfilePolicy::source_analysis), error);
    need(std::filesystem::create_directory(output), "Cannot reserve audio output");
    write(output / "audio.bsp", encoded);
    for (const auto &sidecar : sidecars)
        write(output / ("audio" + sidecar.suffix), sidecar.bytes);
    std::ostringstream report;
    report
        << "{\"schema\":\"resource-source-audio-assembly-v1\",\"source_sha256\":"
        << json_string(text(audio, "source_sha256")) << ",\"input\":" << json_string(path_text(input_path))
        << ",\"input_sha256\":" << json_string(sha256_hex(input_bytes))
        << ",\"audio\":" << json_string(path_text(audio_path))
        << ",\"audio_sha256\":" << json_string(sha256_hex(audio_bytes))
        << ",\"output\":" << json_string(path_text(output / "audio.bsp"))
        << ",\"sha256\":" << json_string(sha256_hex(encoded)) << ",\"ambient_entities\":" << ambient_count
        << ",\"soundscape_volumes\":" << trigger_count << ",\"base_model_count\":" << base_models
        << ",\"model_count\":" << models.size() / 64
        << ",\"world_collision_lighting_preserved\":true,\"sound_assets_converted\":false,\"runtime_verified\":false,"
           "\"sidecars\":[";
    for (std::size_t n = 0; n < sidecars.size(); ++n)
    {
        if (n)
            report << ',';
        report << "{\"suffix\":" << json_string(sidecars[n].suffix)
               << ",\"path\":" << json_string(path_text(output / ("audio" + sidecars[n].suffix)))
               << ",\"sha256\":" << json_string(sha256_hex(sidecars[n].bytes)) << '}';
    }
    report << "]}\n";
    write(output / "audio.json", report.str());
    std::cout << report.str();
    return 0;
}
}
