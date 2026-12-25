// Finds the places of the plan library on the ground: it turns "cover", "flank" or "stack" for 1 soldier into a
// question to the service "world", with what the service "knowledge" honestly knows about the enemy. It also works out
// what the ground is like around a squad. Engine-free: it only uses the services' own abstract classes.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../knowledge/knowledge_api.hpp"
#include "../kernel/registry.hpp"
#include "../world/world_api.hpp"
#include "coordinator_core.hpp"
#include "places_core.hpp"

namespace npci
{
// What only a body in the game can say about weapons. Empty while nobody can.
struct BodyQuestions
{
    // The throw he would make. False when he has none or it is not safe.
    std::function<bool(Handle who, const Vec3& at, spatial::Throw& out)> plan_throw;
    // Share of the other one's full health that goes down per second at that distance in the open.
    std::function<bool(Handle who, Handle enemy, double distance, double& out)> dealt;
    std::function<bool(Handle who, Handle enemy, double distance, double& out)> taken;
    // Whether he has something for a purpose of the service "ordnance" that can be used there now.
    std::function<bool(Handle who, std::string_view purpose, const Vec3& at, Handle target)> can_use;
};

class PlaceFinder final : public SquadWorld
{
  public:
    explicit PlaceFinder(Coordinator& core);

    void configure(SquadGlueSettings settings);
    const SquadGlueSettings& settings() const;
    // Null for a service that is off. Then there are no places, or nothing is known about the enemy.
    void services(WorldApi* world, Knowledge* knowledge);
    void questions(BodyQuestions body);
    void clear();
    void gone(Handle who);

    // Kinds of places the rows of find "clip" name and the world does not know. Nobody goes to them.
    std::vector<std::string> missing_clips() const;

    // Where he stood when he was first seen at rest: his post.
    void post(Handle who, const Vec3& where, const Vec3& facing);
    bool has_post(Handle who) const;
    // What he carries in front of others: his full shield.
    void shield(Handle who, double amount);
    // The way a squad patrols. Empty takes it away.
    void patrol(SquadId squad, std::vector<Vec3> points);
    const std::vector<Vec3>& patrol_of(SquadId squad);
    // The squad may patrol and nobody said where: it makes a way through the ground around it.
    void roam(SquadId squad);

    bool place(const PlaceWish& wish, PlaceFound& out) override;
    std::vector<Sector> sectors(SquadId squad) override;
    double learned(SquadId squad, std::string_view plan) override;
    bool can_use(Handle who, std::string_view purpose, const Vec3& at, Handle target) override;
    bool ground(SquadId squad, PlayedGround& out) override;
    // 0 to 1, how much of somebody at one place is seen from the other.
    double sight(const Vec3& from, const Vec3& to) const;

    // What the ground offers in this fight. Worked out anew after the time of the settings.
    Facts ground(SquadId squad, double now);
    // How well he is hidden from everybody the squad knows, 0 to 1. -1 when nobody can say.
    double cover_of(SquadId squad, const Vec3& feet, bool crouched);
    // Members look at the places of a running search. `eyes` are theirs.
    void watch_search(SquadId squad, const std::vector<std::pair<Handle, Vec3>>& eyes);
    // A stage a map or script asks for by its row in the settings, at `where` when it has a place. False with the
    // reason when the squad or the stage is unknown.
    bool stage(SquadId squad, std::string_view name, const Vec3* where, double now, std::string& error);
    // Goes on to the next point of the patrol when the squad has reached the last one.
    void walk_patrol(SquadId squad);

  private:
    struct Memo
    {
        // Things that hold for 1 run of a plan.
        double run_since = -1;
        std::string run_plan;
        bool has_rally = false, has_choke = false, has_room = false;
        Vec3 rally, choke;
        spatial::ClearingPlan room;
        // Things that hold for 1 step.
        double step_since = -1;
        int step_variant = -1;
        std::vector<SearchTask> tasks;

        std::vector<Vec3> way;
        std::size_t next = 0;

        double ground_at = -1;
        Facts ground;
        std::vector<FrontSpot> front;
        double sectors_at = -1;
        std::vector<Sector> sectors;
    };
    struct Post
    {
        Vec3 where;
        Vec3 facing;
    };

    Memo& memo(SquadId squad);
    // The memo of the squad, with what belonged to an older plan or step thrown away.
    Memo& fresh(const PlaceWish& wish);
    const PlaceRow* row_that(std::string_view find) const;
    Walker walker(const PlaceWish& wish) const;
    std::vector<Vec3> taken(const PlaceWish& wish) const;
    std::vector<Threat> threats(SquadId squad) const;
    // Where the trouble is: the enemy asked about, else what woke the squad up.
    bool trouble(const PlaceWish& wish, Vec3& out) const;
    // Room for the whole squad around a place it shares.
    double crowd(const PlaceRow& row, SquadId squad) const;

    bool reach(const PlaceWish& wish, const PlaceRow& row, const Vec3& to, PlaceFound& out);
    bool stand(const PlaceWish& wish, const PlaceRow& row, const Vec3& where, PlaceFound& out);
    bool cover(const PlaceWish& wish, const PlaceRow& row, const Vec3& centre, double radius, const Vec3* goal,
               PlaceFound& out);
    // The place of the spot for this wish in a list with the best first: under a roof when the row wants 1.
    std::size_t choice_of(const std::vector<spatial::CoverChoice>& spots, const PlaceRow& row, int variant);
    bool near_point(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out);
    bool flank(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out);
    // The part of the front the row asks for. False when there is none he can reach in time.
    bool front(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out);
    bool cut_off(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out);
    // Holds 1 of the few ways out through which the enemy has to come.
    bool seal(const PlaceWish& wish, const PlaceRow& row, const Vec3& heading, PlaceFound& out);
    bool throw_at(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out);
    bool rally(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out);
    bool height(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out);
    bool clip_place(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out);
    bool chokepoint(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out);
    bool behind_shield(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out);
    bool search(const PlaceWish& wish, const PlaceRow& row, bool from_cover, PlaceFound& out);
    bool room(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out);
    bool patrol_place(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out);
    bool open_search(const PlaceWish& wish);

    Coordinator& core_;
    SquadGlueSettings set_;
    std::size_t routes_wanted_ = 1; // the most ways a plan of the library asks for
    WorldApi* world_ = nullptr;
    Knowledge* knowledge_ = nullptr;
    BodyQuestions body_;
    std::map<SquadId, Memo> memos_;
    std::unordered_map<Handle, Post> posts_;
    std::unordered_map<Handle, double> shields_;
    std::map<std::pair<std::uint64_t, double>, bool> roofs_; // by spot and height, the level does not change them
};

// The way of a squad and the stages of a map, for script.
void register_places(Registry& registry, Coordinator& core, PlaceFinder& places, Problems* problems = nullptr);
} // namespace npci
