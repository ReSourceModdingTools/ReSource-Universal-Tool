#include "settings_json.hpp"

#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include "vendor/rapidjson/error/en.h"

namespace npci
{
bool read_file(const std::filesystem::path& path, std::string& out)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    std::ostringstream all;
    all << file.rdbuf();
    if (file.bad())
        return false;
    out = all.str();
    // A byte order mark is not JSON.
    if (out.size() >= 3 && out.compare(0, 3, "\xEF\xBB\xBF") == 0)
        out.erase(0, 3);
    return true;
}

bool parse_json(std::string_view text, rapidjson::Document& out, std::string& error)
{
    out.Parse<rapidjson::kParseCommentsFlag | rapidjson::kParseTrailingCommasFlag>(text.data(), text.size());
    if (!out.HasParseError())
        return true;
    std::size_t line = 1;
    const std::size_t end = out.GetErrorOffset() < text.size() ? out.GetErrorOffset() : text.size();
    for (std::size_t i = 0; i < end; ++i)
        line += text[i] == '\n';
    error = "line " + std::to_string(line) + ": " + rapidjson::GetParseError_En(out.GetParseError());
    return false;
}

bool number_of(const Json& value, std::int64_t& out)
{
    if (value.IsInt64())
    {
        out = value.GetInt64();
        return true;
    }
    if (!value.IsString() || value.GetStringLength() == 0)
        return false;
    const std::string word(value.GetString(), value.GetStringLength());
    char* stop = nullptr;
    errno = 0;
    // Base 0 reads "0x" as hexadecimal and plain digits as decimal.
    const long long parsed = std::strtoll(word.c_str(), &stop, 0);
    if (errno != 0 || stop != word.c_str() + word.size())
        return false;
    out = parsed;
    return true;
}

const Json* member(const Json& object, const char* name)
{
    if (!object.IsObject())
        return nullptr;
    const auto found = object.FindMember(name);
    return found == object.MemberEnd() ? nullptr : &found->value;
}

bool integer(const Json& object, const char* name, std::int64_t& out)
{
    const Json* const value = member(object, name);
    return value && number_of(*value, out);
}

bool real(const Json& object, const char* name, double& out)
{
    const Json* const value = member(object, name);
    if (!value || !value->IsNumber())
        return false;
    out = value->GetDouble();
    return true;
}

bool text(const Json& object, const char* name, std::string& out)
{
    const Json* const value = member(object, name);
    if (!value || !value->IsString())
        return false;
    out.assign(value->GetString(), value->GetStringLength());
    return true;
}

bool flag(const Json& object, const char* name, bool& out)
{
    const Json* const value = member(object, name);
    if (!value || !value->IsBool())
        return false;
    out = value->GetBool();
    return true;
}

std::vector<std::string> texts(const Json& object, const char* name)
{
    std::vector<std::string> out;
    const Json* const value = member(object, name);
    if (value && value->IsArray())
        for (const Json& entry : value->GetArray())
            if (entry.IsString())
                out.emplace_back(entry.GetString(), entry.GetStringLength());
    return out;
}

void report_unknown_keys(const Json& object, const std::vector<std::string_view>& known, const std::string& where,
                         Problems& notes)
{
    if (!object.IsObject())
        return;
    for (const auto& entry : json_members(object))
    {
        const std::string_view name(entry.name.GetString(), entry.name.GetStringLength());
        bool found = false;
        for (const std::string_view candidate : known)
            found = found || candidate == name;
        if (!found)
            notes.push_back(where + ": unknown key \"" + std::string(name) + "\"");
    }
}
} // namespace npci
