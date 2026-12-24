#pragma once
#include <charconv>
#include <cmath>
#include <optional>
#include <string>
#include <system_error>
namespace rsr::map
{
// A number typed while an operation runs (move, rotate, scale, extrude, turn while placing): digits, 1 decimal point
// (a comma counts as one) and a leading minus. Returns false for a character that does not belong there.
inline bool type_number(std::string &text, unsigned c)
{
    if (c == ',')
        c = '.';
    const bool fits = (c >= '0' && c <= '9') || (c == '.' && text.find('.') == std::string::npos) ||
                      (c == '-' && text.empty());
    if (fits)
        text.push_back(char(c));
    return fits;
}
// The typed value; none while it is not a number yet ("", "-", ".", "-.").
inline std::optional<double> typed_number(const std::string &text)
{
    double value = 0;
    const char *end = text.data() + text.size();
    const auto r = std::from_chars(text.data(), end, value);
    if (r.ec != std::errc{} || r.ptr != end || !std::isfinite(value))
        return std::nullopt;
    return value;
}
} // namespace rsr::map
