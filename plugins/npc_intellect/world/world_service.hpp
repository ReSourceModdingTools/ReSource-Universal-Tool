// The service behind world_api.hpp, on any navigation source and any rays. Engine-free: the plugin gives it the
// running game, a test gives it a few walls. What only the game can do comes in through WorldPorts.
#pragma once

#include <deque>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "../../../foundation/ai_spatial/lines.hpp"
#include "../../../foundation/ai_spatial/sidecar.hpp"
#include "../kernel/kernel.hpp"
#include "../kernel/registry.hpp"
#include "opponent_watch.hpp"
#include "world_api.hpp"
#include "world_settings.hpp"

namespace npci
{
// Each may be empty. The service then does without.
struct WorldPorts
{
    std::function<bool()> loaded; // whether a mesh is there
    std::function<void(Event)> publish;
    std::function<bool(std::string_view)> wanted; // for events that happen per query
    // The Item tells whom the job serves, so what the soldiers near a player need goes first, and by when it has to be
    // done to be worth anything.
    std::function<void(int, std::function<bool()>, Item)> add_job;
    std::function<double()> clock; // real seconds
    std::function<std::uint32_t(Handle)> traverses; // of this person, 0: not known
    std::function<bool(Handle, Vec3&)> position_of;
    std::function<int(Handle)> team_of;
    std::function<spatial::PolyKey(spatial::PolyKey)> salted; // a file's polygon number to the running mesh's
    std::function<bool(const std::string&, std::string&, std::string&)> read_file; // name, bytes, error
    std::function<bool(Handle, const spatial::CoverSpot&, std::string&)> hold;
    std::function<void(Handle)> release;
    std::function<bool(Handle, const spatial::Leg&, std::string&)> follow;
    std::function<void(Handle)> unfollow;
    std::function<void(Handle, Handle, double)> look; // who looks, at whom, the share of the body that shows
    std::function<void(const Observation&)> observed; // what a player did with cover, for the knowledge module
    std::function<void(std::function<bool()>, Item)> add_idle_job; // for work that waits until nothing else is to do
    // Runs the work on another thread and what it returns on this one. The work holds copies only.
    std::function<void(std::function<std::function<void()>()>)> background;
    // name, bytes, error. Called on the other thread.
    std::function<bool(const std::string&, const std::string&, std::string&)> write_file;
    std::function<spatial::PolyKey(spatial::PolyKey)> unsalted; // the reverse of `salted`
    std::function<std::vector<spatial::Line>()> lines; // the ziplines that can be ridden now
    std::function<bool(Handle, std::vector<Vec3>&)> line_points; // of 1 line, as it hangs now
    std::function<std::string(Handle)> thrown_weapon; // the name of the grenade weapon this NPC carries
};

enum class AreaState : std::uint8_t
{
    waiting,
    working,
    ready
};
const char* name_of(AreaState state);
struct Area
{
    std::uint64_t id = 0;
    Vec3 centre;
    float radius = 0;
    AreaState state = AreaState::waiting;
    std::vector<spatial::PolyKey> pending; // the nearest last
    std::size_t total = 0;
    double asked = 0;
};
// How much of an opponent a soldier sees, as it was handed on last.
struct OpponentLook
{
    double exposed = 1;
    double seen = 0; // game time of the sighting it was worked out for
};
struct CoverObject
{
    Vec3 centre;
    float radius = 0;
    Handle carrier = kNoHandle; // who carries it, for a shield
    Vec3 offset;                // from the carrier, turned with him
};
// An opponent as a squad believes in him.
struct Believed
{
    struct Place
    {
        Vec3 position;
        double weight = 1; // all of an opponent sum to 1
    };
    Handle who = kNoHandle;
    std::vector<Place> places;
    bool seen = false; // somebody of the squad perceives him now, at the first place
    // Damage per second of the weapon he was seen with, by distance, from near to far. The last point is the end of
    // its range. Empty: nobody knows his weapon.
    std::vector<std::pair<double, double>> curve;
};
const char* name_of(SearchKind kind);
// A search on another thread, as it is told to script.
struct RunningSearch
{
    std::uint64_t ticket = 0;
    SearchKind kind = SearchKind::route;
    Handle who = kNoHandle;
    double asked = 0, until = 0;
};
// A record of the game's own list of places its NPCs run from.
struct GameDanger
{
    std::string id;
    Handle source = kNoHandle;
    int team = 0; // whom it spares
    Vec3 position, velocity;
    float radius = 0;
    double created = 0;
    std::string weapon; // empty: not known
};
struct NotedClaim
{
    Claim claim;
    double until = 0; // game time, 0: until it is dropped
};
// A doorway something stands in the way of: a door, a barrier, a crate.
struct ClosedPassage
{
    spatial::Threshold threshold;
    Handle by = kNoHandle;
};

class WorldService final : public WorldApi
{
  public:
    WorldService(spatial::NavSource& nav, spatial::TraceSource& traces, WorldPorts ports);
    WorldService(const WorldService&) = delete;
    WorldService& operator=(const WorldService&) = delete;

    void configure(WorldSettings settings);
    const WorldSettings& settings() const;
    // Once per tick, before any query.
    void begin(double now);
    // Another level: nothing learned holds any longer.
    void reset();
    // Jobs that are still queued end at their next step.
    void stop();
    void removed(Handle who);

    // Script and engine side state.
    bool set_body(const spatial::Body& body, std::string& error);
    const std::deque<Area>& areas() const;
    void clear_areas();
    const std::map<std::uint64_t, double>& compromised() const; // spot to game time
    void clear_compromised();
    const std::map<Handle, CoverObject>& objects() const;
    void clear_objects();
    void clear_dangers();
    spatial::InfluenceMap& layers();
    const spatial::NavSource& nav() const;
    double now() const;
    bool load_sidecar(const std::string& name, std::string& error); // an empty name lets go of the one in use
    const std::string& sidecar_name() const;
    // What is known now, as a file. A bake command uses the same call.
    spatial::Sidecar make_sidecar() const;
    std::uint32_t rules_crc() const;
    std::size_t known_spots() const;
    void forget_spots();
    std::size_t known_sights() const;
    void forget_sights();
    std::uint64_t rays() const;
    void set_rays(std::uint64_t count);
    std::uint64_t queries() const;
    void set_queries(std::uint64_t count);
    std::uint64_t claims() const;
    bool set_claims(std::uint64_t count); // only upward, or 2 claims would get the same number
    bool raise_revision(std::uint64_t to);
    bool held_cover(Handle who, spatial::CoverSpot& out) const;
    bool followed(Handle who, spatial::Leg& out) const;
    spatial::CoverState cover_state(Handle who) const;
    // A soldier's or his squad's knowledge of an opponent. Kept until a job has time for it; only the newest counts.
    // `own`: the soldier perceived it, so what the opponent does with cover is judged from where the soldier stands.
    void watch_opponent(Handle viewer, SquadId squad, const Contact& contact, bool own);
    const std::map<OpponentWatch::Pair, OpponentLook>& looks() const;
    void set_looks(Handle viewer, const std::vector<std::pair<Handle, double>>& looks); // until the next sighting
    const OpponentWatch& opponents() const;
    void set_opponents(Handle viewer, const std::vector<std::pair<Handle, CoverUse>>& uses);
    void set_opponent_settings(const OpponentSettings& settings);
    // What feeds the layers. True when it is time to tell what the soldier's squad believes, with feed_opponents.
    bool think(Handle soldier, SquadId squad, float yaw);
    void feed_opponents(Handle soldier, SquadId squad, const std::vector<Believed>& opponents);
    void note_loss(const Vec3& where, int team);
    void note_hit(Handle soldier);
    void note_aim(Handle soldier, const Vec3& target); // teammates stay out of the line for a moment
    // The game's whole list as it is now.
    void mirror_dangers(const std::vector<GameDanger>& list);
    const DangerRow& danger_row(const std::string& weapon) const;
    // The level's name, for the file of what was worked out. Empty: nothing is written.
    void set_level(const std::string& name);
    std::string made_sidecar_name() const;
    bool surveyed() const; // every polygon of the level is worked out
    void survey_again();
    const std::map<std::uint64_t, ClosedPassage>& closed_passages() const;
    std::vector<NotedClaim> noted_claims(Handle holder) const;
    std::vector<RunningSearch> searches() const;
    // For whoever cannot be called back, such as a script: the answer waits until found_search takes it, or for
    // work.area_seconds.
    std::uint64_t search_and_keep(const SearchAsk& ask);
    bool found_search(std::uint64_t ticket, SearchAnswer& out);
    void tune(const WorldSettings& settings); // numbers that change nothing already worked out
    // Why the last hold_cover or follow_corridor said no.
    const std::string& refusal() const;
    const WorldPorts& ports() const;

    bool ready() const override;
    bool last_open() const override;
    const spatial::Body& body() const override;
    float run_speed() const override;
    std::uint64_t revision() const override;
    bool ground(const Vec3& point, spatial::Place& out) const override;
    bool walk_clear(const Vec3& from, const Vec3& to) const override;
    float travel_seconds(const Walker& walker, const Vec3& to) override;
    spatial::CoverAnswer cover(const Walker& walker, const spatial::CoverQuery& query, std::size_t wanted) override;
    bool cover_spot(std::uint64_t id, spatial::CoverSpot& out) const override;
    spatial::CoverState test_cover(Handle who, const spatial::CoverSpot& spot, const std::vector<Threat>& threats,
                                   Handle& by) override;
    void mark_compromised(std::uint64_t spot, float seconds) override;
    spatial::Exposure exposure(const Vec3& feet, spatial::Stance stance, const std::vector<Threat>& threats) override;
    bool sees(const Vec3& eye, const Vec3& target) override;
    bool can_hit(const Vec3& muzzle, const Vec3& target) override;
    bool level_clear(const Vec3& from, const Vec3& to, Vec3& stop) override;
    bool visible_part(const Vec3& eye, const Vec3& feet, spatial::Stance stance, Vec3& out, double& share) override;
    spatial::Sight visibility(const Vec3& a, const Vec3& b) override;
    bool sound_path(const Vec3& from, const Vec3& to, SoundPath& out) override;
    std::vector<Wall> sound_walls(const Vec3& from, const Vec3& to) override;
    std::vector<spatial::Reveal> reveals(const std::vector<Vec3>& way, const std::vector<Vec3>& points) override;
    spatial::Route route(const Walker& walker, const Vec3& to, const RouteWish& wish) override;
    std::vector<spatial::Route> routes(const Walker& walker, const Vec3& to, const RouteWish& wish,
                                       std::size_t wanted) override;
    std::vector<spatial::Route> flank(const Walker& walker, const Vec3& target, float yaw, float half,
                                      float distance_low, float distance_high, const RouteWish& wish,
                                      std::size_t wanted) override;
    bool limit_of_advance(const spatial::Route& route, const std::vector<Threat>& threats, float speed, Vec3& where,
                          float& distance) override;
    bool route_intact(const spatial::Route& route) const override;
    spatial::Route repair(const spatial::Route& route, const Walker& walker, const RouteWish& wish) override;
    spatial::Interception intercept(const Walker& walker, const std::vector<Vec3>& way, float target_speed,
                                    float lead) override;
    std::uint64_t search(const SearchAsk& ask, SearchDone done) override;
    void drop_search(std::uint64_t ticket) override;
    bool searching(std::uint64_t ticket) const override;
    std::vector<spatial::Vantage> vantage(const Walker& walker, const spatial::VantageQuery& query, float max_seconds,
                                          std::size_t wanted) override;
    spatial::RallyPoint rally(const Walker& a, const Walker& b, const std::vector<Threat>& threats) override;
    std::vector<spatial::EntrySpot> entries(const Vec3& objective, const std::vector<std::string>& kinds,
                                            const std::vector<Threat>& threats, const std::vector<Vec3>& taken,
                                            std::size_t wanted) override;
    std::vector<spatial::Threshold> thresholds(const Vec3& centre, float radius) override;
    spatial::ClearingPlan clearing(const Vec3& from, const Vec3& through, std::size_t people) override;
    const spatial::TerrainGraph& terrain(const Vec3& centre, float radius) override;
    std::vector<Vec3> dead_ground(const Walker& walker, const std::vector<Threat>& threats,
                                  float max_seconds) override;
    spatial::WayOut way_out(const Walker& walker, int team, const std::vector<Threat>& threats) override;
    std::vector<spatial::ClipPlace> clip_places(const Walker& walker, const std::string& kind, const Vec3& around,
                                                float within, const std::vector<Vec3>& taken,
                                                std::size_t wanted) override;
    bool clip_fits(const std::string& kind, const Vec3& feet, float yaw) override;
    bool clip_place_kind(const std::string& kind) const override;
    std::vector<spatial::DropPlace> drop_places(const Vec3& around, float nearest, float farthest,
                                                const std::vector<Threat>& unseen_by, float sky, float room,
                                                std::size_t wanted, bool* unfinished = nullptr) override;
    std::vector<spatial::Ride> ziplines() const override;
    bool line_points(Handle line, std::vector<Vec3>& out) const override;
    spatial::Throw throw_arc(const ThrowWish& wish) override;
    const spatial::Projectile* projectile(const std::string& id) const override;
    std::string thrown_by(Handle npc) const override;
    std::string grenade_of(Handle npc) const override;
    std::string grenade_at(const std::string& danger) const override;
    spatial::Prediction predict(const Vec3& position, const Vec3& velocity, const std::string& projectile,
                                float fuse_left, Handle ignore) override;
    void set_danger(const spatial::Zone& zone) override;
    bool remove_danger(const std::string& id) override;
    const std::vector<spatial::Zone>& dangers() const override;
    float danger_at(const Vec3& feet, int team, float delay, float seconds) const override;
    spatial::Escape escape(const Walker& walker, int team, float health, const std::vector<Threat>& threats,
                           const std::vector<Vec3>& taken) override;
    bool add_influence(const std::string& layer, int side, const Vec3& centre, float radius, float amount) override;
    float influence(const std::string& layer, int side, const Vec3& where) const override;
    std::vector<FrontPlace> front(Handle member) const override;
    bool front_crossing(Handle member, const spatial::Route& route, FrontPlace& out) const override;
    void add_object(Handle entity, const Vec3& centre, float radius) override;
    bool remove_object(Handle entity) override;
    void prepare(const Vec3& centre, float radius) override;
    void regenerate(const Vec3& centre, float radius) override;
    Claim claim_spot(const Vec3& position, float spacing) override;
    Claim claim_way(const spatial::Route& route, double start, float hold) override;
    Claim claim_lane(const Vec3& muzzle, const Vec3& target, float half_width) override;
    Claim claim_threshold(const spatial::Threshold& threshold) override;
    Claim claim_target(const Vec3& where, float radius, std::uint64_t key) override;
    bool conflict(const Claim& a, const Claim& b) const override;
    void note_claim(Handle holder, const Claim& claim, double until) override;
    void drop_claims(Handle holder) override;
    bool hold_cover(Handle npc, const spatial::CoverSpot& spot) override;
    void release_cover(Handle npc) override;
    bool follow_corridor(Handle npc, const spatial::Leg& leg) override;
    void unfollow(Handle npc) override;

  private:
    // The game's rays with smoke and shields on top.
    class Rays final : public spatial::TraceSource
    {
      public:
        Rays(spatial::TraceSource& traces, const spatial::DangerMap& danger, const double& now);
        spatial::Hit line(const Vec3& from, const Vec3& to, spatial::Ray kind, Handle ignore) override;
        spatial::Hit hull(const Vec3& from, const Vec3& to, const Vec3& mins, const Vec3& maxs, spatial::Ray kind,
                          Handle ignore) override;

      private:
        spatial::TraceSource& traces_;
        const spatial::DangerMap& danger_;
        const double& now_;
    };
    // What 1 query may take. A question that ran out of time gets more when it is asked again, so it is answered
    // in the end however large it is.
    class Work
    {
      public:
        Work(WorldService& service, const char* what, Handle who);
        ~Work();
        Work(const Work&) = delete;
        Work& operator=(const Work&) = delete;
        // True until this share of the time is gone.
        spatial::More until(double share);
        void ran_out(bool open);

      private:
        WorldService& service_;
        std::pair<std::string, Handle> key_;
        double start_ = 0, seconds_ = 0;
        bool open_ = false;
    };
    // What was worked out about 1 polygon. The shape tells whether it is still the same ground.
    struct Known
    {
        std::uint64_t revision = 0, shape = 0;
        bool has_spots = false, has_thresholds = false;
        std::vector<spatial::CoverSpot> spots;
        std::vector<spatial::Threshold> thresholds;
    };
    struct Terrain
    {
        Vec3 centre;
        float radius = 0;
        std::uint64_t revision = 0;
        bool whole = false;
        double asked = 0;
        spatial::TerrainGraph graph;
    };

    using ReportKey = std::tuple<Handle, Handle, bool>; // the soldier, the opponent, whether he perceived it himself
    struct Report
    {
        SquadId squad = kNoSquad;
        Contact contact;
    };
    // Whoever shares what they know, or the soldier alone; then the opponent.
    using GroupKey = std::tuple<SquadId, Handle, Handle>;
    struct Noted
    {
        Vec3 position;
        double time = 0;
    };

    // A soldier who decides, as he was last.
    struct Thinker
    {
        SquadId squad = kNoSquad;
        double thought = -1;
        Vec3 position;
        float yaw = 0;
        double shield_looked = -1;
        Handle ahead = kNoHandle; // what he may be carrying
        Vec3 ahead_offset, ahead_from;
    };
    // Whoever shares what they know, or the soldier alone.
    using Circle = std::pair<SquadId, Handle>;
    struct CircleFeed
    {
        int side = 0; // below 0, so it is no team
        double fed = -1;
        bool busy = false;
    };
    // What an opponent's weapon does over distance, for the threat layer.
    struct Range
    {
        std::vector<std::pair<double, double>> curve; // empty: not known, it falls evenly to 0 at `reach`
        double peak = 0;                              // of the curve
        float reach = 0;                              // beyond it nothing is laid on the ground
        float share(float away) const;                // of what he does where he does most
    };
    struct Feeding
    {
        struct Source
        {
            Believed::Place place;
            std::shared_ptr<const Range> range;
        };
        std::uint64_t run = 0;
        Circle circle;
        int team = 0;
        std::vector<Source> sources;
        std::vector<Vec3> members;
        std::unordered_map<spatial::PolyKey, float> threat;
        // The source being laid out.
        spatial::Place from;
        std::vector<spatial::PolyKey> keys;
        bool started = false, guessed = false;
    };
    // Lines of sight a circle would like to know, for spare time.
    struct SightRound
    {
        std::deque<std::pair<spatial::PolyKey, float>> wanted; // from where, how far
        std::vector<spatial::PolyKey> left;                    // of the first
        bool started = false;
    };
    struct DoorLook
    {
        double looked = -1;
        bool probing = false;
    };
    // What both sides have on 1 polygon.
    struct Balance
    {
        float own = 0, enemy = 0;
    };
    struct Sides
    {
        int team = 0, circle = 0; // circle 0: he and his squad know of nobody
    };
    struct SearchBoard; // what the other thread works on
    struct Search;
    struct KeptAnswer
    {
        double until = 0;
        SearchAnswer answer;
    };
    // What lies on the ground for 1 person.
    struct Laid
    {
        const LayerUse* use = nullptr;
        std::vector<const std::unordered_map<spatial::PolyKey, float>*> amounts;
    };
    using Ground = std::vector<Laid>;
    struct DoorRound
    {
        std::uint64_t run = 0;
        Circle circle;
        std::vector<Vec3> around;
        std::vector<spatial::Threshold> doorways;
        bool gathered = false;
    };
    // Something known spots lean on that can be moved.
    struct Leaning
    {
        Vec3 at, spot;
        float radius = 0;
    };
    struct Mirrored
    {
        Vec3 from, velocity;
        double time = 0;
        bool flies = false;
        std::string grenade;
    };
    struct Heard
    {
        std::vector<Vec3> points;
        float extra = 0;
        bool found = false;
    };

    static Circle circle_of(Handle soldier, SquadId squad);
    // Whom a job for this circle serves: the squad, or the soldier who is alone.
    static std::uint32_t about(const Circle& circle);
    Item item_for(const Area& area) const;
    spatial::More for_a_while() const; // the share of time 1 step of a job may take
    std::shared_ptr<const Range> range_of(const Believed& opponent) const;
    Sides sides_of(Handle member) const;
    Balance balance(const Sides& sides, spatial::PolyKey polygon) const;
    int team_of(Handle who) const;
    bool same_team(Handle a, Handle b) const;
    void raise_around(const char* layer, int side, const std::map<spatial::PolyKey, float>& amounts);
    bool feed_step(Feeding& feeding);
    void feed_dangers();
    void want_sights(const Circle& circle, spatial::PolyKey from, float reach);
    bool sight_step(const Circle& circle);
    Ground ground_for(Handle who) const;
    static float sum_of(const Ground& ground, spatial::PolyKey polygon, float LayerUse::*weight);
    void lay_on(spatial::CoverQuery& query) const;
    void lay_on(spatial::RouteQuery& query, Handle who) const;
    void lay_on(spatial::EscapeQuery& query) const;
    std::vector<std::pair<spatial::PolyKey, float>> zone_ground(const spatial::Zone& zone, double at) const;
    std::vector<spatial::TimeCost> claim_costs(Handle who) const;
    std::vector<spatial::TimeCost> door_costs() const;
    void drop_own_claims(std::map<Handle, std::vector<std::uint64_t>>& own, Handle holder);
    void expire_claims();
    spatial::RouteQuery route_query(const Walker& walker, const RouteWish& wish) const;
    void finish(spatial::Route& route, const Walker& walker, const RouteWish& wish, const spatial::More& more);
    // The limit of advance and where to look at the end of each leg.
    static void look_ahead(spatial::Route& route, spatial::ExposureTracer& tracer, const std::vector<Threat>& threats,
                           const spatial::Body& body, float speed, const spatial::RouteSettings& settings,
                           const spatial::More& more);
    static void work_on(SearchBoard& board); // on the other thread
    void add_search_job(const Search& search);
    bool search_step(std::uint64_t ticket);
    bool copy_ground(Search& search);
    bool look_for_spots(Search& search);
    void restart_search(Search& search);
    void answer_search(std::uint64_t ticket);
    void end_search(const std::shared_ptr<Search>& search, SearchAnswer answer);
    void end_late_searches();
    void drop_searches(Handle who); // kNoHandle: all of them
    void note_corridor(Handle npc, const spatial::Leg& leg);
    void check_corridors();
    void corridor_answer(Handle npc, std::uint64_t ticket, std::uint64_t run, const spatial::Path& path);
    void lose_corridor(Handle npc);
    void note_leaning(const std::vector<spatial::CoverSpot>& spots);
    bool door_step(DoorRound& round);
    void look_at_leaning();
    void look_at_doorways(const Circle& circle);
    void set_passage(const spatial::Threshold& threshold, Handle by);
    void look_for_shield(Handle who, Thinker& thinker);
    void let_go_of_shield(Handle carrier);
    void shield_spots(Handle entity, const CoverObject& object, const std::vector<Threat>& threats, Handle who,
                      std::vector<spatial::CoverSpot>& out);
    void look_after_survey();
    bool survey_step();
    void save_sidecar();
    std::uint32_t mesh_crc() const;
    void forget_level();

    double clock() const;
    void publish(Event event) const;
    bool wanted(const char* kind) const;
    spatial::Mover mover_of(const Walker& walker) const;
    Known& known(const spatial::NavPolygon& polygon);
    const std::vector<spatial::CoverSpot>& spots_of(const spatial::NavPolygon& polygon);
    const std::vector<spatial::Threshold>& thresholds_of(const spatial::NavPolygon& polygon);
    // False when time ran out first.
    bool gather_spots(const std::vector<spatial::PolyKey>& polygons, const spatial::More& more,
                      std::vector<spatial::CoverSpot>& out);
    void object_spots(const Vec3& centre, float radius, const std::vector<Threat>& threats,
                      Handle who, std::vector<spatial::CoverSpot>& out);
    void drop_marked(std::vector<spatial::CoverSpot>& spots) const;
    std::vector<spatial::CoverSpot> way_spots(const spatial::Place& from, const std::vector<spatial::PathGoal>& goals,
                                              const spatial::Mover& mover, const std::vector<Threat>& threats,
                                              Handle who, Work& work);
    // The polygons of a way, then those next to it.
    static std::vector<spatial::PolyKey> beside_way(const spatial::NavSource& nav, const spatial::Path& path);
    // What is known already of the ground between, without the polygons in `taken`, and what stands around.
    void spots_between(const spatial::Place& from, const std::vector<spatial::PathGoal>& goals,
                       const std::vector<Threat>& threats, Handle who, std::set<spatial::PolyKey> taken,
                       std::vector<spatial::CoverSpot>& spots);
    std::vector<spatial::TimeCost> danger_costs(Handle who) const;
    spatial::PathQuery corridor_query(Handle npc, const spatial::Place& from, const spatial::PathGoal& goal) const;
    bool find_thresholds_near(const Vec3& centre, float radius, const spatial::More& more,
                              std::vector<spatial::Threshold>& out);
    void queue(Area& area);
    bool step(std::uint64_t area);
    bool watch_step(Handle viewer);
    void look_at(Handle viewer, const Vec3& from, const Contact& contact);
    void hand_look(Handle viewer, Handle who, double exposed) const;
    void tell(Handle viewer, SquadId squad, const Contact& contact, const CoverNews& news);
    void prune_opponents();
    void forget_opponents();
    void restart_areas();
    void look_at_lines();
    bool line_step(std::uint64_t round);
    void forget(const Vec3& centre, float radius);
    void changed(const char* cause);
    spatial::Route tell(spatial::Route route, const Walker& walker) const;

    spatial::LinkedNav nav_; // the mesh of the game with the ziplines as links
    spatial::TraceSource& traces_;
    WorldPorts ports_;
    WorldSettings settings_;
    spatial::Body body_;
    double now_ = 0;
    spatial::DangerMap danger_;
    Rays rays_;
    spatial::ExposureTracer tracer_;
    spatial::VisibilityMap visibility_;
    spatial::InfluenceMap influence_;
    std::unordered_map<spatial::PolyKey, Known> known_;
    std::unordered_map<std::uint64_t, spatial::CoverSpot> spots_;
    std::deque<Area> areas_;
    std::list<Terrain> terrains_;
    std::map<std::uint64_t, double> marked_;
    std::map<Handle, CoverObject> objects_;
    std::map<Handle, spatial::CoverWatch> watches_;
    std::map<Handle, double> watched_since_; // when the watch began to remember what it tested
    std::map<Handle, spatial::CoverState> states_;
    std::map<Handle, spatial::CoverSpot> held_;
    std::map<Handle, spatial::Leg> followed_;
    std::map<std::pair<std::string, Handle>, double> patience_;
    OpponentWatch opponents_;
    std::map<OpponentWatch::Pair, OpponentLook> looks_;
    std::map<ReportKey, Report> reports_;
    std::deque<ReportKey> report_order_;
    std::map<GroupKey, Noted> noted_;
    std::string sidecar_, refusal_;
    std::uint64_t mesh_revision_ = 0, own_revision_ = 1, next_area_ = 1, next_claim_ = 0, queries_ = 0;
    std::uint64_t rays_from_ = 0, rays_base_ = 0;
    double influenced_ = -1;
    bool last_open_ = false, stopped_ = false;
    std::vector<spatial::Line> lines_, lines_left_; // the ziplines as last seen, and those not laid out yet
    std::vector<spatial::LineLink> line_links_;     // of those laid out so far
    std::uint64_t line_round_ = 0, lines_mesh_ = 0;
    double lines_looked_ = -1;
    std::set<Handle> watching_; // viewers whose reports a job looks at

    std::uint64_t run_ = 1; // of the level: work begun in an earlier one is dropped
    std::map<Handle, Thinker> thinkers_;
    std::map<Circle, CircleFeed> circles_;
    int next_side_ = -1;
    std::map<Circle, SightRound> sights_; // each has a job
    std::map<Circle, DoorLook> door_looks_;
    std::map<std::uint64_t, std::shared_ptr<Search>> searches_; // by ticket
    std::map<std::uint64_t, KeptAnswer> kept_answers_;
    std::map<Handle, std::vector<NotedClaim>> noted_claims_;
    std::map<Handle, std::vector<std::uint64_t>> corridor_claims_, cover_claims_, aim_claims_;
    std::map<Handle, std::uint64_t> repairs_; // the ticket of the search whose answer counts
    std::uint64_t next_ticket_ = 1;
    std::map<std::uint64_t, ClosedPassage> closed_;
    std::map<std::uint64_t, spatial::Threshold> was_closed_; // sight through these is not for a file
    std::map<Handle, Leaning> leaning_;
    std::map<Handle, Leaning> moving_;
    std::map<Handle, Handle> shields_; // carrier to what he carries
    std::map<std::string, Mirrored> mirrored_;
    std::map<std::pair<spatial::PolyKey, spatial::PolyKey>, Heard> heard_;
    std::string level_;
    std::vector<spatial::PolyKey> survey_left_;
    std::size_t saved_sights_ = 0;
    double saved_ = -1;
    bool surveying_ = false, surveyed_ = false, saving_ = false;
};

// Everything this service holds and does, for script. Lines of trouble go into `problems` when it is given.
void register_world(Registry& registry, WorldService& service, std::vector<std::string>* problems = nullptr);
} // namespace npci
