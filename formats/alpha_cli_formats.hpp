#pragma once
#include "foundation/core.hpp"
#include <map>
namespace rsr
{
// Actual supported routes are supplied by the caller. Returned names retain the
// registry spelling; only explicitly selected types are returned. Accepts full
// argv or option-only arguments. No numeric shortcut/index interpretation exists.
std::map<std::string, std::string> parse_alpha_export_formats(
    std::span<const std::string> argv, const std::map<std::string, std::vector<std::string>> &available);
}
