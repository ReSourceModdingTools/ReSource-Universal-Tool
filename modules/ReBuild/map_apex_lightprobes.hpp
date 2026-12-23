#pragma once
// Apex Legends rBSP v47 (retail S3) baked light probes and the per-instance CBufModelInstance record
// the original model pixel shaders read (ambientSH / skyDir / packedSunData / cubemap ID).
// rBSP v47 lump layouts (checked against retail .bsp_lump bytes; they hold for every v47 map):
//   0x65 LIGHTPROBES                    48 B: int16 sh[3][4] (R,G,B x (x,y,z,average)), int16 sky[4]
//                                             (xyz sky dir * visibility, w sun visibility),
//                                             uint8 weight[4], int16 light[4] (0x36 row - ambient rows,
//                                             -1 empty), u32 dynamic lights (0 on disk)
//   0x66 STATIC_PROP_LIGHTPROBE_INDICES  4 B: one probe index per sprp row
//   0x67 LIGHTPROBE_TREE                 8 B: u32 tag (type=tag&3; 0..2 split axis, 3 leaf), u32 value;
//                                             child and reference indices are absolute lump rows
//   0x68 LIGHTPROBE_REFERENCES          20 B: float origin[3], u32 probe, int16 cubemap, int16 unused
//   0x04 LIGHTPROBE_PARENT_INFOS        28 B: +0x00 brush model, +0x10 ref count, +0x14 tree head,
//                                             +0x18 tree node count
// Fixed point: all 16 int16 values of a probe (SH and sky) are x 1/8192.
// A tree leaf has no size limit; the game's search keeps a fixed stack, so the tree depth is what is bounded
// (lumps.light_probe_tree.max_depth in formats/profiles/formats/rbsp47.json).
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace rsr::map
{
struct ApexProbeProfile
{
    static constexpr unsigned parents = 4, probes = 0x65, indices = 0x66, tree = 0x67, refs = 0x68;
    // sh_unit, sky_unit: int16 fixed-point unit of the ambient SH rows and of the sky row (1.0 = 8192). The S3
    // loaders for entities and static props scale all 16 values alike and
    // the model pixel shader applies no further factor.
    static constexpr unsigned sh_unit = 8192, sky_unit = 8192;
};

#pragma pack(push, 1)
struct ApexProbe48
{
    std::int16_t sh[3][4];
    std::int16_t sky[4];
    std::uint8_t weight[4];
    std::int16_t light[4];
    std::uint32_t pad;
};
#pragma pack(pop)
static_assert(sizeof(ApexProbe48) == 48);

struct ApexLightProbeSet
{
    struct Node
    {
        std::uint32_t tag{}, value{};
    };
    struct Ref
    {
        float origin[3]{};
        std::uint32_t probe{};
        std::int16_t cubemap{-1};
    };
    std::vector<ApexProbe48> probes;
    // Per sprp row (lump 0x66), as stored; empty when the lump is absent. A value past probes.size() is kept:
    // the game lights that one prop without a probe, so every reader checks the range.
    std::vector<std::uint32_t> prop_probe;
    std::vector<Node> tree;                      // world probe k-d tree (lump 0x67)
    std::vector<Ref> refs;                       // leaf references (lump 0x68)
    std::uint32_t tree_head{};                   // root node (LIGHTPROBE_PARENT_INFOS world record)
    std::uint32_t world_lights{};                // WORLD_LIGHTS (0x36) record count, informational
    std::vector<std::uint8_t> world_light_bytes; // optional RLP1 tail, raw lump 0x36
    bool has_tree() const { return !tree.empty() && !refs.empty() && tree_head < tree.size(); }
};

// Validates and copies the raw lumps. prop_rows is the sprp instance count: 0x66 holds one index per row, and
// a different count or a row past the probe count is reported in `warnings` without dropping the other rows.
// Any anomaly adds a warning, so a strict caller can require none. Returns false when neither probes nor world
// lights are usable.
bool apex_lightprobes_from_lumps(std::span<const std::uint8_t> probes, std::span<const std::uint8_t> prop_indices,
                                 std::span<const std::uint8_t> tree, std::span<const std::uint8_t> refs,
                                 std::span<const std::uint8_t> parents, std::span<const std::uint8_t> world_lights,
                                 std::size_t prop_rows, ApexLightProbeSet &out, std::vector<std::string> &warnings);

// "RLP1" sidecar written beside the imported .bsp (like the lightmap atlas) so the editor
// keeps probe data across project saves without re-reading the lumps.
bool save_apex_lightprobes(const std::filesystem::path &, const ApexLightProbeSet &);
// Cached per path (and file time); null when missing or malformed.
std::shared_ptr<const ApexLightProbeSet> load_apex_lightprobes(const std::string &path);

// Nearest world probe reference to pos: a best-first search over the whole tree, as the game's,
// not only the leaf that holds pos. The game stops after the first finished leaf once 100 references were
// tested; this search finishes, so it returns the nearest reference in every case. Returns the reference index
// or -1.
int apex_lightprobe_lookup(const ApexLightProbeSet &, const float pos[3]);

// 256-byte CBufModelInstance record (layout reflected identically by all 221 S3 model PS: size 208).
struct ModelInstanceGpu
{
    float rows[12];
    float prev[12];
    float diffuse_modulation[4];
    std::uint32_t foliage_cubemap;
    std::int32_t lightmap_id;
    float material_frame;
    std::uint32_t dual_color_mask;
    float sh[3][4];
    float sky_dir[3];
    std::uint32_t packed_sun;
    std::uint32_t packed_light[4];
    std::uint8_t pad[48];
};
static_assert(sizeof(ModelInstanceGpu) == 256);

// Probe lighting -> record lighting fields, as the S3 loader publishes them: SH rows x 1/8192 with
// the reshape of rows whose direction term exceeds their average, skyDir, packedSunData float bits and
// packedLightData (the lights with a weight, holes closed, handle = light + worldlights::reserved, the row of
// worldlights::build).
void apex_probe_lighting(const ApexProbe48 &, ModelInstanceGpu &);
}
