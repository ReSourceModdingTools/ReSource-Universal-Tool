#pragma once
// Runtime data profiles for ReBuild. Files live in <root>/profiles next to <root>/build,
// the same layout rule as foundation/profiles/map-naming.json. Parsed once, kept for the process.
#include <rapidjson/document.h>

#include <charconv>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace rsr::map
{

// <root>/profiles/<relative>, or empty when no profiles folder holds it.
std::filesystem::path rb_profile_path(std::string_view relative);
// Parsed JSON object of profiles/<relative>; nullptr when missing or invalid.
const rapidjson::Value *rb_profile_json(std::string_view relative);
// The `relative` of every profile rb_profile_json was asked for in this process so far, in name order: the data
// profiles that work done up to now can have read.
std::vector<std::string> rb_profile_names();

namespace rb_profile
{
inline std::string_view text(const rapidjson::Value &v, const char *key, std::string_view fallback = {})
{
    if (!v.IsObject())
        return fallback;
    const auto it = v.FindMember(key);
    return it != v.MemberEnd() && it->value.IsString()
               ? std::string_view(it->value.GetString(), it->value.GetStringLength())
               : fallback;
}
inline std::string_view text(const rapidjson::Value &v)
{
    return v.IsString() ? std::string_view(v.GetString(), v.GetStringLength()) : std::string_view{};
}
// Unsigned value written as a JSON number, a "0x" hex string or a decimal string.
// Malformed or out-of-range text reads as 0 like any other unusable value; it never throws,
// and a leading zero is decimal, not octal.
inline std::uint64_t number(const rapidjson::Value &v)
{
    if (v.IsUint64())
        return v.GetUint64();
    if (v.IsInt64())
        return static_cast<std::uint64_t>(v.GetInt64());
    if (!v.IsString())
        return 0;
    std::string_view s(v.GetString(), v.GetStringLength());
    int base = 10;
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
    {
        s.remove_prefix(2);
        base = 16;
    }
    std::uint64_t value = 0;
    const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), value, base);
    return error == std::errc{} && end == s.data() + s.size() ? value : 0;
}
inline double real(const rapidjson::Value &v, const char *key, double fallback)
{
    if (!v.IsObject())
        return fallback;
    const auto it = v.FindMember(key);
    return it != v.MemberEnd() && it->value.IsNumber() ? it->value.GetDouble() : fallback;
}
inline const rapidjson::Value *member(const rapidjson::Value *v, const char *key)
{
    if (!v || !v->IsObject())
        return nullptr;
    const auto it = v->FindMember(key);
    return it == v->MemberEnd() ? nullptr : &it->value;
}
inline std::vector<std::string> strings(const rapidjson::Value *v)
{
    std::vector<std::string> out;
    if (v && v->IsArray())
        for (const auto &s : v->GetArray())
            if (s.IsString())
                out.emplace_back(s.GetString(), s.GetStringLength());
    return out;
}
} // namespace rb_profile

} // namespace rsr::map
