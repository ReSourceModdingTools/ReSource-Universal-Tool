// LinkedPatrolNavigation: native S3 listen-server patrol steering repair, as a
// plugin. Moved out of the SDK (was game/server/ai_linked_patrol.inc + hooks in
// ai_utility.cpp). Native S3 patrol uses a separate corner entity and steering
// route; a same-polygon lookahead must not become a traversal or a portal.
//
// Data layouts come from the SDK headers. Private members are reached through
// pointers-to-member formed by explicit template instantiation (access checks do
// not apply there), so no offsets are duplicated here.
// Same include order as the SDK's game/server/ai_utility.cpp.
#include "mathlib/bitvec.h"
#include "engine/server/server.h"
#include "public/edict.h"
#include "thirdparty/recast/Detour/Include/DetourStatus.h"
#include "thirdparty/recast/Detour/Include/DetourNavMesh.h"
#include "thirdparty/recast/Detour/Include/DetourNavMeshQuery.h"
#include "game/server/ai_networkmanager.h"
#include "game/shared/util_shared.h"
#include "game/server/ai_basenpc.h"
#include "game/server/ai_navigator.h"
#include "game/server/ai_route.h"
#include "game/server/ai_waypoint.h"
#include "game/server/ai_pathfinder.h"
#include "filesystem/filesystem.h"
#include "vpc/interfaces.h"
#include "thirdparty/detours/include/detours.h"
#include <intrin.h>
#include <cmath>
#include <cstring>
#include "foundation/plugin_output.hpp"

namespace
{
template <typename Tag, typename Tag::type Member>
struct Expose { friend typename Tag::type Get(Tag) { return Member; } };

struct OuterTag { using type = CAI_BaseNPC* CAI_Component::*; friend type Get(OuterTag); };
struct PathTag { using type = CAI_Path* CAI_Navigator::*; friend type Get(PathTag); };
struct FlagsTag { using type = int AI_Waypoint_t::*; friend type Get(FlagsTag); };
struct NavTypeTag { using type = Navigation_e AI_Waypoint_t::*; friend type Get(NavTypeTag); };
struct NextTag { using type = AI_Waypoint_t* AI_Waypoint_t::*; friend type Get(NextTag); };
struct FirstTag { using type = AI_Waypoint_t* CAI_WaypointList::*; friend type Get(FirstTag); };
}
template struct Expose<OuterTag, &CAI_Component::m_pOuter>;
template struct Expose<PathTag, &CAI_Navigator::m_pPath>;
template struct Expose<FlagsTag, &AI_Waypoint_t::waypointFlags>;
template struct Expose<NavTypeTag, &AI_Waypoint_t::navType>;
template struct Expose<NextTag, &AI_Waypoint_t::pNext>;
template struct Expose<FirstTag, &CAI_WaypointList::m_pFirstWaypoint>;

namespace
{
CAI_BaseNPC* OwnerOf(CAI_Component* c) { return c->*Get(OuterTag{}); }
CAI_Path* PathOf(CAI_Navigator* n) { return n->*Get(PathTag{}); }
int FlagsOf(const AI_Waypoint_t* w) { return w->*Get(FlagsTag{}); }
Navigation_e NavOf(const AI_Waypoint_t* w) { return w->*Get(NavTypeTag{}); }
AI_Waypoint_t* NextOf(const AI_Waypoint_t* w) { return w->*Get(NextTag{}); }
AI_Waypoint_t* FirstOf(CAI_WaypointList& l) { return l.*Get(FirstTag{}); }

// Game build identity and validated sites (same values the SDK copy used).
constexpr DWORD kImageSize = 0x2a5a2000;
constexpr DWORD kTimeDateStamp = 0x5dba2a2f;
constexpr uintptr_t kGroundDispatch = 0xf14dc0;
constexpr uintptr_t kGroundMotor = 0xeed2a0;
constexpr uintptr_t kAdvanceWaypoint = 0xf15820;
constexpr uintptr_t kGetPortal = 0xf4bf20;
constexpr uintptr_t kSteeringStraightPathReturn = 0xeed7b7;
constexpr uintptr_t kSteeringPortalReturn = 0xeeda4b;
constexpr uintptr_t kEntityList = 0x241f1a8;
constexpr int kPathCorner = 2;
constexpr int kGoal = 8;

using FindStraightPathFn = dtStatus (*)(dtNavMeshQuery*, const rdVec3D*, const rdVec3D*, const dtPolyRef*,
    const unsigned char*, const int, rdVec3D*, unsigned char*, dtPolyRef*, unsigned char*, int*, const int, const int, const int);

uintptr_t s_base;
int (*s_groundDispatch)(CAI_Navigator*);
int (*s_groundMotor)(CAI_Component*, void*);
void (*s_advanceWaypoint)(CAI_Navigator*);
dtStatus (*s_getPortal)(dtNavMeshQuery*, dtPolyRef, dtPolyRef, rdVec3D*, rdVec3D*, unsigned char&, unsigned char&);
FindStraightPathFn s_findStraightPath;
bool s_attached;

struct PatrolMove
{
    dtNavMeshQuery* query;
    dtPolyRef ref;
    rdVec3D origin;
    bool haveOrigin;
};
thread_local PatrolMove* s_patrolMove;

Vector3D EntityPosition(const void* entity, size_t offset)
{
    Vector3D position;
    memcpy(&position, static_cast<const unsigned char*>(entity) + offset, sizeof(position));
    return position;
}

std::string Text(const Vector3D& at)
{
    return std::to_string(at.x) + "," + std::to_string(at.y) + "," + std::to_string(at.z);
}

const void* ResolveCorner(const EHANDLE& handle)
{
    if (!handle.IsValid())
        return nullptr;
    const auto raw = static_cast<uint32_t>(handle.ToInt());
    const auto* entry = reinterpret_cast<const unsigned char*>(s_base + kEntityList + size_t(raw & 0xffff) * 48);
    uint32_t serial;
    memcpy(&serial, entry + 8, sizeof(serial));
    if (serial != (raw >> 16))
        return nullptr;
    const void* corner;
    memcpy(&corner, entry, sizeof(corner));
    return corner;
}

bool IsOnPolygon(const dtNavMeshQuery& query, dtPolyRef ref, const Vector3D& point)
{
    const rdVec3D pos{point.x, point.y, point.z};
    rdVec3D closest;
    float distance;
    float height;
    return query.closestPointOnPolyBoundary(ref, &pos, &closest, &distance) == DT_SUCCESS &&
        distance == 0.0f && query.getPolyHeight(ref, &pos, &height) == DT_SUCCESS &&
        std::isfinite(height) && std::abs(height - point.z) <= 8.0f;
}

AI_Waypoint_t* RepairSamePolygonLeg(CAI_Path* path, dtNavMeshQuery& query)
{
    if (!path || path->m_goalType != 3)
        return nullptr;
    auto* head = FirstOf(path->m_Waypoints);
    if (!head || (FlagsOf(head) & (kPathCorner | kGoal)) != kPathCorner ||
        NavOf(head) != NAV_GROUND || head->jumpType != DT_NULL_TRAVERSE_TYPE || !head->polyRef)
        return nullptr;
    auto* next = NextOf(head);
    if (!next || FlagsOf(next) != (kPathCorner | kGoal) || NextOf(next) ||
        NavOf(next) != NAV_GROUND || !next->hPathCorner.IsValid() ||
        (next->polyRef != 0 && next->polyRef != head->polyRef))
        return nullptr;

    const auto* corner = ResolveCorner(head->hPathCorner);
    if (!corner)
        return nullptr;

    const auto authored = EntityPosition(corner, 0x554);
    const auto ref = static_cast<dtPolyRef>(head->polyRef);
    if (!IsOnPolygon(query, ref, authored) || !IsOnPolygon(query, ref, next->vecLocation))
        return nullptr;

    head->vecLocation = authored;
    next->polyRef = head->polyRef;
    next->jumpType = DT_NULL_TRAVERSE_TYPE;
    return head;
}

int PatrolGroundDispatch(CAI_Navigator* nav)
{
    if (auto* npc = OwnerOf(nav))
    {
        if (auto* finder = npc->GetPathfinder())
        {
            auto* query = finder->GetNavMeshQuery();
            if (query->getAttachedNavMesh())
            {
                if (auto* head = RepairSamePolygonLeg(PathOf(nav), *query))
                {
                    const Vector3D delta = EntityPosition(npc, 0x450) - head->vecLocation;
                    // Let the native arrival routine fire InPass and build the
                    // next leg before zero steering direction becomes a failure.
                    if (delta.x * delta.x + delta.y * delta.y <= 1.0f && std::abs(delta.z) <= 1.0f)
                        s_advanceWaypoint(nav);
                }
            }
        }
    }
    return s_groundDispatch(nav);
}

int PatrolGroundMotor(CAI_Component* motor, void* move)
{
    auto* npc = OwnerOf(motor);
    auto* finder = npc ? npc->GetPathfinder() : nullptr;
    auto* nav = npc ? npc->GetNavigator() : nullptr;
    auto* query = finder ? finder->GetNavMeshQuery() : nullptr;
    auto* path = nav ? PathOf(nav) : nullptr;
    auto* head = query && query->getAttachedNavMesh() ? RepairSamePolygonLeg(path, *query) : nullptr;
    if (!head)
        return s_groundMotor(motor, move);
    plugin_output::event("repaired_move", {{"at", Text(EntityPosition(npc, 0x450))}, {"to", Text(head->vecLocation)}});

    // The lookahead stays linked for native advancement. Only the current
    // ground movement call sees the active corner as the steering endpoint.
    const Vector3D authoredGoal = head->vecLocation;
    const Vector3D successorGoal = path->m_goalPos;
    const auto ref = static_cast<dtPolyRef>(head->polyRef);
    PatrolMove local{query, ref, {}, false};
    auto* previous = s_patrolMove;
    s_patrolMove = &local;
    path->m_goalPos = authoredGoal;
    const int result = s_groundMotor(motor, move);
    s_patrolMove = previous;
    if (PathOf(nav) == path && FirstOf(path->m_Waypoints) == head && path->m_goalPos == authoredGoal)
        path->m_goalPos = successorGoal;
    return result;
}

dtStatus PatrolGetPortal(dtNavMeshQuery* query, dtPolyRef from, dtPolyRef to,
    rdVec3D* left, rdVec3D* right, unsigned char& fromType, unsigned char& toType)
{
    const auto* local = s_patrolMove;
    if (!local || !local->haveOrigin || query != local->query || from != local->ref ||
        to != local->ref || reinterpret_cast<uintptr_t>(_ReturnAddress()) != s_base + kSteeringPortalReturn)
        return s_getPortal(query, from, to, left, right, fromType, toType);

    // The native portal bias is applied only when its midpoint is far enough
    // from the mover. A same-polygon segment has no transition to bias toward.
    *left = local->origin;
    *right = local->origin;
    fromType = toType = DT_POLYTYPE_GROUND;
    return DT_SUCCESS;
}

dtStatus PatrolFindStraightPath(dtNavMeshQuery* query, const rdVec3D* startPos, const rdVec3D* endPos,
    const dtPolyRef* path, const unsigned char* jumpTypes, const int pathSize, rdVec3D* straightPath,
    unsigned char* straightPathFlags, dtPolyRef* straightPathRefs, unsigned char* straightPathJumps,
    int* straightPathCount, const int unused, const int jumpFilter, const int options)
{
    int steeringPathSize = pathSize;
    if (auto* local = s_patrolMove; local && query == local->query && pathSize == 2 &&
        path[0] == local->ref && path[1] == local->ref &&
        reinterpret_cast<uintptr_t>(_ReturnAddress()) == s_base + kSteeringStraightPathReturn)
    {
        local->origin = *startPos;
        local->haveOrigin = true;
        steeringPathSize = 1;
    }
    return s_findStraightPath(query, startPos, endPos, path, jumpTypes, steeringPathSize, straightPath,
        straightPathFlags, straightPathRefs, straightPathJumps, straightPathCount, unused, jumpFilter, options);
}

bool Resolve()
{
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->OptionalHeader.SizeOfImage != kImageSize || nt->FileHeader.TimeDateStamp != kTimeDateStamp)
    {
        plugin_output::log("Nothing to do: another build of the game. Image size expected %lx, found %lx; time stamp "
                           "expected %lx, found %lx", kImageSize, nt->OptionalHeader.SizeOfImage, kTimeDateStamp,
                           nt->FileHeader.TimeDateStamp);
        return false;
    }
    // Prologues of unhooked targets, and the call opcodes at both steering sites.
    const struct
    {
        const char* name;
        uintptr_t at;
        std::vector<unsigned char> expected;
    } sites[] = {
        {"ground dispatch", kGroundDispatch, {0x40, 0x53}},
        {"ground motor", kGroundMotor, {0x40, 0x55, 0x56, 0x41, 0x55}},
        {"advance waypoint", kAdvanceWaypoint, {0x48, 0x89, 0x5c, 0x24, 0x10}},
        {"get portal", kGetPortal, {0x48, 0x89, 0x5c, 0x24, 0x08}},
        {"straight path call", kSteeringStraightPathReturn - 5, {0xe8}},
        {"portal call", kSteeringPortalReturn - 5, {0xe8}},
    };
    bool known = true;
    for (const auto& site : sites)
        known = plugin_output::matches(site.name, reinterpret_cast<const void*>(base + site.at), site.expected, "address") && known;
    if (!known)
        return false;
    const auto* straightCall = reinterpret_cast<const unsigned char*>(base + kSteeringStraightPathReturn - 5);
    const auto* portalCall = reinterpret_cast<const unsigned char*>(base + kSteeringPortalReturn - 5);
    int32_t rel;
    memcpy(&rel, portalCall + 1, sizeof(rel));
    if (base + kSteeringPortalReturn + rel != base + kGetPortal)
    {
        plugin_output::hook_failed("portal call", portalCall, "it calls " +
            plugin_output::place(reinterpret_cast<const void*>(base + kSteeringPortalReturn + rel)) + " instead of " +
            plugin_output::place(reinterpret_cast<const void*>(base + kGetPortal)), "address");
        return false;
    }
    // findStraightPath is the steering site's call target (the SDK may already
    // have detoured its entry, so it is not pattern-scanned here).
    memcpy(&rel, straightCall + 1, sizeof(rel));
    s_base = base;
    s_groundDispatch = reinterpret_cast<decltype(s_groundDispatch)>(base + kGroundDispatch);
    s_groundMotor = reinterpret_cast<decltype(s_groundMotor)>(base + kGroundMotor);
    s_advanceWaypoint = reinterpret_cast<decltype(s_advanceWaypoint)>(base + kAdvanceWaypoint);
    s_getPortal = reinterpret_cast<decltype(s_getPortal)>(base + kGetPortal);
    s_findStraightPath = reinterpret_cast<FindStraightPathFn>(base + kSteeringStraightPathReturn + rel);
    return true;
}

bool SetHooks(bool attach)
{
    if (DetourTransactionBegin() != NO_ERROR)
        return false;
    DetourUpdateThread(GetCurrentThread());
    const auto op = [attach](PVOID* target, PVOID hook) -> LONG
        { return attach ? DetourAttach(target, hook) : DetourDetach(target, hook); };
    if (op(reinterpret_cast<PVOID*>(&s_groundDispatch), reinterpret_cast<PVOID>(&PatrolGroundDispatch)) != NO_ERROR ||
        op(reinterpret_cast<PVOID*>(&s_groundMotor), reinterpret_cast<PVOID>(&PatrolGroundMotor)) != NO_ERROR ||
        op(reinterpret_cast<PVOID*>(&s_getPortal), reinterpret_cast<PVOID>(&PatrolGetPortal)) != NO_ERROR ||
        op(reinterpret_cast<PVOID*>(&s_findStraightPath), reinterpret_cast<PVOID>(&PatrolFindStraightPath)) != NO_ERROR)
    {
        DetourTransactionAbort();
        return false;
    }
    return DetourTransactionCommit() == NO_ERROR;
}
} // namespace

// Required by SDK libraries that use the filesystem (see src/pluginsdk/pluginsdk.cpp).
static CFileSystem_Stdio* s_fileSystem;
CFileSystem_Stdio* FileSystem()
{
    return s_fileSystem;
}

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char*, const char* sdkModule)
{
    plugin_output::start("LinkedPatrolNavigation");
    if (const auto module = sdkModule ? GetModuleHandleA(sdkModule) : nullptr)
    {
        using FactoryFn = IFactorySystem* (*)();
        const auto fn = reinterpret_cast<FactoryFn>(GetProcAddress(module, "GetFactorySystem"));
        if (auto* factory = fn ? fn() : nullptr)
            s_fileSystem = static_cast<CFileSystem_Stdio*>(factory->GetFactory(BASEFILESYSTEM_INTERFACE_VERSION));
    }

    // Other game builds (including the dedicated server binary) are left untouched.
    if (!Resolve())
        return true;
    const std::pair<const char*, const void*> hooks[] = {
        {"ground dispatch", reinterpret_cast<const void*>(s_groundDispatch)},
        {"ground motor", reinterpret_cast<const void*>(s_groundMotor)},
        {"get portal", reinterpret_cast<const void*>(s_getPortal)},
        {"find straight path", reinterpret_cast<const void*>(s_findStraightPath)},
    };
    s_attached = SetHooks(true);
    for (const auto& [name, at] : hooks)
        if (s_attached)
            plugin_output::hook_set(name, at);
        else
            plugin_output::hook_failed(name, at, "Detours could not set all hooks, so none is");
    return true;
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    if (s_attached)
        s_attached = !SetHooks(false);
    if (s_attached)
        plugin_output::warn("The hooks could not be removed, so the plugin stays loaded");
    else
        plugin_output::stop();
    return !s_attached;
}
