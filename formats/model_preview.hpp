#pragma once
#include "foundation/core.hpp"
#include "studio_model.hpp"
#include <array>
#include <optional>

namespace rsr
{
using PreviewVec3 = std::array<float, 3>;
// Source column-vector affine matrix: consecutive rows of [rotation | translation].
using PreviewMatrix = std::array<float, 12>;
struct PreviewInfluence
{
    std::uint32_t bone = 0;
    float weight = 0;
};
struct PreviewVertex
{
    PreviewVec3 position{}, normal{};
    std::array<float, 2> uv{};
    std::array<float, 2> uv2{}, uv3{};
    std::uint32_t color = 0xffffffff, packed_tbn = 0;
    std::vector<PreviewInfluence> influences;
    std::array<float, 4> native_float_tangent{};
    bool native_float_frame = false;
};
struct PreviewSubmesh
{
    std::uint32_t first_vertex = 0, vertex_count = 0, first_index = 0, index_count = 0;
    std::uint32_t lod = 0, bodypart = 0, bodymodel = 0, material_slot = 0;
    std::uint64_t vertex_flags = 0;
};
struct PreviewMaterial
{
    std::string name;
    std::uint64_t guid = 0;
};
struct PreviewBone
{
    std::string name;
    std::int32_t parent = -1;
    PreviewVec3 position{}, scale{}, euler{};
    std::array<float, 4> rotation{};
    PreviewMatrix local{}, world{}, inverse_bind{};
};
struct PreviewAttachment
{
    std::string name;
    std::uint32_t flags = 0, bone = 0;
    PreviewMatrix local{}, world{};
};
struct PreviewBodypart
{
    std::string name;
    std::int32_t base = 0;
    std::vector<std::string> models;
};
struct ModelPreview
{
    std::string name;
    std::uint64_t source_guid = 0;
    std::vector<PreviewVertex> vertices;
    // Global indices; draw submeshes with base-vertex zero.
    std::vector<std::uint32_t> indices;
    std::vector<PreviewSubmesh> submeshes;
    std::vector<PreviewMaterial> materials;
    std::vector<std::vector<std::uint16_t>> skin_families;
    std::vector<std::string> skin_names; // Family zero is implicitly Default.
    std::vector<PreviewBodypart> bodyparts;
    std::vector<float> lod_distances;
    std::vector<PreviewBone> bones;
    std::vector<PreviewAttachment> attachments;
    PreviewVec3 bounds_min{}, bounds_max{};
    std::optional<PreviewVec3> eye_position; // studio header eye position; empty when the model names none
    // Native studio header flags and authored fade distance (0 = none); used by the retail static-prop fade.
    std::uint32_t studio_flags = 0;
    float fade_distance = 0;
    std::vector<std::string> warnings;
    // Original search order for path-named materials (TF2/loose Studio models).
    std::vector<std::string> material_search_paths;
};
// The vertices a picture of the model shows, each once: LOD 0 with the first model of every body part.
template <class Visit> void each_shown_vertex(const ModelPreview &model, Visit visit)
{
    std::vector<bool> seen(model.vertices.size());
    for (const auto &part : model.submeshes)
    {
        if (part.lod || part.bodymodel)
            continue;
        for (std::size_t i = part.first_index, end = i + part.index_count; i < end && i < model.indices.size(); ++i)
            if (const auto at = model.indices[i]; at < seen.size() && !seen[at])
            {
                seen[at] = true;
                visit(model.vertices[at]);
            }
    }
}
ModelPreview parse_studio_model_preview(std::span<const std::uint8_t> rmdl, std::span<const std::uint8_t> vg);
ModelPreview parse_studio_model_preview(std::span<const std::uint8_t> rmdl, std::span<const std::uint8_t> vg,
                                        const NativeModelProfile &);
ModelPreview preview_model(const Package &, const Asset &);
std::string model_preview_blocker(const Package &, const Asset &);
void test_model_preview();
}
