// Original bindings derived from the hash-bound S3 profile.
#include "modules/ReBuild/map_water_profile.hpp"
#include <stdexcept>
namespace rsr::map
{
bool make_s3_depth_blend_water_profile(const CompileResult &scene, S3WaterProfileBindings &out, std::string &error)
{
    error.clear();
    try
    {
        if (!scene.success || scene.water_volumes.empty())
            throw std::runtime_error("S3 water profile requires successfully compiled fluid volumes");
        S3WaterProfileBindings pending;
        pending.meshes.reserve(scene.water_volumes.size());
        pending.opaque_row_words.assign(scene.water_volumes.size(), 0);
        for (const auto &water : scene.water_volumes)
        {
            if (water.material >= scene.materials.size())
                throw std::runtime_error("Water profile references an absent material");
            bsp::WaterRenderMeshBinding binding;
            binding.range_ordinal = 2;
            // The pipeline replaces this with the actually allocated atlas page.
            binding.lightmap_index = -1;
            // Byte 1 is the cubemap row. append_water_bsp_render replaces it from the map's cubemap samples.
            binding.mesh_bytes10_21 = std::array<std::uint8_t, 12>{2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
            binding.sort_words4_6 = std::array<std::uint16_t, 2>{0, 3};
            std::array<bsp::WaterRenderVertexBinding, 4> vertices;
            for (auto &vertex : vertices)
            {
                // First texel center in the4x4 constant atlas. It stays in
                // normalized range even with the native1x1 realtime fallback.
                vertex.uv_at20 = {.125, .125};
                vertex.tangent = {1, 0, 0};
                vertex.tangent_sign = false;
                vertex.color = {255, 255, 255, 255};
            }
            binding.vertices = vertices;
            pending.meshes.push_back(std::move(binding));
        }
        pending.warnings = {
            "Experimental S3 depth-blend water profile; material/shader providers and in-game behavior require "
            "validation.",
            "Water surfaces require a compatible world depth-blend material with the measured two-UV/tangent vertex "
            "contract; arbitrary shaders are not verified.",
            "Water leaf-record offset4 is emitted as an explicit opaque zero. Identified S3 camera/material/render "
            "consumers do not read it; its universal semantic meaning is not asserted.",
            "Water material-sort word6 uses the measured inclusive vertex-span correlation (quad3); its downstream "
            "native consumer was not identified.",
            "Water uses a native fullbright atlas preset, not scene-baked lighting. Reflection/refraction and "
            "underwater rendering require user-run game validation."};
        out = std::move(pending);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
