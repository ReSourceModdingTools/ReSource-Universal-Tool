// S3 worldlights::Record (Mod_LoadWorldLights); lump version 0 as in retail S3 maps.
// Rows, order and falloff: bsp::s3_lumps::lights, shared with maps that are not baked. Leave realtime
// selectors empty to avoid applying the same direct contribution twice. Runtime intensity parity unknown.
void emit_world_lighting(const CompileResult &scene, bsp::Container &image, const BakedLightingOptions &options)
{
    auto &lights = image.lumps[0x36];
    auto &cubes = image.lumps[42];
    auto &tweaks = image.lumps[0x55];
    need(lights.bytes.empty() && cubes.bytes.empty() && tweaks.bytes.empty(),
         "Lighting would replace existing native records");
    lights.bytes = bsp::s3_lumps::lights(scene);
    tweaks.bytes = worldlights::tweak_table(lights.bytes);
    if (!options.cube_samples.empty())
    {
        // See map_source_cubemap_runtime.cpp. Preserve full rows
        // and order, including the unresolved final 4 bytes.
        std::ifstream input(options.cube_samples, std::ios::binary | std::ios::ate);
        const std::streamoff size = input.tellg();
        need(size > 0 && std::uintmax_t(size) / 16 <= lightmap_format().max_cubemaps && size % 16 == 0,
             "Expected 1.." + std::to_string(lightmap_format().max_cubemaps) +
                 " raw S3 cubemap samples (signed 16-bit probe cubemap index)");
        cubes.bytes.resize(std::size_t(size));
        input.seekg(0);
        need(bool(input.read(reinterpret_cast<char *>(cubes.bytes.data()), size)), "Cannot read cubemap samples");
    }
}

void project_world_lighting(bsp::Container &image)
{
    auto &lights = image.lumps[0x36];
    auto &cubes = image.lumps[42];
    auto &tweaks = image.lumps[0x55];
    need(!cubes.version && !cubes.four_cc && cubes.bytes.size() % 16 == 0 &&
             cubes.bytes.size() / 16 <= lightmap_format().max_cubemaps,
         "Invalid baked cubemap sample stream");
    need(!lights.version && !lights.four_cc && worldlights::valid(lights.bytes), "Invalid baked S3 world lights");
    const std::size_t rows = lights.bytes.size() / sizeof(worldlights::Record);
    const auto &environment = bsp::s3_lumps::profile();
    // Environment prefix as written by bsp::s3_lumps::append_environment: ambient rows, then their suns.
    std::size_t ambients = 0;
    while (ambients < rows && worldlights::read(lights.bytes, ambients).type == environment.ambient_type)
        ++ambients;
    need(2 * ambients <= rows, "Baked ambient world lights lack their sun rows");
    need(!tweaks.version && !tweaks.four_cc && tweaks.bytes == worldlights::tweak_table(lights.bytes),
         "Baked tweak light table differs from the script-tweakable world lights");
    for (std::size_t i = 0; i < rows; ++i)
    {
        const auto row = worldlights::read(lights.bytes, i);
        need((i < ambients) || (i < 2 * ambients && row.type == environment.sun_type) ||
                 (i >= 2 * ambients && worldlights::valid_cone(row) && worldlights::valid_falloff(row)),
             "Unsupported baked world light");
        for (unsigned c = 0; c < 3; ++c)
            need(std::isfinite(row.position[c]) && std::isfinite(row.direction[c]) && std::isfinite(row.rgb[c]) &&
                     row.rgb[c] >= 0,
                 "Invalid baked world light component");
    }
    lights = {};
    tweaks = {};
    cubes = {};
}

// RUT policy for authored probes: closest L2A int3, first ordinal on ties.
// See map_apex_lightprobes.hpp (L68 +16) and map_source_cubemap_runtime.cpp.
std::vector<Vec3> cube_origins(const Bytes &rows)
{
    need(rows.size() / 16 <= lightmap_format().max_cubemaps && rows.size() % 16 == 0, "Invalid probe cubemap source");
    std::vector<Vec3> result;
    result.reserve(rows.size() / 16);
    auto coord = [&](std::size_t p) {
        return double(std::bit_cast<std::int32_t>(d(rows, p)));
    };
    for (std::size_t p = 0; p < rows.size(); p += 16)
        result.push_back({coord(p), coord(p + 4), coord(p + 8)});
    return result;
}

std::int16_t nearest_cube(const std::vector<Vec3> &positions, Vec3 origin)
{
    double best = std::numeric_limits<double>::infinity();
    std::int16_t selected = -1;
    for (std::size_t i = 0; i < positions.size(); ++i)
    {
        auto delta = positions[i] - origin;
        const double distance = dot(delta, delta);
        if (distance < best)
        {
            best = distance;
            selected = std::int16_t(i);
        }
    }
    return selected;
}
