#pragma once
#include <charconv>
#include <cstdlib>
#include <string>
#include <stdexcept>
namespace rsr::map
{
// Shared import, persistence and render-sidecar budgets; never map-name limits.
inline std::size_t map_import_budget(const char *key, std::size_t fallback)
{
    const auto *value = std::getenv(key);
    if (!value || !*value)
        return fallback;
    std::size_t parsed{};
    const auto end = value + std::char_traits<char>::length(value);
    const auto result = std::from_chars(value, end, parsed);
    if (result.ec != std::errc{} || result.ptr != end || !parsed || parsed > fallback)
        throw std::runtime_error(std::string("Invalid map budget: ") + key);
    return parsed;
}
struct MapImportBudgets
{
    std::size_t bytes = map_import_budget("RESOURCE_MAP_IMPORT_MAX_BYTES", ~std::size_t(0));
    std::size_t meshes = map_import_budget("RESOURCE_MAP_IMPORT_MAX_MESHES", ~std::size_t(0));
    std::size_t vertices = map_import_budget("RESOURCE_MAP_IMPORT_MAX_VERTICES", ~std::size_t(0));
    std::size_t triangles = map_import_budget("RESOURCE_MAP_IMPORT_MAX_TRIANGLES", ~std::size_t(0));
};
}
