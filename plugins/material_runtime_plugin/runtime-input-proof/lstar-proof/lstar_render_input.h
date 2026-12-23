#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <thread>
#include <tuple>
#include <vector>

namespace resource_heat
{

struct FrameView
{
    std::uint64_t frame;
    std::uint32_t view;
    std::uint32_t generation;
};

struct Lifetime
{
    std::uint32_t index;
    std::uint32_t serial;
    friend bool operator<(const Lifetime &a, const Lifetime &b) noexcept
    {
        return std::tie(a.index, a.serial) < std::tie(b.index, b.serial);
    }
};

struct EntityMaterial
{
    Lifetime renderable;
    Lifetime weapon;
    std::uint64_t material;
    friend bool operator<(const EntityMaterial &a, const EntityMaterial &b) noexcept
    {
        return std::tie(a.renderable, a.weapon, a.material) < std::tie(b.renderable, b.weapon, b.material);
    }
};

struct ModelRow
{
    EntityMaterial owner;
    std::uint16_t renderCache;
    std::uint16_t finalRow;
};

struct alignas(16) ProxyRow
{
    float translation[2]{};
    float opacity{};
    std::uint32_t writes{};
    std::uint32_t generation{};
    std::uint32_t reserved[3]{};
};

struct ProxyCommand
{
    std::array<std::uint32_t, 4> control{};
    ProxyRow ordinary{};
};

static_assert(sizeof(ProxyRow) == 32 && sizeof(ProxyCommand) == 48,
              "Must match the generated Pixel Shader GPU buffers");

struct DrawInputs
{
    ProxyCommand command;
    std::vector<ProxyRow> sidecar;
};

// Populate on the client thread with values from its verified L-STAR phase
// provider. The sealed value is read-only once handed to a renderer thread.
class Snapshot
{
  public:
    std::optional<DrawInputs> Ordinary(FrameView frame, std::uint64_t material, const EntityMaterial &visible) const;
    std::optional<DrawInputs> Batched(FrameView frame, std::uint64_t material, const std::vector<ModelRow> &packed,
                                      const std::vector<std::uint16_t> &stream) const;

  private:
    friend class ClientFrame;
    const ProxyRow *Lookup(FrameView frame, std::uint64_t material, const EntityMaterial &owner) const;
    FrameView view_{};
    std::uint64_t optInMaterial_{};
    std::map<EntityMaterial, ProxyRow> values_;
};

class ClientFrame
{
  public:
    ClientFrame(FrameView view, std::uint64_t optInMaterial);
    bool Record(const EntityMaterial &owner, float nativePhase);
    std::optional<Snapshot> Seal();

  private:
    std::thread::id owner_;
    Snapshot frame_;
    bool sealed_{};
    bool valid_{};
};

} // namespace resource_heat
