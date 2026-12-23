#pragma once

#include "script_material_values.h"
#include "lstar_render_input.h"

#include <cstdint>
#include <optional>

namespace resource::materials
{

// Merge script overrides with the renderer's resolved values for this material.
// The same operation applies to a verified sparse batch row before t127 upload.
std::optional<resource_heat::ProxyRow> ResolveRPT1(const Snapshot &script, std::uint64_t session,
                                                   const MaterialKey &material, std::uint32_t generation,
                                                   std::uint32_t required,
                                                   const std::optional<resource_heat::ProxyRow> &native = std::nullopt);

std::optional<resource_heat::DrawInputs> BuildOrdinaryRPT1(
    const Snapshot &script, std::uint64_t session, const MaterialKey &material, std::uint32_t generation,
    std::uint32_t required, const std::optional<resource_heat::ProxyRow> &native = std::nullopt);

} // namespace resource::materials
