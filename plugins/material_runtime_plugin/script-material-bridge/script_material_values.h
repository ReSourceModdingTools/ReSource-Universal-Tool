#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <thread>
#include <tuple>

namespace resource::materials
{

enum class Property : unsigned
{
    Opacity,
    Translation,
    Tint,
    Scale,
    Cooling,
    StartTime,
    CameraSlot,
};

struct PropertyInfo
{
    Property property;
    std::string_view name;
    unsigned width;
};

inline constexpr std::array PropertyCatalog{
    PropertyInfo{Property::Opacity, "opacity", 1},
    PropertyInfo{Property::Translation, "translation", 2},
    PropertyInfo{Property::Tint, "tint", 3},
    PropertyInfo{Property::Scale, "scale", 2},
    PropertyInfo{Property::Cooling, "cooling", 1},
    PropertyInfo{Property::StartTime, "start_time", 1},
    PropertyInfo{Property::CameraSlot, "camera_slot", 1},
};

// PropertyMask and catalog lookups index PropertyCatalog by enum value.
static_assert([] {
    for (std::size_t i = 0; i < PropertyCatalog.size(); ++i)
        if (static_cast<std::size_t>(PropertyCatalog[i].property) != i)
            return false;
    return PropertyCatalog.size() <= 32;
}());

constexpr std::uint32_t PropertyMask(Property property)
{
    const auto bit = static_cast<unsigned>(property);
    return bit < PropertyCatalog.size() ? std::uint32_t{1} << bit : 0;
}

struct MaterialKey
{
    std::uint64_t material{};
    std::uint32_t entityIndex{};
    std::uint32_t entitySerial{};

    friend bool operator<(const MaterialKey &a, const MaterialKey &b)
    {
        return std::tie(a.material, a.entityIndex, a.entitySerial) <
               std::tie(b.material, b.entityIndex, b.entitySerial);
    }
};

using Values = std::map<Property, std::array<float, 3>>;

class Snapshot
{
  public:
    std::optional<Values> Find(std::uint64_t session, const MaterialKey &key) const;

  private:
    friend class ScriptValues;
    std::uint64_t session_{};
    std::map<MaterialKey, Values> values_;
};

// Construct on the client thread. Only immutable snapshots cross to the renderer.
class ScriptValues
{
  public:
    ScriptValues();

    bool BeginSession(std::uint64_t session);
    bool AllowMaterial(std::uint64_t session, std::uint64_t material, std::uint32_t properties);
    std::uint32_t SupportedProperties(std::uint64_t session, std::uint64_t material) const;
    bool Set(std::uint64_t session, const MaterialKey &key, Property property, std::array<float, 3> value,
             unsigned components);
    std::optional<std::array<float, 3>> Get(std::uint64_t session, const MaterialKey &key, Property property) const;
    bool Clear(std::uint64_t session, const MaterialKey &key, Property property);
    bool ForgetEntity(std::uint64_t session, std::uint32_t index, std::uint32_t serial);
    std::optional<Snapshot> Publish(std::uint64_t session) const;

  private:
    bool OnClientThread() const;
    bool Accepts(std::uint64_t session, const MaterialKey &key, Property property) const;

    std::thread::id clientThread_;
    Snapshot state_;
    std::map<std::uint64_t, std::uint32_t> allowed_;
};

// Owned by the host. The script thread publishes and the renderer acquires.
class SnapshotPublisher
{
  public:
    bool Publish(const ScriptValues &source, std::uint64_t session);
    std::shared_ptr<const Snapshot> Acquire() const;
    void Clear();

  private:
    std::shared_ptr<const Snapshot> snapshot_;
};

} // namespace resource::materials
