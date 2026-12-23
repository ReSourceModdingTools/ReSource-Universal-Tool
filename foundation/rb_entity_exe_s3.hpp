#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace rsr::map
{
// Datamap record layout of the engine generation (foundation/profiles/rebuild/entity-rules.json, "exe_layout").
struct ExeDatamapLayout
{
    std::uint32_t stride{}, type{}, member{}, offset{}, count{}, flags{}, name{}, embedded{};
    std::uint32_t map_fields{}, map_count{}, map_name{}, map_size{}, map_base{};
    std::uint32_t named_flags{}, embedded_type{};
};
struct ExeEntityField
{
    std::string name, member, declared_by;
    std::uint32_t type{}, flags{};
    std::uint64_t descriptor{};
    std::optional<std::string> default_value; // explicit value of the declaring constructor
    std::uint64_t constructor{};
};
struct ExeEntityMap
{
    std::string name;
    std::uint64_t address{};
    int parent{-1};
    std::vector<ExeEntityField> fields;
};
struct ExeEntityFactory
{
    std::string classname, native_class;
    std::uint64_t registration{};
    std::size_t map{};
};
struct ExeEntityTable
{
    std::string build_id;
    std::vector<ExeEntityMap> maps;
    std::vector<ExeEntityFactory> factories;
};

// Reads the server entity classes out of a game executable: startup code is replayed from the file (never run) to
// obtain the datamaps it fills in, factories are recognised by the shape of their registration call, and defaults
// come from replaying each factory's constructor. Throws when the file is not a 64-bit PE image.
ExeEntityTable read_exe_entities(const std::filesystem::path &exe, const ExeDatamapLayout &layout);
} // namespace rsr::map
