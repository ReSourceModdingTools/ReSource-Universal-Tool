#pragma once
#include "modules/ReBuild/map_bsp_import_props.hpp"
#include "foundation/core.hpp"
#include <ostream>
#include <utility>

namespace rsr::map
{
// Same BSP37/sprp13 reader as full recovery. Only the latter needs ENTITIES01.
bool read_tf2_prop_records(std::span<const std::uint8_t>, std::span<const BspImportEntityPartition>, ObjectId,
                           BspPropEntityRecovery &, std::string &, bool include_partitions);

// Keep the source rows independent of the target serialization. See
// map_bsp_recover_cli.cpp and map_world_collision_props.resolve_instance_bindings.
// Source profile id of TF|2 rBSP 37 inventories (read back by tfc_installed_materials.py).
inline constexpr const char *tf2_source_profile_id = "respawn-tf2-bsp37";
inline void write_tf2_prop_inventory(std::span<const std::uint8_t> bytes, std::ostream &out)
{
    BspPropEntityRecovery source;
    std::string error;
    if (!read_tf2_prop_records(bytes, {}, 1, source, error, false))
        throw Error(error);
    if (source.sprp_payload.empty())
        throw Error("Missing TF|2 sprp13 directory entry");
    out << "{\"schema\":\"resource-map-source-inventory-v1\",\"source_profile\":\"" << tf2_source_profile_id
        << "\","
           "\"source_version\":37,\"source_sha256\":"
        << json_string(source.source_sha256) << ",\"source_bytes\":" << bytes.size()
        << ",\"engine_ready\":false,\"models\":[";
    bool comma = false;
    for (const auto &model : source.required_model_paths)
    {
        if (comma)
            out << ',';
        out << json_string(model);
        comma = true;
    }
    out << "],\"static_prop_instances\":[";
    for (std::size_t i = 0; i < source.entities.size(); ++i)
    {
        const auto &entity = source.entities[i];
        if (i)
            out << ',';
        out << "{\"source_ordinal\":" << source.provenance[i].ordinal << ",\"entity\":" << entity.id;
        for (const auto *key : {"model", "origin", "angles", "modelscale", "skin", "solid", "staticpropflags"})
            out << ',' << json_string(key) << ':' << json_string(entity.property(key));
        out << '}';
    }
    out << "]}\n";
}

struct DirectPropSource
{
    std::uint32_t count{}, first_transparent{}, first_alpha_sorted{};
    bool source_lighting{};

    void load(std::span<const std::uint8_t> bytes, std::string_view expected, Document &document)
    {
        BspPropEntityRecovery source;
        std::string error;
        if (!read_tf2_prop_records(bytes, {}, 1, source, error, false))
            throw Error(error);
        if (source.source_sha256 != expected)
            throw Error("Direct prop BSP differs from model bindings");
        if (source.sprp_payload.empty())
            throw Error("Direct conversion requires a sprp13 directory entry");
        if (source.parent_records)
            throw Error("Direct sprp13 conversion cannot translate parent records");
        count = static_cast<std::uint32_t>(source.static_props);
        first_transparent = source.raw_first_transparent;
        first_alpha_sorted = source.raw_first_alpha_sorted;
        // Independent opaque end and alpha start. Mixed models belong to both ranges.
        if (first_transparent > count || first_alpha_sorted > count)
            throw Error("Source sprp13 render endpoint exceeds prop count");

        // map_source_prop_lighting.cpp owns the actual probe transform and
        // ordinal remap. Even a partial table must
        // reach that reader instead of silently selecting neutral lighting.
        View header{bytes};
        for (unsigned lump : {0x65u, 0x66u, 0x67u, 0x68u})
            if (header.u32(16 + lump * 16 + 4))
                source_lighting = true;
        document.entities = std::move(source.entities);
    }
};
}
