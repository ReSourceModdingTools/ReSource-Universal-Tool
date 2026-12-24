// Reading the plugin's JSON data files. Engine-free: used by the plugin and by its tests.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "vendor/rapidjson/document.h"

namespace npci
{
using Json = rapidjson::Value;
// What is wrong with a data file, 1 line each, ready to log.
using Problems = std::vector<std::string>;

// False when the file cannot be read.
bool read_file(const std::filesystem::path& path, std::string& out);

// Comments and trailing commas are allowed. On a failure `error` says where and why.
bool parse_json(std::string_view text, rapidjson::Document& out, std::string& error);

// A number written as a JSON number or as text such as "0x5a6c".
bool number_of(const Json& value, std::int64_t& out);

// Null when `object` is not an object or has no such member.
const Json* member(const Json& object, const char* name);

// The members of a JSON object, for a range-for: `for (const auto& entry : json_members(object))`, with entry.name and
// entry.value. Use this, not rapidjson's GetObject(): the Windows headers define a macro of that name, so a call that
// is compiled after them does not build. `object` must be an object.
struct JsonMembers
{
    Json::ConstMemberIterator first, last;
    Json::ConstMemberIterator begin() const
    {
        return first;
    }
    Json::ConstMemberIterator end() const
    {
        return last;
    }
};
inline JsonMembers json_members(const Json& object)
{
    return JsonMembers{object.MemberBegin(), object.MemberEnd()};
}

// Each returns false and leaves `out` alone when the member is missing or of another kind.
bool integer(const Json& object, const char* name, std::int64_t& out);
bool real(const Json& object, const char* name, double& out);
bool text(const Json& object, const char* name, std::string& out);
bool flag(const Json& object, const char* name, bool& out);
std::vector<std::string> texts(const Json& object, const char* name);

// Adds a line to `notes` for every member of `object` whose name is not in `known`, so a mistyped key is seen.
void report_unknown_keys(const Json& object, const std::vector<std::string_view>& known, const std::string& where,
                         Problems& notes);
} // namespace npci
