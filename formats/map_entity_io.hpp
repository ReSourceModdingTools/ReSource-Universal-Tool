#pragma once
#include "formats/map_audio_entities.hpp"
#include "foundation/map_data_profile.hpp"
#include <charconv>
#include <cmath>

namespace rsr::map::entity_io
{
// Authoring default extending map_bsp_container's script_mover routing.
// The game uses the declared partitions, with no class routing table.
// Class registration and supported inputs remain map/runtime dependent.
// Script-driven classes come from foundation/profiles/rebuild/entity-partitions.json "scriptClasses".
inline bool script_class(std::string_view name)
{
    static const data_profile::ClassMatch match = [] {
        rapidjson::Document doc;
        if (!data_profile::load("rebuild/entity-partitions.json", "resource-entity-partitions-v1", doc) ||
            !doc.HasMember("scriptClasses"))
            return data_profile::ClassMatch{};
        return data_profile::class_match(doc["scriptClasses"]);
    }();
    return match(name);
}

// The game creates a separate action per occurrence. Keep property order
// and use the property index, never just the output name, as the edit handle.
struct Connection
{
    std::string output, target, input, parameter, delay{"0"}, times{"-1"};
    char separator{','};
};
inline constexpr char escape = '\x1b';

// The game selects ESC anywhere in the value, otherwise comma. Missing
// fields are empty. Preserve numeric spelling (empty delay means 0, empty or
// zero count means -1). Extra fields stay available in the raw property view.
inline bool decode(std::string_view key, std::string_view value, Connection &out)
{
    if (!audio_output_key(key))
        return false;
    Connection c;
    c.output = key;
    if (value.find(escape) != value.npos)
        c.separator = escape;
    for (auto field : {&c.target, &c.input, &c.parameter, &c.delay, &c.times})
    {
        const auto end = value.find(c.separator);
        if (field == &c.times && end != value.npos)
            return false;
        *field = value.substr(0, end);
        if (end == value.npos)
            value = {};
        else
            value.remove_prefix(end + 1);
    }
    out = std::move(c);
    return true;
}

inline bool supported_input(std::string_view input)
{
    constexpr std::string_view removed = "callscriptfunction";
    if (input.size() != removed.size())
        return true;
    for (std::size_t i = 0; i < input.size(); ++i)
    {
        const char ch = input[i];
        if ((ch >= 'A' && ch <= 'Z' ? ch + 32 : ch) != removed[i])
            return true;
    }
    return false;
}

inline bool plain(std::string_view s)
{
    for (unsigned char ch : s)
        if (ch < 32 || ch == '"' || ch == '\\')
            return false;
    return true;
}

// Field buffer width of the S3 output parser, from the entity partition profile.
inline std::size_t output_field_bytes()
{
    static const std::size_t bytes = [] {
        rapidjson::Document doc;
        if (!data_profile::load("rebuild/entity-partitions.json", "resource-entity-partitions-v1", doc) ||
            !doc.HasMember("outputField") || !doc["outputField"].IsObject() ||
            !doc["outputField"].HasMember("max_bytes") || !doc["outputField"]["max_bytes"].IsUint())
            throw std::runtime_error("entity-partitions.json outputField.max_bytes is missing");
        return std::size_t(doc["outputField"]["max_bytes"].GetUint());
    }();
    return bytes;
}

// Same field buffer and unsupported input check as the game's parser.
inline bool exportable(std::string_view value)
{
    const char sep = value.find(escape) == value.npos ? ',' : escape;
    for (int i = 0;; ++i)
    {
        const auto end = value.find(sep);
        const auto field = value.substr(0, end);
        if (!plain(field) || field.size() > output_field_bytes() || (i == 1 && !supported_input(field)))
            return false;
        if (end == value.npos)
            return true;
        value.remove_prefix(end + 1);
    }
}

template <class T> inline bool number(std::string_view s)
{
    if (s.empty())
        return true;
    T value{};
    const auto end = s.data() + s.size();
    const auto result = std::from_chars(s.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end && std::isfinite(value);
}

inline bool encode(const Connection &c, std::string &value, std::string &error)
{
    if (!audio_output_key(c.output) || c.target.empty() || c.input.empty())
    {
        error = "Enter an output, target and input.";
        return false;
    }
    if (!supported_input(c.input))
    {
        error = "S3 rejects CallScriptFunction.";
        return false;
    }
    if (!number<float>(c.delay) || !number<int>(c.times))
    {
        error = "Use a finite delay and an integer fire count.";
        return false;
    }
    char sep = c.separator == escape ? escape : ',';
    for (auto field : {&c.target, &c.input, &c.parameter, &c.delay, &c.times})
    {
        if (!plain(*field) || field->size() > output_field_bytes())
        {
            error = "Use up to " + std::to_string(output_field_bytes()) +
                    " bytes per field without quotes, backslashes or controls.";
            return false;
        }
        if (field->find(',') != field->npos)
            sep = escape;
    }
    value = c.target + sep + c.input + sep + c.parameter + sep + c.delay + sep + c.times;
    error.clear();
    return true;
}

struct Panel
{
    ObjectId owner{};
    std::uint64_t revision{};
    static constexpr std::size_t append = std::string::npos;
    std::size_t index{append};
    Connection draft;
    std::string key, value, error;
};
} // namespace rsr::map::entity_io
