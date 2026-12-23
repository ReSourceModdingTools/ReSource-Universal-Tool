#pragma once

#include <cstdint>
#include <memory>

namespace resource::materials
{
class Snapshot;
}

namespace resource::materials::host
{

// Renderer-only reads. Supply the session to Snapshot::Find before using it.
std::shared_ptr<const Snapshot> AcquireSnapshot();
std::uint64_t CurrentSession();

struct OwnerIdentity
{
    std::uint64_t session;
    std::uint32_t generation;
    std::uint32_t entityIndex;
    std::uint32_t entitySerial;
    const void *renderable;
    std::uint64_t model;
};

// An exact match to a previously approved actor and the authored demo model.
// Safe to call from producer and render-replay threads.
bool ResolveOrdinaryOwner(const void *renderable, const void *modelHeader, std::uint64_t expectedModel,
                          OwnerIdentity &result) noexcept;

} // namespace resource::materials::host

// These exports are called by a host adapter on the client thread. The adapter
// supplies strictly increasing map generations and only verified packed routes.
extern "C"
{
    __declspec(dllexport) bool ResourceMaterial_BeginSession(std::uint64_t session);
    __declspec(dllexport) bool ResourceMaterial_AllowMaterial(std::uint64_t session, const char *route,
                                                              std::uint64_t material, std::uint32_t properties);
    __declspec(dllexport) bool ResourceMaterial_ForgetEntity(std::uint64_t session, std::uint32_t index,
                                                             std::uint32_t serial);
    __declspec(dllexport) bool ResourceMaterial_EndSession(std::uint64_t session);
}
