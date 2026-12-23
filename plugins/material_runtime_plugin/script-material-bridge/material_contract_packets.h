#pragma once

#include "script_proxy_packet.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace resource::materials
{

// CPU layouts from the ReSource compiler's generated pixel shaders.
// These encode resolved values only. A renderer must separately prove the
// material, program, owner, and free slots before binding any of them.
struct SonarTintRow
{
    std::array<float, 3> tint;
    std::uint32_t generation;
};

struct SonarTintCommand
{
    std::array<std::uint32_t, 4> control;
    SonarTintRow ordinary;
};

struct SonarInstance
{
    MaterialKey owner;
    std::uint16_t renderCache;
    std::uint16_t gpuRow;
};

struct BatchedSonarTint
{
    SonarTintCommand command;
    std::vector<SonarTintRow> rows;
};

struct BeaconPhaseCommand
{
    std::uint32_t cookie;
    std::uint32_t cooling;
    float startTime;
    std::uint32_t reserved;
};

struct ScriptUVRow
{
    std::array<float, 2> value;
    std::uint32_t generation;
    std::uint32_t reserved;
};

struct ScriptUVCommand
{
    std::array<std::uint32_t, 4> control;
    ScriptUVRow ordinary;
};

static_assert(sizeof(SonarTintRow) == 16 && offsetof(SonarTintRow, generation) == 12);
static_assert(sizeof(SonarTintCommand) == 32 && offsetof(SonarTintCommand, ordinary) == 16);
static_assert(sizeof(BeaconPhaseCommand) == 16 && offsetof(BeaconPhaseCommand, startTime) == 8);
static_assert(sizeof(ScriptUVRow) == 16 && offsetof(ScriptUVRow, generation) == 8);
static_assert(sizeof(ScriptUVCommand) == 32 && offsetof(ScriptUVCommand, ordinary) == 16);

// Only complete overrides yield an ordinary packet. These builders do not
// supply gameplay defaults or re-use a value from another session/entity.
std::optional<resource_heat::DrawInputs> BuildOrdinaryDamageArrowRPT1(const Snapshot &script, std::uint64_t session,
                                                                      const MaterialKey &material,
                                                                      std::uint32_t generation);
std::optional<SonarTintCommand> BuildOrdinarySON1(const Snapshot &script, std::uint64_t session,
                                                  const MaterialKey &material, std::uint32_t generation);
// The caller supplies the exact selected stream and its verified lifetime
// mapping. Reject incomplete or ambiguous joins before emitting any rows.
std::optional<BatchedSonarTint> BuildBatchedSON1(const Snapshot &script, std::uint64_t session, std::uint64_t material,
                                                 std::uint32_t generation, const std::vector<SonarInstance> &owners,
                                                 const std::vector<std::uint16_t> &selectedRows);
std::optional<BeaconPhaseCommand> BuildOrdinaryHSP1(const Snapshot &script, std::uint64_t session,
                                                    const MaterialKey &material);
std::optional<ScriptUVCommand> BuildOrdinaryVUV1(const Snapshot &script, std::uint64_t session,
                                                 const MaterialKey &material, std::uint32_t generation,
                                                 Property component);

} // namespace resource::materials
