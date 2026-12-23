// Original bounded entity-token audit, derived from measured byte contracts.
#include "formats/map_entity_output.hpp"
#include "modules/ReBuild/map_ai_graph_entities.hpp"
#include "foundation/map_parallel.hpp"
#include <charconv>
#include <stdexcept>
#include <string_view>
#include <map>

namespace rsr::map
{
namespace
{
// Exact names match the S3 CNodeEnt and CAI_DynamicLink* factories in
// rb_entity_schema_s3.cpp. Covers allocate both a hint and a ground node.
// S3 CNodeEnt writes node+0x28:
// info_node_air[_hint] = 3, info_node_climb = 4, otherwise ground = 2.
constexpr std::uint8_t ground_type = 2, air_type = 3, climb_type = 4;
constexpr AiGraphPointProfile point_profiles[] = {
    {"info_node", true, false, false, ground_type},
    {"info_node_hint", true, true, false, ground_type},
    {"info_node_safe_hint", true, true, false, ground_type},
    {"info_node_sniper", true, true, false, ground_type},
    {"info_node_air", true, false, false, air_type},
    {"info_node_air_hint", true, true, false, air_type},
    {"info_node_climb", true, true, false, climb_type},
    {"info_hint", false, true, false, 0},
    {"info_node_cover_left", true, true, true, ground_type},
    {"info_node_cover_right", true, true, true, ground_type},
    {"info_node_cover_stand", true, true, true, ground_type},
    {"info_node_cover_crouch", true, true, true, ground_type},
    {"info_node_cover_vantage", true, true, true, ground_type},
    {"info_node_link", false, false, false, 0},
    {"info_node_link_controller", false, false, false, 0},
    {"traverse", false, false, false, 0},
};
constexpr char ascii_lower(char c) noexcept
{
    return c >= 'A' && c <= 'Z' ? char(c + ('a' - 'A')) : c;
}
// Retained/scratch estimate is admitted against the RAM available when the audit starts.
inline std::size_t memory_limit()
{
    return map_memory_budget(0);
}
struct Token
{
    enum Kind
    {
        End,
        Open,
        Close,
        Text
    } kind{End};
    std::string_view text;
    std::size_t begin{}, end{};
};
struct Reader
{
    std::span<const std::uint8_t> bytes;
    std::size_t at{}, fields{}, memory{};
    [[noreturn]] void fail(const char *why) const
    {
        throw std::runtime_error(std::string("AIN entity audit at byte ") + std::to_string(at) + ": " + why);
    }
    void need(bool pass, const char *why) const
    {
        if (!pass)
            fail(why);
    }
    void charge(std::size_t n)
    {
        need(memory <= memory_limit() && n <= memory_limit() - memory,
             "retained/scratch estimate exceeds the available memory");
        memory += n;
    }
    Token token()
    {
        for (;;)
        {
            while (at < bytes.size() && bytes[at] <= 32)
                ++at;
            if (at + 1 < bytes.size() && bytes[at] == '/' && bytes[at + 1] == '/')
            {
                at += 2;
                while (at < bytes.size() && bytes[at] != '\n')
                    ++at;
            }
            else
                break;
        }
        if (at == bytes.size())
            return {Token::End, {}, at, at};
        const auto begin = at;
        const auto first = bytes[at++];
        if (first == '{')
            return {Token::Open, {}, begin, at};
        if (first == '}')
            return {Token::Close, {}, begin, at};
        const bool quoted = first == '"';
        std::size_t start = quoted ? at : begin;
        if (quoted)
        {
            while (at < bytes.size() && bytes[at] != '"')
            {
                need(bytes[at] != '\n' && bytes[at] != '\r', "line break inside quoted token");
                need(at - start < 2047, "native token capacity exceeded");
                ++at;
            }
            need(at < bytes.size(), "unterminated quoted token");
            const auto count = at - start;
            ++at;
            return {Token::Text, {reinterpret_cast<const char *>(bytes.data() + start), count}, begin, at};
        }
        at = begin;
        while (at < bytes.size() && bytes[at] > 32 && bytes[at] != '{' && bytes[at] != '}' && bytes[at] != '(' &&
               bytes[at] != ')' && bytes[at] != '\'')
        {
            need(bytes[at] <= 126 && bytes[at] != '"' && bytes[at] != '\\',
                 "mixed quoting, escaping or non-ASCII token is outside the emitted profile");
            need(!(at + 1 < bytes.size() && bytes[at] == '/' && bytes[at + 1] == '*'),
                 "block comments are outside the emitted profile");
            need(at - start < 2047, "native token capacity exceeded");
            ++at;
        }
        need(at > start, "unexpected punctuation token");
        return {Token::Text, {reinterpret_cast<const char *>(bytes.data() + start), at - start}, begin, at};
    }
};
std::string folded(std::string_view text)
{
    std::string result;
    result.reserve(text.size());
    for (char c : text)
        result.push_back(ascii_lower(c));
    return result;
}
bool class_identifier(std::string_view text)
{
    if (text.empty())
        return false;
    for (unsigned char c : text)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
            return false;
    return true;
}
bool checksum_class(std::string_view name)
{
    return ai_graph_checksummed_class(name);
}
std::uint32_t append_raw_crc(std::uint32_t crc, std::span<const std::uint8_t> bytes)
{
    for (const auto value : bytes)
    {
        crc ^= value;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
    }
    return crc;
}
}
std::uint8_t ai_graph_default_move(std::uint8_t from_type, std::uint8_t to_type) noexcept
{
    // S3 permits flying only between air points. A climb point
    // can walk to/from ground, but another climb point cannot be its neighbor.
    if (from_type == air_type && to_type == air_type)
        return 4;
    if (from_type == ground_type && (to_type == ground_type || to_type == climb_type))
        return 1;
    if (from_type == climb_type && to_type == ground_type)
        return 1;
    return 0;
}
std::uint32_t ai_graph_node_info(std::uint32_t spawnflags) noexcept
{
    // S3 CNodeEnt: entity+0x5b4 -> node+0x2c. The runtime
    // editor flag at entity+0x5e0 is independent of authored spawnflags.
    return (spawnflags << 5) | ((spawnflags & 0x200u) ? 0x08000000u : 0u);
}
const AiGraphPointProfile *ai_graph_point_profile(std::string_view classname) noexcept
{
    for (const auto &profile : point_profiles)
        if (profile.classname == classname)
            return &profile;
    return nullptr;
}
std::string_view AiGraphEntityRecord::field(std::string_view key) const noexcept
{
    for (const auto &[name, value] : fields)
    {
        if (name.size() != key.size())
            continue;
        std::size_t i = 0;
        while (i < key.size() && ascii_lower(name[i]) == ascii_lower(key[i]))
            ++i;
        if (i == key.size())
            return value;
    }
    return {};
}
bool ai_graph_has_hint(const AiGraphEntityRecord &entity) noexcept
{
    // S3 CNodeEnt registers in entity order. The
    // corresponding class handles are interned by the engine. Match the
    // same slots so an empty hint does not shift every subsequent hint ID.
    const auto *profile = ai_graph_point_profile(entity.classname);
    if (!profile || !profile->hint)
        return false;
    if (profile->cover)
        return true;
    // The baker range-checks hinttype as a signed decimal short.
    const auto value = entity.field("hinttype");
    if (!value.empty())
    {
        std::int16_t type{};
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), type);
        if (parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size() && type != 0)
            return true;
    }
    return profile->node && (!entity.field("Group").empty() || !entity.field("targetname").empty());
}
bool audit_ai_graph_entities(std::span<const std::uint8_t> source, std::uint32_t seed, AiGraphEntityAudit &output,
                             std::string &error)
{
    try
    {
        if (!source.empty() && source.back() == 0)
            source = source.first(source.size() - 1);
        for (const auto c : source)
            if (c == 0)
                throw std::runtime_error("AIN entity audit refuses embedded NUL or bytes after a terminator");
        Reader reader{source};
        reader.charge(source.size());
        AiGraphEntityAudit staged;
        staged.seed = seed;
        staged.crc = seed;
        for (;;)
        {
            const auto open = reader.token();
            if (open.kind == Token::End)
                break;
            reader.need(open.kind == Token::Open, "expected an entity opening brace");
            reader.charge(192);
            AiGraphEntityRecord entity;
            entity.raw_begin = open.end;
            entity.raw_end = open.end;
            std::map<std::string, std::string_view> keys;
            bool has_class = false;
            for (;;)
            {
                const auto key = reader.token();
                if (key.kind == Token::Close)
                    break;
                reader.need(key.kind == Token::Text, "nested or unterminated entity");
                reader.need(!key.text.empty(), "empty entity key");
                const auto value = reader.token();
                reader.need(value.kind == Token::Text, "entity key is missing a scalar value");
                ++reader.fields;
                reader.charge(224 + 2 * (key.text.size() + value.text.size()));
                auto normalized = folded(key.text);
                const auto [existing, inserted] = keys.emplace(normalized, key.text);
                reader.need(inserted ||
                                (existing->second == key.text && entity_output::event_key(key.text, entity.classname)),
                            "duplicate or case-ambiguous entity key");
                if (normalized == "classname")
                {
                    reader.need(key.text == "classname" && !has_class && class_identifier(value.text),
                                "ambiguous or invalid classname");
                    entity.classname = value.text;
                    has_class = true;
                }
                entity.fields.emplace_back(key.text, value.text);
                entity.raw_end = value.end;
            }
            reader.need(has_class, "entity has no canonical classname");
            entity.checksummed = checksum_class(entity.classname);
            if (entity.checksummed)
            {
                const auto slice = source.subspan(entity.raw_begin, entity.raw_end - entity.raw_begin);
                staged.crc = append_raw_crc(staged.crc, slice);
                ++staged.checksummed_entities;
                staged.checksummed_bytes += slice.size();
            }
            staged.entities.push_back(std::move(entity));
        }
        output = std::move(staged);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
