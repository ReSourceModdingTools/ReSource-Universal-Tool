// The record of the dead, and the bodies some of them left. Engine-free: the game is reached through RemainsHands.
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../data/settings_json.hpp"
#include "../kernel/kernel.hpp"
#include "../kernel/registry.hpp"
#include "remains_api.hpp"

namespace npci
{
struct RemainsSettings
{
    double keep_seconds = 0; // 0: for the whole level
    std::string keep_bodies, pose_body, remove_body, convar; // rows of script-bridge.json, empty: not used
    std::string light_weapon;
    std::string body_event;                                  // what the scripts publish for a body
    std::string weapon_event;                                // and for a weapon that lies there now
    std::vector<std::pair<std::string, std::string>> convars;
};

// False when the text cannot be used at all.
bool read_remains_settings(std::string_view text, RemainsSettings& out, Problems& problems);

class RemainsHands
{
  public:
    // False when the scripts cannot do it.
    virtual bool pose(Handle body, const std::string& clip, const Vec3& at, double yaw, double until_s) = 0;
    virtual bool take_away(Handle body) = 0;
    // False when the entity is gone.
    virtual bool where(Handle body, Vec3& out) const = 0;

  protected:
    ~RemainsHands() = default;
};

class RemainsCore final : public Remains
{
  public:
    RemainsCore(Kernel& kernel, RemainsHands& hands) : kernel_(kernel), hands_(hands)
    {
    }

    void configure(RemainsSettings settings)
    {
        settings_ = std::move(settings);
    }
    const RemainsSettings& settings() const
    {
        return settings_;
    }
    // A new level: nobody has died in it.
    void clear();
    void tick(double now);

    void died(Handle who, const Vec3& place, SquadId squad, int team);
    // Comes before or after the word of his death.
    void left_body(Handle who, Handle body);

    std::vector<Remain> near(const Vec3& place, float radius) const override;
    bool mark_found(std::uint64_t id, Handle by) override;
    std::vector<Remain> all() const override;
    Handle body(std::uint64_t id) const override;
    bool is_body(Handle who) const override;
    bool pose_body(Handle body, const std::string& clip, const Vec3& at, double yaw, double until_s) override;
    bool remove(std::uint64_t id) override;

  private:
    struct Row
    {
        Remain remain;
        Handle body = kNoHandle;
    };

    const Row* row(std::uint64_t id) const;

    Kernel& kernel_;
    RemainsHands& hands_;
    RemainsSettings settings_;
    std::vector<Row> rows_;            // the oldest first
    std::map<Handle, Handle> waiting_; // who: his body, until the word of his death
    std::uint64_t next_ = 1;
    double now_ = 0;
};

void register_remains(Registry& registry, RemainsCore& core, Problems* problems);
} // namespace npci
