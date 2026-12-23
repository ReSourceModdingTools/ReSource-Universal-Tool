#include "material_contract_packets.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace resource::materials
{
namespace
{

bool IsUnit(float value)
{
    return std::isfinite(value) && value >= 0.0f && value <= 1.0f;
}

} // namespace

std::optional<resource_heat::DrawInputs> BuildOrdinaryDamageArrowRPT1(const Snapshot &script, std::uint64_t session,
                                                                      const MaterialKey &material,
                                                                      std::uint32_t generation)
{
    const auto values = script.Find(session, material);
    if (generation == 0 || !values)
        return std::nullopt;
    const auto opacity = values->find(Property::Opacity);
    const auto tint = values->find(Property::Tint);
    if (opacity == values->end() || tint == values->end() || !IsUnit(opacity->second[0]) ||
        !std::all_of(tint->second.begin(), tint->second.end(), IsUnit))
        return std::nullopt;

    resource_heat::DrawInputs inputs{};
    inputs.command.control = {0x31545052, generation, 0, 0};
    auto &row = inputs.command.ordinary;
    row.opacity = opacity->second[0];
    row.writes = PropertyMask(Property::Opacity) | PropertyMask(Property::Tint);
    row.generation = generation;
    // RPT1 write mask 5 interprets the last three lanes as float3 tint.
    static_assert(sizeof(row.reserved) == sizeof(tint->second));
    std::memcpy(row.reserved, tint->second.data(), sizeof(row.reserved));
    return inputs;
}

std::optional<SonarTintCommand> BuildOrdinarySON1(const Snapshot &script, std::uint64_t session,
                                                  const MaterialKey &material, std::uint32_t generation)
{
    const auto values = script.Find(session, material);
    if (generation == 0 || !values)
        return std::nullopt;
    const auto tint = values->find(Property::Tint);
    if (tint == values->end() ||
        !std::all_of(tint->second.begin(), tint->second.end(), [](float v) { return std::isfinite(v) && v >= 0.0f; }))
        return std::nullopt;
    return SonarTintCommand{{0x314E4F53, generation, 0, 0}, {tint->second, generation}};
}

std::optional<BatchedSonarTint> BuildBatchedSON1(const Snapshot &script, std::uint64_t session, std::uint64_t material,
                                                 std::uint32_t generation, const std::vector<SonarInstance> &owners,
                                                 const std::vector<std::uint16_t> &selectedRows)
{
    if (!generation || !material || selectedRows.empty() || selectedRows.size() > 65536 ||
        selectedRows.size() != owners.size())
        return std::nullopt;

    const auto largest = *std::max_element(selectedRows.begin(), selectedRows.end());
    BatchedSonarTint result{{{0x314E4F53, generation, 0, 0}, {}},
                            std::vector<SonarTintRow>(static_cast<std::size_t>(largest) + 1)};
    std::vector<bool> selected(result.rows.size());
    for (const auto row : selectedRows)
    {
        if (selected[row])
            return std::nullopt;
        selected[row] = true;
    }

    std::map<std::uint16_t, MaterialKey> cacheOwners;
    for (const auto &instance : owners)
    {
        if (instance.owner.material != material || !instance.owner.entitySerial || !instance.renderCache ||
            instance.renderCache >= 0x2000 || instance.gpuRow > largest || !selected[instance.gpuRow] ||
            result.rows[instance.gpuRow].generation)
            return std::nullopt;
        const auto [previous, inserted] = cacheOwners.emplace(instance.renderCache, instance.owner);
        if (!inserted && (previous->second < instance.owner || instance.owner < previous->second))
            return std::nullopt;
        const auto packet = BuildOrdinarySON1(script, session, instance.owner, generation);
        if (!packet)
            return std::nullopt;
        result.rows[instance.gpuRow] = packet->ordinary;
    }
    return result;
}

std::optional<BeaconPhaseCommand> BuildOrdinaryHSP1(const Snapshot &script, std::uint64_t session,
                                                    const MaterialKey &material)
{
    const auto values = script.Find(session, material);
    if (!values)
        return std::nullopt;
    const auto cooling = values->find(Property::Cooling);
    const auto startTime = values->find(Property::StartTime);
    if (cooling == values->end() || startTime == values->end() ||
        (cooling->second[0] != 0.0f && cooling->second[0] != 1.0f) || !std::isfinite(startTime->second[0]))
        return std::nullopt;
    return BeaconPhaseCommand{0x31505348, static_cast<std::uint32_t>(cooling->second[0]), startTime->second[0], 0};
}

std::optional<ScriptUVCommand> BuildOrdinaryVUV1(const Snapshot &script, std::uint64_t session,
                                                 const MaterialKey &material, std::uint32_t generation,
                                                 Property component)
{
    if (generation == 0 || (component != Property::Translation && component != Property::Scale))
        return std::nullopt;
    const auto values = script.Find(session, material);
    if (!values)
        return std::nullopt;
    const auto uv = values->find(component);
    if (uv == values->end() || !std::isfinite(uv->second[0]) || !std::isfinite(uv->second[1]))
        return std::nullopt;
    return ScriptUVCommand{{0x31565556, generation, 0, 0}, {{uv->second[0], uv->second[1]}, generation, 0}};
}

} // namespace resource::materials
