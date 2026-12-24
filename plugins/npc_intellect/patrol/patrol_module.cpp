// Module "patrol": keeps NPCs on linked patrol routes when 2 patrol points lie on the same navmesh polygon.
// The game's own patrol steers with a lookahead to the corner after the next. On 1 polygon that lookahead turns
// into a portal that does not exist, and the NPC wanders off. This module makes the corner it walks to the
// steering goal for that 1 movement call.
//
// Same behavior as plugins/LinkedPatrolNavigation, which stays as it is. Differences: every address, offset and
// number comes from bindings.json and patrol.json, the detours are installed by the core, and it stands down when
// another plugin already hooks the same functions.
#include "../core/module.hpp"
#include "../plugin.hpp"

#include <atomic>
#include <cmath>
#include <intrin.h>

namespace npci
{
namespace
{
constexpr char kFile[] = "patrol.json";

struct Vec
{
    float x, y, z;
};
using Status = std::uint32_t;
using PolyRef = std::uint32_t;

using DispatchFn = int (*)(void* navigator);
using MotorFn = int (*)(void* motor, void* move);
using AdvanceFn = void (*)(void* navigator);
using PortalFn = Status (*)(void* query, PolyRef from, PolyRef to, Vec* left, Vec* right, unsigned char& from_type,
                            unsigned char& to_type);
using StraightFn = Status (*)(void* query, const Vec* start, const Vec* end, const PolyRef* path,
                              const unsigned char* jump_types, int path_size, Vec* straight_path,
                              unsigned char* straight_flags, PolyRef* straight_refs, unsigned char* straight_jumps,
                              int* straight_count, int unused, int jump_filter, int options);
using ClosestFn = Status (*)(const void* query, PolyRef ref, const Vec* position, Vec* closest, float* distance);
using HeightFn = Status (*)(const void* query, PolyRef ref, const Vec* position, float* height, Vec* normal);

struct Layout
{
    std::uint32_t owner = 0, npc_navigator = 0, npc_pathfinder = 0, origin = 0, query = 0, query_mesh = 0;
    std::uint32_t nav_path = 0, first_waypoint = 0, goal_pos = 0, goal_type = 0;
    std::uint32_t wp_position = 0, wp_poly = 0, wp_jump = 0, wp_corner = 0, wp_flags = 0, wp_nav = 0, wp_next = 0;
    std::uint32_t authored = 0;
    std::int64_t flag_corner = 0, flag_goal = 0, nav_ground = 0, goal_corner = 0, no_traverse = 0, poly_ground = 0,
                 success = 0, invalid_handle = 0;
};

struct Tuning
{
    float height_tolerance = 0;
    float arrival_distance = 0;
    float arrival_height = 0;
};

Layout g_layout;
Tuning g_tuning;
Host* g_host = nullptr;
// False until the settings were read, and again after unload. The detours then pass straight through.
bool g_active = false;
// How many times a route between 2 patrol points on 1 polygon was repaired. Counted in the game's own call.
std::atomic<std::uint64_t> g_repairs{0};

DispatchFn g_dispatch = nullptr;
MotorFn g_motor = nullptr;
PortalFn g_portal = nullptr;
StraightFn g_straight = nullptr;
AdvanceFn g_advance = nullptr;
ClosestFn g_closest = nullptr;
HeightFn g_height = nullptr;
std::uintptr_t g_straight_return = 0;
std::uintptr_t g_portal_return = 0;

// The 1 ground movement call that is being steered to a patrol corner on its own polygon.
struct Move
{
    const void* query;
    PolyRef ref;
    Vec origin;
    bool have_origin;
};
thread_local Move* t_move = nullptr;

bool on_polygon(const void* query, PolyRef ref, const Vec& point)
{
    Vec closest{};
    float distance = 0;
    float height = 0;
    const Status success = static_cast<Status>(g_layout.success);
    return g_closest(query, ref, &point, &closest, &distance) == success && distance == 0.0f &&
           g_height(query, ref, &point, &height, nullptr) == success && std::isfinite(height) &&
           std::abs(height - point.z) <= g_tuning.height_tolerance;
}

// The current waypoint when the path is "walk to this corner, then to the next, both on 1 polygon". Null otherwise.
void* repair_same_polygon_leg(void* path, const void* query)
{
    const Layout& l = g_layout;
    if (!path || read<std::int32_t>(path, l.goal_type) != l.goal_corner)
        return nullptr;
    void* const head = read<void*>(path, l.first_waypoint);
    if (!head)
        return nullptr;
    const std::uint32_t both = static_cast<std::uint32_t>(l.flag_corner | l.flag_goal);
    const PolyRef head_poly = read<PolyRef>(head, l.wp_poly);
    if ((read<std::uint32_t>(head, l.wp_flags) & both) != static_cast<std::uint32_t>(l.flag_corner) ||
        read<std::int32_t>(head, l.wp_nav) != l.nav_ground || read<std::uint8_t>(head, l.wp_jump) != l.no_traverse ||
        head_poly == 0)
        return nullptr;
    void* const next = read<void*>(head, l.wp_next);
    if (!next)
        return nullptr;
    const PolyRef next_poly = read<PolyRef>(next, l.wp_poly);
    if (read<std::uint32_t>(next, l.wp_flags) != both || read<void*>(next, l.wp_next) != nullptr ||
        read<std::int32_t>(next, l.wp_nav) != l.nav_ground ||
        read<std::uint32_t>(next, l.wp_corner) == static_cast<std::uint32_t>(l.invalid_handle) ||
        (next_poly != 0 && next_poly != head_poly))
        return nullptr;

    const void* const corner = g_host->entity(read<std::uint32_t>(head, l.wp_corner));
    if (!corner)
        return nullptr;
    const Vec authored = read<Vec>(corner, l.authored);
    if (!on_polygon(query, head_poly, authored) || !on_polygon(query, head_poly, read<Vec>(next, l.wp_position)))
        return nullptr;

    write(head, l.wp_position, authored);
    write(next, l.wp_poly, head_poly);
    write(next, l.wp_jump, static_cast<std::uint8_t>(l.no_traverse));
    return head;
}

const void* query_of(const void* npc)
{
    const void* const finder = npc ? read<const void*>(npc, g_layout.npc_pathfinder) : nullptr;
    if (!finder)
        return nullptr;
    const void* const query = static_cast<const unsigned char*>(finder) + g_layout.query;
    return read<const void*>(query, g_layout.query_mesh) ? query : nullptr;
}

int hook_dispatch(void* navigator)
{
    if (g_active && navigator)
    {
        const void* const npc = read<const void*>(navigator, g_layout.owner);
        if (const void* const query = query_of(npc))
            if (void* const head = repair_same_polygon_leg(read<void*>(navigator, g_layout.nav_path), query))
            {
                const Vec at = read<Vec>(npc, g_layout.origin);
                const Vec to = read<Vec>(head, g_layout.wp_position);
                const float dx = at.x - to.x, dy = at.y - to.y, dz = at.z - to.z;
                // Let the game's own arrival fire the corner's outputs and build the next leg before a zero
                // steering direction becomes a failure.
                if (dx * dx + dy * dy <= g_tuning.arrival_distance * g_tuning.arrival_distance &&
                    std::abs(dz) <= g_tuning.arrival_height)
                    g_advance(navigator);
            }
    }
    return g_dispatch(navigator);
}

int hook_motor(void* motor, void* move)
{
    if (!g_active || !motor)
        return g_motor(motor, move);
    const Layout& l = g_layout;
    const void* const npc = read<const void*>(motor, l.owner);
    void* const navigator = npc ? read<void*>(npc, l.npc_navigator) : nullptr;
    void* const path = navigator ? read<void*>(navigator, l.nav_path) : nullptr;
    const void* const query = query_of(npc);
    void* const head = query ? repair_same_polygon_leg(path, query) : nullptr;
    if (!head)
        return g_motor(motor, move);

    // The lookahead stays linked so the game advances as usual. Only this movement call sees the corner being
    // walked to as its steering goal.
    const Vec authored = read<Vec>(head, l.wp_position);
    const Vec successor = read<Vec>(path, l.goal_pos);
    Move local{query, read<PolyRef>(head, l.wp_poly), {}, false};
    Move* const previous = t_move;
    t_move = &local;
    write(path, l.goal_pos, authored);
    const int result = g_motor(motor, move);
    t_move = previous;
    const Vec goal = read<Vec>(path, l.goal_pos);
    if (read<void*>(navigator, l.nav_path) == path && read<void*>(path, l.first_waypoint) == head &&
        goal.x == authored.x && goal.y == authored.y && goal.z == authored.z)
        write(path, l.goal_pos, successor);
    return result;
}

Status hook_portal(void* query, PolyRef from, PolyRef to, Vec* left, Vec* right, unsigned char& from_type,
                   unsigned char& to_type)
{
    const Move* const local = t_move;
    if (!local || !local->have_origin || query != local->query || from != local->ref || to != local->ref ||
        reinterpret_cast<std::uintptr_t>(_ReturnAddress()) != g_portal_return)
        return g_portal(query, from, to, left, right, from_type, to_type);
    // The game bends toward the middle of a portal only when it is far enough from the mover. A leg inside
    // 1 polygon has no portal to bend toward.
    *left = local->origin;
    *right = local->origin;
    from_type = to_type = static_cast<unsigned char>(g_layout.poly_ground);
    return static_cast<Status>(g_layout.success);
}

Status hook_straight(void* query, const Vec* start, const Vec* end, const PolyRef* path,
                     const unsigned char* jump_types, int path_size, Vec* straight_path,
                     unsigned char* straight_flags, PolyRef* straight_refs, unsigned char* straight_jumps,
                     int* straight_count, int unused, int jump_filter, int options)
{
    int steering_size = path_size;
    if (Move* const local = t_move; local && query == local->query && path_size == 2 && path[0] == local->ref &&
                                    path[1] == local->ref &&
                                    reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == g_straight_return)
    {
        local->origin = *start;
        local->have_origin = true;
        steering_size = 1;
        g_repairs.fetch_add(1, std::memory_order_relaxed);
    }
    return g_straight(query, start, end, path, jump_types, steering_size, straight_path, straight_flags,
                      straight_refs, straight_jumps, straight_count, unused, jump_filter, options);
}

class Patrol final : public Module
{
  public:
    bool load(Host& host) override
    {
        const Build& build = host.build();
        bool good = true;
        const auto field = [&](const char* name, std::uint32_t size, std::uint32_t& out) {
            const Field* const found = build.field(name);
            if (!found || found->size != size)
            {
                plugin::warn("patrol: bindings have no field %s of %u bytes", name, size);
                good = false;
                return;
            }
            out = found->at;
        };
        const auto value = [&](const char* name, std::int64_t& out) {
            if (!build.value(name, out))
            {
                plugin::warn("patrol: bindings have no value %s", name);
                good = false;
            }
        };
        Layout& l = g_layout;
        field("component.owner", 8, l.owner);
        field("npc.navigator", 8, l.npc_navigator);
        field("npc.pathfinder", 8, l.npc_pathfinder);
        field("entity.origin", sizeof(Vec), l.origin);
        field("pathfinder.query", 0, l.query);
        field("nav_query.mesh", 8, l.query_mesh);
        field("navigator.path", 8, l.nav_path);
        field("path.first_waypoint", 8, l.first_waypoint);
        field("path.goal_pos", sizeof(Vec), l.goal_pos);
        field("path.goal_type", 4, l.goal_type);
        field("waypoint.position", sizeof(Vec), l.wp_position);
        field("waypoint.poly_ref", sizeof(PolyRef), l.wp_poly);
        field("waypoint.jump_type", 1, l.wp_jump);
        field("waypoint.corner", 4, l.wp_corner);
        field("waypoint.flags", 4, l.wp_flags);
        field("waypoint.nav_type", 4, l.wp_nav);
        field("waypoint.next", 8, l.wp_next);
        field("path_corner.authored_position", sizeof(Vec), l.authored);
        value("waypoint_flag.path_corner", l.flag_corner);
        value("waypoint_flag.goal", l.flag_goal);
        value("nav_type.ground", l.nav_ground);
        value("goal_type.path_corner", l.goal_corner);
        value("traverse_type.none", l.no_traverse);
        value("poly_type.ground", l.poly_ground);
        value("nav_status.success", l.success);
        value("handle.invalid", l.invalid_handle);
        if (!good)
            return false;
        if (!host.entities())
        {
            plugin::warn("patrol: entity handles cannot be resolved in this game build");
            return false;
        }

        g_advance = reinterpret_cast<AdvanceFn>(host.callable("advance_waypoint"));
        g_closest = reinterpret_cast<ClosestFn>(host.callable("closest_point_on_poly_boundary"));
        g_height = reinterpret_cast<HeightFn>(host.callable("get_poly_height"));
        if (!g_advance || !g_closest || !g_height)
            return false;

        // The 2 places inside the ground motor that the detours answer differently. Each has to be a call to
        // the function it is said to call, or the return address test below would mean something else.
        const Site* const straight_call = build.site("steering_straight_path_call");
        const Site* const portal_call = build.site("steering_portal_call");
        const Site* const straight = build.site("find_straight_path");
        const Site* const portal = build.site("get_portal_points");
        if (!straight_call || !portal_call || !straight || !portal)
        {
            plugin::warn("patrol: bindings lack a steering site");
            return false;
        }
        const Image& image = host.image();
        if (call_target(image, *straight_call) != image.base + straight->rva ||
            call_target(image, *portal_call) != image.base + portal->rva)
        {
            plugin::warn("patrol: the steering calls are not the expected ones");
            return false;
        }
        constexpr std::uintptr_t call_length = 5;
        g_straight_return = image.base + straight_call->rva + call_length;
        g_portal_return = image.base + portal_call->rva + call_length;

        // A site that does not hold its bytes is refused here. That is also how another plugin with the same
        // repair is noticed: it hooks these functions first, and this module then leaves them alone.
        g_host = &host;
        register_entries(host);
        return host.subscribe("patrol_ground_dispatch", reinterpret_cast<void*>(&hook_dispatch),
                              reinterpret_cast<void**>(&g_dispatch)) &&
               host.subscribe("patrol_ground_motor", reinterpret_cast<void*>(&hook_motor),
                              reinterpret_cast<void**>(&g_motor)) &&
               host.subscribe("get_portal_points", reinterpret_cast<void*>(&hook_portal),
                              reinterpret_cast<void**>(&g_portal)) &&
               host.subscribe("find_straight_path", reinterpret_cast<void*>(&hook_straight),
                              reinterpret_cast<void**>(&g_straight));
    }

    // Tells the bus about repairs made since the last tick. The repair itself runs inside the game's path code,
    // where nothing is published.
    void tick(Host& host, double) override
    {
        const std::uint64_t repairs = g_repairs.load(std::memory_order_relaxed);
        if (repairs == told_)
            return;
        Event event;
        event.kind = "patrol.repaired";
        event.set("count", static_cast<double>(repairs - told_)).set("total", static_cast<double>(repairs));
        told_ = repairs;
        host.kernel().publish(std::move(event));
    }

    void register_entries(Host& host)
    {
        Registry& registry = host.registry();
        std::string error;
        Property active;
        active.name = "patrol.active";
        active.about = "whether routes between 2 linked patrol points on 1 navmesh polygon are repaired";
        active.kind = Value::Kind::boolean;
        active.get = [](std::uint64_t, Value& out, std::string&) {
            out = Value::flag(g_active);
            return true;
        };
        active.set = [this](std::uint64_t, const Value& in, std::string&) {
            // Kept apart from "the settings were read", so a level start does not switch it back on.
            allowed_ = in.boolean;
            g_active = ready_ && allowed_;
            return true;
        };
        if (!registry.add("patrol", std::move(active), error))
            plugin::warn("registry: %s", error.c_str());
        Property repairs;
        repairs.name = "patrol.repairs";
        repairs.about = "how many routes were repaired; set it to start the count from another number";
        repairs.kind = Value::Kind::number;
        repairs.get = [](std::uint64_t, Value& out, std::string&) {
            out = Value::num(static_cast<double>(g_repairs.load(std::memory_order_relaxed)));
            return true;
        };
        repairs.set = [this](std::uint64_t, const Value& in, std::string& why) {
            if (in.number < 0)
            {
                why = "a count is 0 or more";
                return false;
            }
            g_repairs.store(static_cast<std::uint64_t>(in.number), std::memory_order_relaxed);
            told_ = static_cast<std::uint64_t>(in.number);
            return true;
        };
        if (!registry.add("patrol", std::move(repairs), error))
            plugin::warn("registry: %s", error.c_str());
        registry.describe_event("patrol", EventDoc{"patrol.repaired",
                                                   "routes between 2 patrol points on 1 polygon were repaired since "
                                                   "the last tick",
                                                   {Param{"count", Value::Kind::number, false, "since the last tick"},
                                                    Param{"total", Value::Kind::number, false, "since the start"}}});
    }

    void unload() override
    {
        g_active = false;
        ready_ = false;
    }

    void configure(Host& host) override
    {
        std::string text_in, error;
        bool changed = false;
        if (!host.data(kFile, text_in, changed) || !changed)
            return;
        rapidjson::Document json;
        if (!parse_json(text_in, json, error))
        {
            plugin::warn("%s: %s%s", kFile, error.c_str(), ready_ ? ". The previous settings stay" : "");
            return;
        }
        Problems notes;
        report_unknown_keys(json, {"format", "height_tolerance", "arrival_distance", "arrival_height"}, kFile, notes);
        for (const std::string& note : notes)
            plugin::warn("%s", note.c_str());
        double height = -1, distance = -1, arrival_height = -1;
        real(json, "height_tolerance", height);
        real(json, "arrival_distance", distance);
        real(json, "arrival_height", arrival_height);
        if (height < 0 || distance < 0 || arrival_height < 0)
        {
            plugin::warn("%s needs height_tolerance, arrival_distance and arrival_height, none below 0%s", kFile,
                         ready_ ? ". The previous settings stay" : "");
            return;
        }
        g_tuning = Tuning{static_cast<float>(height), static_cast<float>(distance), static_cast<float>(arrival_height)};
        ready_ = true;
        g_active = allowed_;
    }

  private:
    std::uint64_t told_ = 0;
    bool ready_ = false;
    bool allowed_ = true;
};
} // namespace

Module* patrol_module()
{
    static Patrol module;
    return &module;
}
} // namespace npci
