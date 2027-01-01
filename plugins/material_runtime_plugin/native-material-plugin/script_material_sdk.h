#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

class IClientEntityList;
class IClientEntity;
class IPluginSystem;
class ISquirrelVMBridge;

namespace resource::materials
{
class ScriptValues;
struct MaterialKey;
enum class Property : unsigned;
}

namespace resource::materials::sdk
{

struct Host
{
    // Return the client-thread store and nonzero session for the current map.
    ScriptValues *(*activeValues)(std::uint64_t &session);
    // Approve the exact generated material route and return its inventory GUID.
    bool (*resolveMaterial)(std::string_view route, std::uint64_t &material);
    // Publish after a successful client-thread write or clear.
    void (*onWrite)(std::uint64_t session, const MaterialKey &key, IClientEntity &entity) = nullptr;
    // The SDK invokes this callback once per new client script VM.
    void (*onClientVMReady)() = nullptr;
    bool (*startObservation)() = nullptr;
    void (*observationStatus)(char *output, std::size_t capacity) = nullptr;
    bool (*enableBinding)() = nullptr;
    bool (*enableBindingFor)(std::uint64_t material) = nullptr;
    std::optional<std::array<float, 3>> (*readDefault)(std::uint64_t material, Property property) = nullptr;
    std::optional<std::array<float, 3>> (*readEngine)(const MaterialKey &key, Property property,
                                                      IClientEntity &entity) = nullptr;
    std::optional<std::array<float, 3>> (*readCatalogEngine)(std::string_view id, Property property,
                                                             IClientEntity &entity) = nullptr;
    const char *(*projectWorldDecal)(std::string_view route, const std::array<float, 3> &position,
                                     const std::array<float, 3> &normal, float scale, float fadeDelay,
                                     float fadeDuration) = nullptr;
    // The handle is of a live client entity.
    bool (*setCloakLook)(std::uint32_t entityHandle, bool on) = nullptr;
    void (*enableLiveMaterials)(bool on) = nullptr;
    bool (*selectModel)(std::uint64_t session, const MaterialKey &key, std::string_view model) = nullptr;
};

// Call with initialized PluginSDK interfaces on the audited client build.
bool Install(IPluginSystem &plugins, IClientEntityList &entities, ISquirrelVMBridge &vm, Host host);
void Remove(IPluginSystem &plugins);

} // namespace resource::materials::sdk
