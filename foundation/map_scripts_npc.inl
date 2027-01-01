// Map script code for the NPC options (rb_npc_* keys of any NPC class), rb_npc_area, rb_npc_squad_cycle and
// rb_spawn_now. Included by map_scripts.inl before compile(), in its namespace; uses its literal helpers.
const Entity *npc_named(const Document &document, const std::string &name)
{
    for (const auto &e : document.entities)
        if (!name.empty() && e.property("targetname") == name)
            return &e;
    return nullptr;
}
struct NpcRoute
{
    std::vector<const Entity *> points;
    std::string why; // plain words; empty when the route is a closed loop
};
// Follows link_to_guid_0 (move targets) or target (path waypoints) from the named point until it is back there.
NpcRoute npc_route(const Document &document, const std::string &first)
{
    NpcRoute route;
    const auto *at = npc_named(document, first);
    if (!at)
    {
        route.why = "the route point " + first + " is not in the map";
        return route;
    }
    const auto *start = at;
    std::set<ObjectId> seen;
    while (at && seen.insert(at->id).second)
    {
        route.points.push_back(at);
        const auto guid = at->property("link_to_guid_0");
        const Entity *next = nullptr;
        if (guid.empty())
            next = npc_named(document, at->property("target"));
        else
            for (const auto &e : document.entities)
                if (e.property("link_guid") == guid)
                    next = &e;
        at = next;
    }
    if (at != start)
        route.why = "the route from " + first + " does not come back to its first point";
    else if (route.points.size() < 2)
        route.why = "the route from " + first + " has only 1 point";
    return route;
}
std::string npc_vectors(const std::vector<const Entity *> &points, const char *key)
{
    std::string out = "[";
    for (std::size_t i = 0; i < points.size(); ++i)
    {
        auto value = points[i]->property(key);
        out += (i ? ", " : " ") + vector_literal(numbers(value.empty() ? "0 0 0" : value, 3, key));
    }
    return out + " ]";
}
struct NpcAreaBox
{
    std::vector<double> low, high;
    bool holds(const Entity &e) const
    {
        const auto p = numbers(e.property("origin"), 3, "origin");
        for (std::size_t i = 0; i < 3; ++i)
            if (p[i] < low[i] || p[i] > high[i])
                return false;
        return true;
    }
};
NpcAreaBox npc_area_box(const Document &document, const std::string &name, const std::string &user)
{
    const auto *area = npc_named(document, name);
    if (!area || area->property("classname") != "rb_npc_area")
        fail(user + " uses the NPC area \"" + name + "\", which is not in the map. Place an NPC area with that name");
    NpcAreaBox box;
    const auto origin = numbers(area->property("origin"), 3, "NPC area origin");
    box.low = numbers(area->property("mins"), 3, "NPC area mins");
    box.high = numbers(area->property("maxs"), 3, "NPC area maxs");
    for (std::size_t i = 0; i < 3; ++i)
        box.low[i] += origin[i], box.high[i] += origin[i];
    return box;
}
// Fixed part of the runtime. Distances come from the NPC's own bounding box and from the area.
constexpr const char *npc_runtime = R"SQ(
struct ResourceNpc
{
    bool known
    bool aiOff
    bool friendly
    bool jobs
    bool wander
    string why
    array<string> weapons
    array<vector> loop
    bool hasArea
    vector areaMin
    vector areaMax
}

struct ResourceSquad
{
    string squad
    array<string> stages
    float stageTime
    vector objective
    vector areaMin
    vector areaMax
    array<vector> route
    array<vector> cover
    array<vector> coverAngles
    string target
    vector attackPoint
    bool showStage
    int panel
}

float function ResourceNpc_Reach( entity npc )
{
    return npc.GetBoundingMaxs().x * 2.0
}

bool function ResourceNpc_Inside( vector p, vector low, vector high )
{
    return p.x >= low.x && p.y >= low.y && p.z >= low.z && p.x <= high.x && p.y <= high.y && p.z <= high.z
}

void function ResourceNpc_Calm( entity npc )
{
    npc.EnableNPCFlag( NPC_IGNORE_ALL | NPC_DISABLE_SENSING | NPC_NO_WEAPON_DROP )
    npc.DisableNPCFlag( NPC_ALLOW_PATROL | NPC_ALLOW_INVESTIGATE )
    npc.kv.allowShoot = 0
    npc.ClearEnemy()
}

void function ResourceNpc_TurnOff( entity npc, string why )
{
    if ( why != "" )
        printt( "ReBuild NPC", npc.GetTargetName(), "stands still with its AI off:", why )
    ResourceNpc_Calm( npc )
    npc.DisableBehavior( "Assault" )
}

void function ResourceNpc_EnemyChanged( entity npc )
{
    entity enemy = npc.GetEnemy()
    if ( IsValid( enemy ) && enemy.IsPlayer() )
        npc.ClearEnemy()
}

void function ResourceNpc_NoEnemy( entity npc )
{
    if ( IsValid( npc.GetEnemy() ) )
        npc.ClearEnemy()
}

// script_buddha: the game's own damage script keeps only Titans alive with it. This runs last in that script for the NPC's
// class. The hit still lands, so the NPC is a valid target and reacts, but it starts from full health and leaves 1.
void function ResourceNpc_KeepAlive( entity npc, var damageInfo )
{
    if ( !npc.ai.buddhaMode || !IsAlive( npc ) )
        return
    npc.SetHealth( npc.GetMaxHealth() )
    DamageInfo_SetDamage( damageInfo, min( DamageInfo_GetDamage( damageInfo ), float( npc.GetMaxHealth() - 1 ) ) )
}

void function ResourceNpc_PlayerDamaged( entity player, var damageInfo )
{
    entity attacker = DamageInfo_GetAttacker( damageInfo )
    if ( IsValid( attacker ) && attacker.IsNPC() && ResourceNpc_Find( attacker.GetTargetName() ).friendly )
        DamageInfo_SetDamage( damageInfo, 0 )
}

// 1 weapon of the list, chosen again for every NPC that spawns.
void function ResourceNpc_Arm( entity npc, array<string> weapons )
{
    string weapon = weapons[ RandomInt( weapons.len() ) ]
    if ( IsValid( npc.GetActiveWeapon( eActiveInventorySlot.mainHand ) ) )
        npc.TakeActiveWeapon( WEAPON_INVENTORY_SLOT_ANY )
    npc.GiveWeapon( weapon, WEAPON_INVENTORY_SLOT_PRIMARY_0, [] )
    npc.SetActiveWeaponByName( eActiveInventorySlot.mainHand, weapon )
}

void function ResourceNpc_Spawned( entity npc )
{
    ResourceNpc options = ResourceNpc_Find( npc.GetTargetName() )
    if ( options.known )
        thread ResourceNpc_Run( npc, options )
}

void function ResourceNpc_Run( entity npc, ResourceNpc options )
{
    npc.EndSignal( "OnDeath" )
    npc.EndSignal( "OnDestroy" )
    if ( options.friendly )
        ResourceNpc_Calm( npc )
    // The game's own spawn setup for the class finishes in this frame; the options have the last word.
    WaitFrame()
    if ( options.friendly )
    {
        ResourceNpc_Calm( npc )
        npc.SetEnemyChangeCallback( ResourceNpc_EnemyChanged )
    }
    if ( options.weapons.len() > 0 )
        ResourceNpc_Arm( npc, options.weapons )
    if ( options.hasArea )
        thread ResourceNpc_Contain( npc, options )
    if ( options.aiOff )
        ResourceNpc_TurnOff( npc, options.why )
    else if ( options.loop.len() > 0 )
        thread ResourceNpc_Loop( npc, options )
    else if ( options.wander )
        thread ResourceNpc_Wander( npc, options )
    else if ( options.jobs )
        thread MarvinJobThink( npc )
}

// The area is its own NavMesh island, so walking out is impossible; this covers being pushed or thrown out.
void function ResourceNpc_Contain( entity npc, ResourceNpc options )
{
    npc.EndSignal( "OnDeath" )
    npc.EndSignal( "OnDestroy" )
    vector lastInside = npc.GetOrigin()
    while ( true )
    {
        vector origin = npc.GetOrigin()
        if ( ResourceNpc_Inside( origin, options.areaMin, options.areaMax ) )
        {
            if ( npc.IsOnGround() )
                lastInside = origin
        }
        else
        {
            npc.SetVelocity( <0, 0, 0> )
            npc.SetOrigin( lastInside )
        }
        WaitFrame()
    }
}

// The last place each NPC was sent to, for the AI debug drawing, and each squad's stand-in enemy while it attacks an area.
struct
{
    table<entity, vector> goals
    table<string, entity> areaTargets
} resourceNpc

void function ResourceNpc_Order( entity npc, vector origin, float radius )
{
    resourceNpc.goals[ npc ] <- origin
    npc.AssaultPointClamped( origin )
    npc.AssaultSetGoalRadius( radius )
    npc.AssaultSetGoalHeight( npc.GetBoundingMaxs().z )
    npc.AssaultSetAngles( <0, 0, 0>, false )
}

// Orders carried out while alert are run; the same orders while idle are walked.
void function ResourceNpc_Alert( entity npc )
{
    npc.kv.alwaysalert = 1
    npc.SetAlert()
}

// Alert only lapses after a noticed enemy. With sensing off and alwaysalert 0, the end of a
// scripted animation puts an NPC back in its idle state.
void function ResourceNpc_Relax( entity npc )
{
    npc.Anim_ScriptedPlayActivityByName( "ACT_IDLE", true, 0.1 )
    npc.Anim_Stop()
}

// The same spot on another floor does not count as there, and climbing counts as moving.
// True once the NPC is there; false when it stopped getting anywhere (3 seconds, as in the game's own move targets).
// NPCs turn in place only while standing, and only for more than 50 degrees; while moving they
// steer. So at a corner sharper than that the NPC stops and faces the next point before it is sent on.
bool function ResourceNpc_WalkTo( entity npc, vector origin, vector next )
{
    float reach = ResourceNpc_Reach( npc )
    vector arrive = origin - npc.GetOrigin()
    vector leave = next - origin
    arrive = Normalize( <arrive.x, arrive.y, 0> )
    leave = Normalize( <leave.x, leave.y, 0> )
    bool turn = Distance2D( origin, next ) > reach && DotProduct( arrive, leave ) < deg_cos( 50.0 )
    ResourceNpc_Order( npc, origin, reach )
    if ( turn )
        npc.AssaultSetAngles( VectorToAngles( leave ), true )
    vector last = npc.GetOrigin()
    float moved = Time()
    while ( Distance2D( npc.GetOrigin(), origin ) > reach * 2.0 || fabs( npc.GetOrigin().z - origin.z ) > npc.GetBoundingMaxs().z )
    {
        if ( Distance( npc.GetOrigin(), last ) > reach )
        {
            last = npc.GetOrigin()
            moved = Time()
        }
        if ( Time() - moved > 3.0 )
            return false
        WaitFrame()
    }
    // 5 degrees is the engine's own tolerance for facing an assault point's angles.
    moved = Time()
    while ( turn && DotProduct( npc.GetForwardVector(), leave ) < deg_cos( 5.0 ) && Time() - moved < 3.0 )
        WaitFrame()
    return true
}

void function ResourceNpc_Loop( entity npc, ResourceNpc options )
{
    npc.EndSignal( "OnDeath" )
    npc.EndSignal( "OnDestroy" )
    foreach ( vector point in options.loop )
    {
        if ( NavMesh_ClampPointForAI( point, npc ) == null )
        {
            ResourceNpc_TurnOff( npc, "a route point has no NavMesh under it" )
            return
        }
    }
    npc.EnableNPCMoveFlag( NPCMF_WALK_ALWAYS )
    int missed = 0
    int index = 0
    while ( missed < options.loop.len() )
    {
        bool arrived = ResourceNpc_WalkTo( npc, options.loop[ index ], options.loop[ ( index + 1 ) % options.loop.len() ] )
        missed = arrived ? 0 : missed + 1
        index = ( index + 1 ) % options.loop.len()
        WaitFrame()
    }
    ResourceNpc_TurnOff( npc, "it could not reach any point of its route" )
}

// Walks to 1 random place of its area after another. It has no enemies, so being attacked neither stops nor scares it.
void function ResourceNpc_Wander( entity npc, ResourceNpc options )
{
    npc.EndSignal( "OnDeath" )
    npc.EndSignal( "OnDestroy" )
    ResourceNpc_Calm( npc )
    npc.DisableNPCFlag( NPC_ALLOW_FLEE )
    npc.SetEnemyChangeCallback( ResourceNpc_NoEnemy )
    npc.EnableNPCMoveFlag( NPCMF_WALK_ALWAYS )
    vector low = options.areaMin
    vector high = options.areaMax
    while ( true )
    {
        vector spot = <RandomFloatRange( low.x, high.x ), RandomFloatRange( low.y, high.y ), RandomFloatRange( low.z, high.z )>
        var ground = NavMesh_ClampPointForAI( spot, npc )
        if ( ground != null )
        {
            vector goal = expect vector( ground )
            if ( ResourceNpc_Inside( goal, low, high ) )
                ResourceNpc_WalkTo( npc, goal, goal )
        }
        WaitFrame()
    }
}

array<entity> function ResourceSquad_Members( ResourceSquad squad )
{
    array<entity> members
    foreach ( entity npc in GetNPCArrayBySquad( squad.squad ) )
    {
        if ( IsAlive( npc ) )
            members.append( npc )
    }
    return members
}

void function ResourceSquad_Patrol( entity npc, ResourceSquad squad, int index )
{
    npc.EndSignal( "OnDeath" )
    npc.EndSignal( "OnDestroy" )
    npc.EndSignal( "ResourceSquad_NextStage" )
    while ( true )
    {
        ResourceNpc_WalkTo( npc, squad.route[ index % squad.route.len() ], squad.route[ ( index + 1 ) % squad.route.len() ] )
        index++
        WaitFrame()
    }
}

)SQ"
                                        R"SQ(// NPCs only fire at an enemy, so an attack on an area needs one there: an NPC of the squad's own class and AI settings
// (this game has those, or the squad would not be here) that is unseen, unarmed, inactive and cannot be hit.
entity function ResourceSquad_AreaTarget( ResourceSquad squad, entity member )
{
    if ( squad.squad in resourceNpc.areaTargets && IsValid( resourceNpc.areaTargets[ squad.squad ] ) )
        return resourceNpc.areaTargets[ squad.squad ]

    int team = member.GetTeam() == TEAM_IMC ? TEAM_MILITIA : TEAM_IMC
    entity target = CreateNPC( member.GetClassName(), team, squad.attackPoint, <0, 0, 0> )
    SetSpawnOption_AISettings( target, member.GetAISettingsName() )
    target.kv.spawnflags = SF_NPC_ALLOW_SPAWN_SOLID
    DispatchSpawn( target )
    resourceNpc.areaTargets[ squad.squad ] <- target
    target.Hide()
    target.NotSolid()
    target.SetInvulnerable()
    target.SetAimAssistAllowed( false )
    ResourceNpc_TurnOff( target, "" )
    thread ResourceSquad_DisarmAreaTarget( target )
    return target
}

// The game's own spawn setup, which arms the NPC, finishes in the frame it spawns.
void function ResourceSquad_DisarmAreaTarget( entity target )
{
    target.EndSignal( "OnDestroy" )
    WaitFrame()
    if ( IsValid( target.GetActiveWeapon( eActiveInventorySlot.mainHand ) ) )
        target.TakeActiveWeapon( WEAPON_INVENTORY_SLOT_ANY )
    ResourceNpc_TurnOff( target, "" )
}

void function ResourceSquad_ClearAreaTarget( ResourceSquad squad )
{
    if ( !( squad.squad in resourceNpc.areaTargets ) )
        return
    entity target = resourceNpc.areaTargets[ squad.squad ]
    delete resourceNpc.areaTargets[ squad.squad ]
    if ( IsValid( target ) )
        target.Destroy()
}

// Attacks the named NPC while it lives, and the place it stood at (or the named point, or the objective) otherwise.
void function ResourceSquad_Attack( entity npc, ResourceSquad squad )
{
    npc.EndSignal( "OnDeath" )
    npc.EndSignal( "OnDestroy" )
    npc.EndSignal( "ResourceSquad_NextStage" )
    // Either flag stops the sensing pass, and an enemy that is never seen is never fought.
    npc.DisableNPCFlag( NPC_IGNORE_ALL | NPC_DISABLE_SENSING )
    npc.kv.allowShoot = 1
    while ( true )
    {
        entity target = ResourceSquad_Target( squad )
        if ( !IsValid( target ) )
            target = ResourceSquad_AreaTarget( squad, npc )
        if ( IsValid( target ) )
        {
            if ( npc.GetEnemy() != target )
                npc.SetEnemy( target )
            // The target can move, also while it is out of sight.
            npc.SetEnemyLKP( target, target.GetOrigin() )
        }
        wait 1.0
    }
}

entity function ResourceSquad_Target( ResourceSquad squad )
{
    if ( squad.target != "" )
    {
        foreach ( entity ent in GetEntArrayByName_Expensive( squad.target ) )
        {
            if ( IsAlive( ent ) && ent.IsNPC() )
                return ent
        }
    }
    return null
}

// Why a stage cannot run now; empty when it can.
string function ResourceSquad_Missing( ResourceSquad squad, string stage )
{
    if ( stage == "patrol" && squad.route.len() == 0 )
        return "no closed patrol route"
    if ( stage == "cover" && squad.cover.len() == 0 )
        return "no cover nodes in the area"
    return ""
}

void function ResourceSquad_Orders( ResourceSquad squad, string stage )
{
    array<entity> members = ResourceSquad_Members( squad )
    vector center = ( squad.areaMin + squad.areaMax ) * 0.5
    vector half = ( squad.areaMax - squad.areaMin ) * 0.5
    ResourceSquad_ClearAreaTarget( squad )
    foreach ( int i, entity npc in members )
    {
        npc.Signal( "ResourceSquad_NextStage" )
        ResourceNpc_Calm( npc )
        npc.DisableNPCMoveFlag( NPCMF_WALK_ALWAYS )
        npc.DisableNPCFlag( NPC_CROUCH_COMBAT | NPC_USE_SHOOTING_COVER )
        npc.SetDefaultSchedule( "" )
        npc.kv.alwaysalert = 0

        float reach = ResourceNpc_Reach( npc )
        vector side = AnglesToForward( <0, 360.0 * i / members.len(), 0> )
        // A ring with room for every member around the objective, and one half way to the area's sides.
        vector ring = squad.objective + side * reach * float( members.len() )
        vector wide = <center.x + side.x * half.x * 0.5, center.y + side.y * half.y * 0.5, squad.objective.z>

        switch ( stage )
        {
            case "patrol":
                npc.EnableNPCMoveFlag( NPCMF_WALK_ALWAYS )
                thread ResourceSquad_Patrol( npc, squad, i )
                break

            case "cover":
                npc.EnableNPCFlag( NPC_CROUCH_COMBAT | NPC_USE_SHOOTING_COVER )
                // alwaysalert alone waits for the next state change, so members still idle would walk to their cover.
                ResourceNpc_Alert( npc )
                if ( i < squad.cover.len() )
                {
                    ResourceNpc_Order( npc, squad.cover[ i ], reach )
                    npc.AssaultSetAngles( squad.coverAngles[ i ], true )
                }
                else
                {
                    ResourceNpc_Order( npc, wide, reach )
                }
                break

            case "spread":
                ResourceNpc_Alert( npc )
                ResourceNpc_Order( npc, wide, reach )
                break

            case "regroup":
                ResourceNpc_Alert( npc )
                ResourceNpc_Order( npc, squad.objective, reach * float( members.len() ) )
                break

            case "attack":
                ResourceNpc_Alert( npc )
                // Around the objective, or from the area's sides when the attacked place is the objective itself.
                bool apart = Distance2D( squad.attackPoint, squad.objective ) > reach * float( members.len() )
                ResourceNpc_Order( npc, apart ? ring : wide, reach )
                npc.AssaultSetFightRadius( Length( squad.areaMax - squad.areaMin ) )
                thread ResourceSquad_Attack( npc, squad )
                break

            case "defend":
                npc.EnableNPCFlag( NPC_CROUCH_COMBAT )
                npc.kv.alwaysalert = 1
                ResourceNpc_Order( npc, ring, reach )
                npc.AssaultSetAngles( VectorToAngles( side ), true )
                npc.AssaultSetFightRadius( reach * float( members.len() ) )
                break

            case "alert":
                npc.kv.alwaysalert = 1
                npc.SetDefaultSchedule( "SCHED_ALERT_SCAN" )
                break

            case "relax":
                ResourceNpc_Relax( npc )
                npc.EnableNPCMoveFlag( NPCMF_WALK_ALWAYS )
                ResourceNpc_Order( npc, ring, reach * float( members.len() ) )
                break
        }
    }
}

void function ResourceSquad_ShowStage( ResourceSquad squad, string title, string text )
{
    vector origin = <squad.objective.x, squad.objective.y, squad.areaMax.z>
    foreach ( entity player in GetPlayerArray() )
    {
        vector angles = VectorToAngles( origin - player.EyePosition() )
        Remote_CallFunction_NonReplay( player, "Dev_DestroyTextInfoPanelWithID", squad.panel )
        for ( int i = 0; i < title.len(); i++ )
            Remote_CallFunction_NonReplay( player, "Dev_BuildTextInfoPanel", 0, title[ i ] )
        for ( int i = 0; i < text.len(); i++ )
            Remote_CallFunction_NonReplay( player, "Dev_BuildTextInfoPanel", 1, text[ i ] )
        Remote_CallFunction_NonReplay( player, "Dev_CreateTextInfoPanelWithID", origin.x, origin.y, origin.z, 0.0, angles.y, 0.0, false, 1.0, squad.panel )
    }
}

void function ResourceSquad_Run( ResourceSquad squad )
{
    // The members' own spawn options are applied in the frame after they spawn.
    WaitFrame()
    WaitFrame()
    int index = 0
    while ( ResourceSquad_Members( squad ).len() > 0 )
    {
        string stage = squad.stages[ index % squad.stages.len() ]
        string missing = ResourceSquad_Missing( squad, stage )
        if ( missing == "" )
            ResourceSquad_Orders( squad, stage )
        else
            printt( "ReBuild squad", squad.squad, "skips", stage, "because there is", missing )
        if ( squad.showStage )
            ResourceSquad_ShowStage( squad, "Squad stage", missing == "" ? stage : stage + " skipped, " + missing )
        wait squad.stageTime
        index++
    }
    ResourceSquad_ClearAreaTarget( squad )
}
)SQ";
// An NPC whose model this game does not have spawns with the engine's missing model and nobody can use it. It is taken
// out again, so a map made with ported models still runs for players without them.
constexpr const char *npc_missing_runtime = R"SQ(
void function ResourceNpc_LeaveOutMissing( entity npc )
{
    if ( npc.GetModelName() == $"mdl/error.rmdl" )
        thread ResourceNpc_LeaveOut( npc )
}

void function ResourceNpc_LeaveOut( entity npc )
{
    npc.EndSignal( "OnDestroy" )
    WaitFrame()
    printt( "ReBuild NPC", npc.GetTargetName(), npc.GetClassName(), "is left out, its model is not in this game" )
    npc.Destroy()
}
)SQ";
void npc_missing_output(const Document &document, std::map<std::string, std::string> &shipped_code,
                        std::map<std::string, std::string> &shipped_start)
{
    std::set<std::string> classes;
    for (const auto &e : document.entities)
        for (const char *key : {"classname", "spawnclass"}) // the NPC itself, or what a spawner makes
            if (const auto cls = e.property(key); npc_actor_class(cls))
                classes.insert(cls);
    if (classes.empty())
        return;
    shipped_code["SERVER"] += npc_missing_runtime;
    for (const auto &cls : classes)
        shipped_start["SERVER"] += "    AddSpawnCallback( " + squirrel_string(cls) + ", ResourceNpc_LeaveOutMissing )\n";
}
// Spawners and points with rb_spawn_now. An NPC that stands in a wall stays, as it does when the game spawns it.
constexpr const char *spawn_now_code = R"SQ(    ResourceSpawnRun run = ResourceSpawners_NewRun( ResourceSpawners_GetByKey( "rb_spawn_now", "1" ) )
    run.label = "map start"
    run.keepBlocked = true
    ResourceSpawners_Start( run )
)SQ";
void npc_script_output(const Document &document, std::map<std::string, std::string> &shipped_global,
                       std::map<std::string, std::string> &shipped_code,
                       std::map<std::string, std::string> &shipped_start)
{
    std::string cases, squads;
    bool spawn_now = false;
    std::set<std::string> classes, names, weapons, kept_alive;
    const auto on = [](const Entity &e, const char *key) { return e.property(key) == "1"; };
    for (const auto &e : document.entities)
    {
        const auto cls = e.property("classname"), name = e.property("targetname");
        const auto label = cls + " " + std::to_string(e.id);
        if (on(e, "script_buddha"))
            if (const auto kept = cls == "spawner" ? e.property("spawnclass") : cls; npc_actor_class(kept))
                kept_alive.insert(kept);
        if (npc_actor_class(cls))
        {
            const auto loop = e.property("rb_npc_loop"), area = e.property("rb_npc_area");
            const bool jobs = on(e, "rb_npc_jobs"), friendly = on(e, "rb_npc_friendly"),
                       wander = on(e, "rb_npc_wander");
            bool off = on(e, "rb_npc_ai_off");
            std::string armed;
            std::istringstream list(e.property("rb_npc_weapons"));
            for (std::string weapon; list >> weapon; weapons.insert(weapon))
                armed += (armed.empty() ? " " : ", ") + squirrel_string(weapon);
            if (loop.empty() && area.empty() && !jobs && !friendly && !wander && !off && armed.empty())
                continue;
            if (wander && area.empty())
                fail(label + " wanders, so it needs an NPC area to stay in");
            if (name.empty() || !names.insert(name).second)
                fail(label + " uses NPC options, so it needs a targetname no other NPC with options has");
            classes.insert(cls);
            cases += "        case " + squirrel_string(name) + ":\n            options.known = true\n";
            if (!armed.empty())
                cases += "            options.weapons = [" + armed + " ]\n";
            if (friendly)
                cases += "            options.friendly = true\n";
            if (jobs)
                cases += "            options.jobs = true\n";
            if (wander)
                cases += "            options.wander = true\n";
            if (!loop.empty() && !off)
            {
                const auto route = npc_route(document, loop);
                if (route.why.empty())
                    cases += "            options.loop = " + npc_vectors(route.points, "origin") + "\n";
                else
                {
                    off = true;
                    cases += "            options.why = " + squirrel_string(route.why) + "\n";
                }
            }
            if (off)
                cases += "            options.aiOff = true\n";
            if (!area.empty())
            {
                const auto box = npc_area_box(document, area, label);
                if (!box.holds(e))
                    fail(label + " starts outside its NPC area \"" + area + "\". Move it inside");
                cases += "            options.hasArea = true\n            options.areaMin = " + vector_literal(box.low) +
                         "\n            options.areaMax = " + vector_literal(box.high) + "\n";
            }
            cases += "            break\n";
        }
        else if (cls == "rb_npc_squad_cycle")
        {
            const auto squad = e.property("squadname"), area = e.property("area");
            if (std::none_of(document.entities.begin(), document.entities.end(), [&](const Entity &n) {
                    return npc_actor_class(n.property("classname")) && n.property("squadname") == squad;
                }))
                fail(label + " runs the squad \"" + squad + "\", but no NPC in the map has that squad name");
            const auto box = npc_area_box(document, area, label);
            std::vector<const Entity *> cover;
            for (const auto &n : document.entities)
                if (n.property("classname").starts_with("info_node_cover") && box.holds(n))
                    cover.push_back(&n);
            std::string stages;
            std::istringstream list(e.property("stages"));
            for (std::string stage; list >> stage;)
                stages += (stages.empty() ? " " : ", ") + squirrel_string(stage);
            if (stages.empty())
                fail(label + " has no stages");
            squads += "    {\n        ResourceSquad squad\n        squad.squad = " + squirrel_string(squad) +
                      "\n        squad.stages = [" + stages + " ]\n        squad.stageTime = " +
                      number(numbers(e.property("stage_time"), 1, label + " stage_time")[0]) +
                      "\n        squad.objective = " + vector_literal(numbers(e.property("origin"), 3, "origin")) +
                      "\n        squad.areaMin = " + vector_literal(box.low) +
                      "\n        squad.areaMax = " + vector_literal(box.high) + "\n";
            if (const auto first = e.property("route"); !first.empty())
                if (const auto route = npc_route(document, first); route.why.empty())
                    squads += "        squad.route = " + npc_vectors(route.points, "origin") + "\n";
            if (!cover.empty())
                squads += "        squad.cover = " + npc_vectors(cover, "origin") +
                          "\n        squad.coverAngles = " + npc_vectors(cover, "angles") + "\n";
            // The attacked place: where the named NPC or point is, else the objective.
            const auto *attacked = npc_named(document, e.property("attack_target"));
            squads += "        squad.attackPoint = " +
                      vector_literal(numbers((attacked ? *attacked : e).property("origin"), 3, "attack target origin")) + "\n";
            squads += "        squad.target = " + squirrel_string(e.property("attack_target")) +
                      "\n        squad.showStage = " + (on(e, "show_stage") ? "true" : "false") +
                      "\n        squad.panel = " + std::to_string(e.id) + "\n        thread ResourceSquad_Run( squad )\n    }\n";
        }
        else if (on(e, "rb_spawn_now"))
        {
            if (cls != "spawner" && !spawner_kind(e))
                fail(label + " cannot spawn an NPC by itself: the game has no script for this class");
            spawn_now = true;
        }
    }
    const bool options = !cases.empty() || !squads.empty() || !kept_alive.empty(), spawners = spawner_scripts_needed(document);
    if (!options && !spawners)
        return;
    auto &code = shipped_code["SERVER"];
    code += npc_runtime;
    code += "\nResourceNpc function ResourceNpc_Find( string name )\n{\n    ResourceNpc options\n";
    if (!cases.empty())
        code += "    switch ( name )\n    {\n" + cases + "    }\n";
    code += "    return options\n}\n\nvoid function ResourceNpc_EntitiesDidLoad()\n{\n" +
            std::string(spawn_now ? spawn_now_code : "") + squads + "}\n\n";
    auto &start = shipped_start["SERVER"];
    if (spawners)
    {
        shipped_global["SERVER"] += spawner_globals;
        code += spawner_runtime + spawner_classes(document);
        for (const auto &[cls, function] : spawner_kinds)
            start += "    ResourceSpawners_AddKind( " + squirrel_string(std::string(cls)) + ", " + std::string(function) + " )\n";
        for (const auto &settings : spawner_settings(document))
            start += "    ResourceSpawners_Precache( " + squirrel_string(settings) + " )\n";
        start += spawner_solids(document);
    }
    if (!options && !spawn_now)
        return;
    start += "    RegisterSignal( \"ResourceSquad_NextStage\" )\n    AddDamageCallback( \"player\", "
             "ResourceNpc_PlayerDamaged )\n    AddCallback_EntitiesDidLoad( ResourceNpc_EntitiesDidLoad )\n";
    for (const auto &weapon : weapons)
        for (const char *realm : {"SERVER", "CLIENT"})
            shipped_start[realm] += "    PrecacheWeapon( $" + squirrel_string(weapon) + " )\n";
    for (const auto &cls : classes)
        start += "    AddSpawnCallback( " + squirrel_string(cls) + ", ResourceNpc_Spawned )\n";
    for (const auto &cls : kept_alive)
        start += "    AddDamageFinalCallback( " + squirrel_string(cls) + ", ResourceNpc_KeepAlive )\n";
}
