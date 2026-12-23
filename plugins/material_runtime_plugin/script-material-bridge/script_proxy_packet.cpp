#include "script_proxy_packet.h"

#include <cmath>

namespace resource::materials
{
namespace
{
constexpr auto Opacity = PropertyMask(Property::Opacity);
constexpr auto Translation = PropertyMask(Property::Translation);
constexpr std::uint32_t RPT1Cookie = 0x31545052;
}

std::optional<resource_heat::ProxyRow> ResolveRPT1(const Snapshot &script, std::uint64_t session,
                                                   const MaterialKey &material, std::uint32_t generation,
                                                   std::uint32_t required,
                                                   const std::optional<resource_heat::ProxyRow> &native)
{
    if (generation == 0 || (required != Opacity && required != (Opacity | Translation)))
    {
        return std::nullopt;
    }
    resource_heat::ProxyRow row{};
    row.generation = generation;
    if (native && native->generation == generation && (native->writes & ~required) == 0)
    {
        row = *native;
    }
    if (const auto values = script.Find(session, material))
    {
        if (const auto opacity = values->find(Property::Opacity); opacity != values->end())
        {
            row.opacity = opacity->second[0];
            row.writes |= Opacity;
        }
        if (const auto translation = values->find(Property::Translation);
            (required & Translation) && translation != values->end())
        {
            row.translation[0] = translation->second[0];
            row.translation[1] = translation->second[1];
            row.writes |= Translation;
        }
    }
    if (row.writes != required || !std::isfinite(row.opacity) || !std::isfinite(row.translation[0]) ||
        !std::isfinite(row.translation[1]))
    {
        return std::nullopt;
    }
    return row;
}

std::optional<resource_heat::DrawInputs> BuildOrdinaryRPT1(const Snapshot &script, std::uint64_t session,
                                                           const MaterialKey &material, std::uint32_t generation,
                                                           std::uint32_t required,
                                                           const std::optional<resource_heat::ProxyRow> &native)
{
    const auto row = ResolveRPT1(script, session, material, generation, required, native);
    if (!row)
    {
        return std::nullopt;
    }
    resource_heat::DrawInputs inputs{};
    inputs.command.control[0] = RPT1Cookie;
    inputs.command.control[1] = generation;
    inputs.command.ordinary = *row;
    return inputs;
}

} // namespace resource::materials
