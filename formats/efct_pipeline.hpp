#pragma once
#include "formats/efct.hpp"
namespace rsr
{
struct EfctPipelineOptions
{
    unsigned resolution = 64;
    std::size_t expected_effects = 0;
    bool extended_indefinite = true;
};
struct EfctPipelineReceipt
{
    std::size_t total = 0, selected = 0, parsed = 0, simulation = 0, materials = 0, sampled = 0, rendered = 0,
                pixels_visible = 0;
    std::string device;
};
// Original Alpha corpus JSONL schema, renderer float readback and deterministic
// shard/sample environment. Package spans remain borrowed only for this call.
// Always performs real GPU material/render checks; never a CPU-only green pass.
EfctPipelineReceipt run_efct_pipeline_probe(std::span<const Package> packages, std::size_t effect_package,
                                            const fs::path &output, const EfctPipelineOptions &options = {});
}
