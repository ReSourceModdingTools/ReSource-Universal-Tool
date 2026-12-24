// Where an opponent may be after it was lost, and how a squad looks for it. The belief starts from the last
// perceived place with its error and spreads as fast as the opponent was seen to move. A look that finds nobody
// takes weight away from a place. A sector is clear only when every spot of every place in it was seen.
// Engine-free.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

#include "knowledge_api.hpp"
#include "settings_section.hpp"

namespace npci
{
struct SearchSettings
{
    double heading_weight = 0.6; // how much likelier the direction it ran in is
    double seed_radius = 150;    // spread of the belief when the last perception was exact
    double core_share = 0.8;     // the share of the weight that counts as "it is in there"
    double walk_speed = 120;
    double sprint_speed = 300;
    double search_speed = 150; // how fast searchers move, to weigh a near place against a likely one
    double clear_chance = 0.8; // a look at least this good counts as having seen the spot
    double give_up_uncertainty = 0.7;
    double give_up_after = 60;  // seconds without a new perception
    double least_duration = 12; // uncertainty alone does not end a search before this
    double reach_time = 6;      // seconds of running the places around a lost opponent have to cover
    double look_interval = 0.5; // seconds between 2 looks of the squad at the places a lost opponent may be in
    double look_angle = 60;   // degrees off his view direction that a soldier watches while he looks for somebody
    double look_chance = 0.5;   // how likely 1 such look finds somebody who is there
    double reveal_step = 32;    // how exactly the edge is found behind which somebody comes into view
};

void read_search_settings(const Json* object, SearchSettings& out, SettingsReport& report);

class BeliefModel
{
  public:
    // `last` is what the holder knows of the opponent, see Memory::contact.
    void seed(const SearchSettings& settings, const Contact& last, const std::vector<SearchPlace>& places, double now);
    // The opponent may have moved on since the last call.
    void spread(double now);
    // Somebody looked at `share_seen` of the place and would have seen it with `see_chance`. `done`: that was the
    // last part of it.
    void looked(std::uint32_t place, double see_chance, double share_seen, bool done);
    // More ground came into reach. What is known stays: every weight moves to the nearest new place, and a place
    // that was cleared stays so.
    void widen(const std::vector<SearchPlace>& places);
    // A reason to think it stayed within this circle, such as smoke it made.
    void favour(const Vec3& centre, float radius, double factor);
    double weight(std::uint32_t place) const;
    bool empty() const;
    // The ways from 1 place to the next, with the weight that is about to take each.
    struct Way
    {
        Vec3 from, to;
        double weight = 0;
    };
    std::vector<Way> ways() const;
    double uncertainty(const SearchSettings& settings) const;
    Belief result(const SearchSettings& settings) const;

  private:
    struct Link
    {
        std::size_t to = 0;
        float length = 0;
    };
    struct Place
    {
        std::uint32_t id = 0;
        Vec3 position;
        double weight = 0;
        bool cleared = false;
        std::vector<Link> links;
    };
    void link(const std::vector<SearchPlace>& places);
    void normalize();
    std::vector<std::size_t> core(const SearchSettings& settings) const;

    Handle who_ = kNoHandle;
    double speed_ = 0;
    double updated_ = 0;
    std::vector<Place> places_;
};

struct Searcher
{
    Handle who = kNoHandle;
    Vec3 position;
};

class Search
{
  public:
    // False when nobody ever perceived the target or there is nothing to look at.
    bool begin(const SearchSettings& settings, const Contact& last, const std::vector<SearchPlace>& places,
               double now);
    // 1 task per pair, a soldier left over works alone. A pair keeps its place until it is seen or released.
    std::vector<SearchTask> tasks(const SearchSettings& settings, const std::vector<Searcher>& searchers);
    // True when this look completed a sector; `sector` then names it.
    bool spot_seen(const SearchSettings& settings, std::uint32_t place, std::uint32_t spot, double see_chance,
                   std::uint32_t& sector);
    void reported(std::uint32_t sector, double now);
    void release(Handle searcher);
    // The target, or a sign of where it is, was perceived again.
    void evidence(const SearchSettings& settings, const Contact& last, bool in_sight, double now);
    // True when the phase changed.
    bool update(const SearchSettings& settings, double now);
    // False when no search runs. The next update reports it.
    bool give_up();
    void end();

    SearchState state(const SearchSettings& settings) const;
    const BeliefModel& belief() const;

  private:
    struct Place
    {
        SearchPlace place;
        std::vector<bool> seen;
        Handle check = kNoHandle;
        Handle cover = kNoHandle;
        bool all_seen() const;
    };
    bool sector_clear(std::uint32_t sector) const;

    SearchPhase phase_ = SearchPhase::none;
    SearchPhase told_ = SearchPhase::none; // what the last update said
    Handle target_ = kNoHandle;
    double started_ = 0;
    double evidence_ = 0;
    std::map<std::uint32_t, Place> places_;
    std::map<std::uint32_t, double> reported_;
    BeliefModel belief_;
};
} // namespace npci
