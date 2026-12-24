// Reads a row of numbers of a settings object. Every number is wanted: a missing or impossible one is a problem,
// so a shipped file cannot silently fall back to a value that is only written in code. Engine-free.
#pragma once

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include "../data/settings_json.hpp"

namespace npci
{
enum class NumberRule
{
    any,
    not_negative,
    above_zero, // reaction times and rates: 0 would be inhuman or a division by zero
    share       // 0 to 1
};

struct NumberField
{
    const char* name;
    double* value;
    NumberRule rule = NumberRule::not_negative;
};

// True when every field was read. `also` are other keys the object may have.
inline bool read_numbers(const Json& object, std::initializer_list<NumberField> fields,
                         std::initializer_list<std::string_view> also, const std::string& where, Problems& problems)
{
    std::vector<std::string_view> known(also);
    bool good = true;
    for (const NumberField& field : fields)
    {
        known.emplace_back(field.name);
        double value = 0;
        if (!real(object, field.name, value))
        {
            problems.push_back(where + ": \"" + field.name + "\" is missing or not a number");
            good = false;
            continue;
        }
        const bool fits = field.rule == NumberRule::any || (field.rule == NumberRule::not_negative && value >= 0) ||
                          (field.rule == NumberRule::above_zero && value > 0) ||
                          (field.rule == NumberRule::share && value >= 0 && value <= 1);
        if (!fits)
        {
            problems.push_back(where + ": \"" + field.name + "\" has an impossible value");
            good = false;
            continue;
        }
        *field.value = value;
    }
    report_unknown_keys(object, known, where, problems);
    return good;
}

// The document of a settings file, checked for its format name.
inline bool open_settings(std::string_view text_in, std::string_view format, rapidjson::Document& out,
                          Problems& problems)
{
    std::string error;
    if (!parse_json(text_in, out, error))
    {
        problems.push_back(error);
        return false;
    }
    std::string found;
    if (!text(out, "format", found) || found != format)
    {
        problems.push_back("\"format\" is not " + std::string(format));
        return false;
    }
    return true;
}
} // namespace npci
