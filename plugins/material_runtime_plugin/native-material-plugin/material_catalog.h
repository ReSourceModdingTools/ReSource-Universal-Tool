#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace resource::materials::catalog
{

struct NumericField
{
    std::array<float, 3> value{};
    unsigned width{};
};

std::optional<std::string_view> ReadField(std::string_view id, std::string_view name);
std::optional<NumericField> ReadNumeric(std::string_view id, std::string_view name);
std::string ListFields(std::string_view id);
bool HasProxy(std::string_view id, std::string_view name);

} // namespace resource::materials::catalog
