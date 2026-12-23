// Included in map_source_sky_routing.cpp's private namespace.
// BSP37 cell +6 is the source key used by the existing sky router. No
// assumption about a BSP37 leaf-water row layout. Target fields follow
// map_water_records.cpp, material lookup map_bsp_import_apex.cpp.
struct RoutedWater
{
    std::size_t deferred{}, mapped{};
    std::string binding_sha;
};

RoutedWater route_environment_water(bsp::Container &image, const std::string &source_sha,
                                    const std::vector<std::string> &args)
{
    RoutedWater result;
    auto &cells = image.lumps[0x6b].bytes;
    std::map<unsigned, unsigned> indices;
    std::vector<WaterLeafRecord> records;
    if (args.size() == 11)
    {
        const auto raw = load(path_utf8(args[10]), 256u * 1024u);
        result.binding_sha = sha256_hex(raw);
        const auto contract = json(raw);
        need(text(contract, "schema") == "resource-source-environment-water-v1" &&
                 text(contract, "source_sha256") == source_sha,
             "Water contract differs from source BSP");
        need(contract.HasMember("records") && contract["records"].IsArray() && contract["records"].Size() <= 32,
             "Invalid water record inventory");
        const auto &textures = image.lumps[2].bytes;
        const auto &names = image.lumps[15].bytes;
        for (const auto &row : contract["records"].GetArray())
        {
            const auto source = ordinal(row, "source_index"), target = ordinal(row, "texture_data_index");
            need(source < 0xffffu && indices.emplace(source, unsigned(records.size())).second,
                 "Duplicate or reserved water cell binding");
            need(target < textures.size() / 16, "Target water texture index exceeds table");
            const auto at = u32(textures, std::size_t(target) * 16);
            const auto name = text(row, "material");
            need(!name.empty() && at < names.size() && name.size() < names.size() - at &&
                     names[at + name.size()] == 0 &&
                     std::string_view(reinterpret_cast<const char *>(names.data() + at), name.size()) == name,
                 "Target water material differs from bound texture");
            need(row.HasMember("surface_height") && row["surface_height"].IsNumber(),
                 "Water binding requires explicit surface height");
            records.push_back({row["surface_height"].GetDouble(), target, ordinal(row, "opaque_word")});
        }
    }
    std::set<unsigned> used;
    for (std::size_t p = 6; p < cells.size(); p += 8)
    {
        const auto source = u16(cells, p);
        if (source == 0xffffu)
            continue;
        need(image.lumps[0x75].bytes.empty() && image.lumps[0x76].bytes.empty(),
             "Sky routing cannot replace existing water ownership");
        if (result.binding_sha.empty())
        {
            cells[p] = cells[p + 1] = 255;
            ++result.deferred;
            continue;
        }
        const auto found = indices.find(source);
        need(found != indices.end(), "Missing source water cell binding");
        used.insert(source);
        cells[p] = std::uint8_t(found->second);
        cells[p + 1] = 0;
        ++result.mapped;
    }
    need(used.size() == records.size(), "Water binding has no source cells");
    if (!records.empty())
    {
        std::string error;
        need(emit_water_leaf_records(records, image, error), error);
        need(validate_water_leaf_records(image, error), error);
    }
    return result;
}
