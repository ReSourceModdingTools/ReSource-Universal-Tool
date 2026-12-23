#include "script_material_values.h"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace resource::materials
{
namespace
{

constexpr auto AllowedProperties = [] {
    std::uint32_t result = 0;
    for (const auto &info : PropertyCatalog)
        result |= PropertyMask(info.property);
    return result;
}();

} // namespace

std::optional<Values> Snapshot::Find(std::uint64_t session, const MaterialKey &key) const
{
    if (session == 0 || session != session_)
    {
        return std::nullopt;
    }
    const auto entry = values_.find(key);
    if (entry == values_.end())
    {
        return std::nullopt;
    }
    return entry->second;
}

ScriptValues::ScriptValues() : clientThread_(std::this_thread::get_id()) {}

bool ScriptValues::OnClientThread() const
{
    return clientThread_ == std::this_thread::get_id();
}

bool ScriptValues::BeginSession(std::uint64_t session)
{
    if (!OnClientThread() || session <= state_.session_)
    {
        return false;
    }
    state_ = Snapshot{};
    state_.session_ = session;
    allowed_.clear();
    return true;
}

bool ScriptValues::AllowMaterial(std::uint64_t session, std::uint64_t material, std::uint32_t properties)
{
    if (!OnClientThread() || session == 0 || session != state_.session_ || material == 0 || properties == 0 ||
        (properties & ~AllowedProperties) != 0)
    {
        return false;
    }
    const auto [entry, inserted] = allowed_.emplace(material, properties);
    return inserted || entry->second == properties;
}

std::uint32_t ScriptValues::SupportedProperties(std::uint64_t session, std::uint64_t material) const
{
    if (!OnClientThread() || session == 0 || session != state_.session_)
    {
        return 0;
    }
    const auto allowed = allowed_.find(material);
    return allowed == allowed_.end() ? 0 : allowed->second;
}

bool ScriptValues::Accepts(std::uint64_t session, const MaterialKey &key, Property property) const
{
    return (SupportedProperties(session, key.material) & PropertyMask(property)) != 0;
}

bool ScriptValues::Set(std::uint64_t session, const MaterialKey &key, Property property, std::array<float, 3> value,
                       unsigned components)
{
    if (!Accepts(session, key, property) || PropertyCatalog[static_cast<unsigned>(property)].width != components ||
        !std::all_of(value.begin(), value.begin() + components,
                     [](float component) { return std::isfinite(component); }) ||
        (property == Property::Cooling && value[0] != 0.0f && value[0] != 1.0f) ||
        (property == Property::CameraSlot && value[0] != 0.0f && value[0] != 1.0f && value[0] != 2.0f))
    {
        return false;
    }
    std::fill(value.begin() + components, value.end(), 0.0f);
    state_.values_[key].insert_or_assign(property, value);
    return true;
}

std::optional<std::array<float, 3>> ScriptValues::Get(std::uint64_t session, const MaterialKey &key,
                                                      Property property) const
{
    if (!Accepts(session, key, property))
        return std::nullopt;
    const auto record = state_.values_.find(key);
    if (record == state_.values_.end())
        return std::nullopt;
    const auto value = record->second.find(property);
    if (value == record->second.end())
        return std::nullopt;
    return value->second;
}

bool ScriptValues::Clear(std::uint64_t session, const MaterialKey &key, Property property)
{
    if (!Accepts(session, key, property))
    {
        return false;
    }
    const auto record = state_.values_.find(key);
    if (record != state_.values_.end())
    {
        record->second.erase(property);
        if (record->second.empty())
        {
            state_.values_.erase(record);
        }
    }
    return true;
}

bool ScriptValues::ForgetEntity(std::uint64_t session, std::uint32_t index, std::uint32_t serial)
{
    if (!OnClientThread() || session == 0 || session != state_.session_)
    {
        return false;
    }
    for (auto entry = state_.values_.begin(); entry != state_.values_.end();)
    {
        const auto &key = entry->first;
        if (key.entityIndex == index && key.entitySerial == serial)
        {
            entry = state_.values_.erase(entry);
        }
        else
        {
            ++entry;
        }
    }
    return true;
}

std::optional<Snapshot> ScriptValues::Publish(std::uint64_t session) const
{
    if (!OnClientThread() || session == 0 || session != state_.session_)
    {
        return std::nullopt;
    }
    return state_;
}

bool SnapshotPublisher::Publish(const ScriptValues &source, std::uint64_t session)
{
    auto values = source.Publish(session);
    if (!values)
    {
        return false;
    }
    auto immutable = std::make_shared<const Snapshot>(std::move(*values));
    std::atomic_store_explicit(&snapshot_, std::move(immutable), std::memory_order_release);
    return true;
}

std::shared_ptr<const Snapshot> SnapshotPublisher::Acquire() const
{
    return std::atomic_load_explicit(&snapshot_, std::memory_order_acquire);
}

void SnapshotPublisher::Clear()
{
    std::atomic_store_explicit(&snapshot_, std::shared_ptr<const Snapshot>{}, std::memory_order_release);
}

} // namespace resource::materials
