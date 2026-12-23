#pragma once
// AIN field-width bounds from foundation/profiles/rebuild/ai-navigation.json ("ain"). Counts the format
// stores as u32 have no bound here: the file size and available memory bound them.
#include "foundation/rb_profile.hpp"
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
namespace rsr::map
{
struct AinFormat
{
    std::string script_node_class;
    std::uint32_t version{};
    std::size_t max_path_nodes{}, max_traverses{}, max_clusters{}, max_cluster_refs{}, max_hints{};
};
inline const AinFormat &ain_format()
{
    static const AinFormat format = [] {
        namespace P = rb_profile;
        const auto *ain = P::member(rb_profile_json("rebuild/ai-navigation.json"), "ain");
        auto value = [&](const char *key) {
            const auto *v = P::member(ain, key);
            const auto n = v ? P::number(*v) : 0;
            if (!n)
                throw std::runtime_error(std::string("AI navigation profile lacks ain.") + key);
            return static_cast<std::size_t>(n);
        };
        AinFormat f;
        f.version = static_cast<std::uint32_t>(value("version"));
        f.script_node_class = std::string(ain ? P::text(*ain, "script_node_class") : std::string_view{});
        if (f.script_node_class.empty())
            throw std::runtime_error("AI navigation profile lacks ain.script_node_class");
        f.max_path_nodes = value("max_path_nodes");
        f.max_traverses = value("max_traverses");
        f.max_clusters = value("max_clusters");
        f.max_cluster_refs = value("max_cluster_refs");
        f.max_hints = value("max_hints");
        return f;
    }();
    return format;
}
inline constexpr std::size_t ain_unbounded_count = (std::numeric_limits<std::size_t>::max)();
}
