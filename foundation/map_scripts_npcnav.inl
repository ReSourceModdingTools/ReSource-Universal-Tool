// Map script code for what NPCs do and for creatures and ships the stock game moves by script. Included by
// map_scripts.inl before compile(), in its namespace.
//   worldspawn _resource_show_ai "1": near the player the server draws where the NavMesh is, the AI graph nodes, the
//     map's navigation jumps, and for every NPC its state, its schedule, its goal and its path. Everything is read from
//     the running game, so it needs no list of NPCs. No script function gives the current task or the links between
//     graph nodes; the game's own ai_debug_tasks and the R5SDK's navmesh_draw settings show those.
//   rb_scripted_prop on an info_target: "flyer", "dropship" or "cargo bot", spawned by the stock script that owns it.
//     None of them is moved by AI.
// The game draws the shapes only while enable_debug_overlays is on, and the texts only while
// enable_debug_text_overlays is on; both are cheat settings of the player who hosts.
constexpr std::string_view ai_draw_runtime = R"SQ(
entity function ResourceAi_Viewer()
{
    if ( !GetConVarBool( "enable_debug_overlays" ) )
        return null
    foreach ( entity player in GetPlayerArray() )
    {
        if ( IsValid( player ) )
            return player
    }
    return null
}

// A stretch of NavMesh along a row. A single point has no length, so it is drawn as a cross.
void function ResourceAi_ShowStretch( vector start, vector end, float shown )
{
    if ( start != end )
    {
        DebugDrawLine( start, end, 0, 160, 255, false, shown )
        return
    }
    DebugDrawLine( start - < 12, 0, 0 >, start + < 12, 0, 0 >, 0, 160, 255, false, shown )
    DebugDrawLine( start - < 0, 12, 0 >, start + < 0, 12, 0 >, 0, 160, 255, false, shown )
}

// 1 row of samples per step, so the cost of a sweep is spread out. A row stays until the next sweep replaces it.
// The engine draws every overlay line on its own in every view, so samples that lie on 1 straight stretch of NavMesh
// share 1 line. A line ends where the NavMesh ends, bends or changes height.
void function ResourceAi_ShowNavMesh()
{
    const float SPACING = 64.0
    const float SAMPLE = 32.0 // the search areas of neighbor samples touch, so no gap between them is missed
    const float LIFT = 2.0
    const float ROW_TIME = 0.1
    int rows = int( RESOURCE_AI_REACH / SPACING )
    int samples = int( RESOURCE_AI_REACH / SAMPLE )
    float shown = ( rows * 2 + 1 ) * ROW_TIME + IntervalPerTick() * 2
    while ( true )
    {
        entity viewer = ResourceAi_Viewer()
        if ( viewer == null )
        {
            wait 0.5
            continue
        }
        vector center = viewer.GetOrigin()
        // Samples stay on 1 world grid while the player walks.
        float baseX = floor( center.x / SPACING ) * SPACING
        float baseY = floor( center.y / SPACING ) * SPACING
        float began = Time()
        for ( int y = -rows; y <= rows; y++ )
        {
            bool open = false
            vector start
            vector last
            float slope = 0.0
            for ( int x = -samples; x <= samples; x++ )
            {
                vector sample = < baseX + x * SAMPLE, baseY + y * SPACING, center.z >
                vector ornull found = NavMesh_ClampPointForHullWithExtents( sample, HULL_HUMAN, < SAMPLE * 0.5, SAMPLE * 0.5, RESOURCE_AI_REACH * 0.5 > )
                if ( found == null )
                {
                    if ( open )
                        ResourceAi_ShowStretch( start, last, shown )
                    open = false
                    continue
                }
                vector at = expect vector( found ) + < 0, 0, LIFT >
                // A point moved along the row is an edge: there is no NavMesh between it and its sample.
                float moved = at.x - sample.x
                if ( open )
                {
                    float run = at.x - start.x
                    bool joins = moved < 1.0 && at.x > last.x && fabs( at.y - start.y ) < LIFT * 0.5
                    if ( joins && start == last )
                        slope = ( at.z - start.z ) / run
                    // A step is steeper than any floor an NPC walks on.
                    if ( !joins || fabs( slope ) > 1.0 || fabs( start.z + slope * run - at.z ) > LIFT * 0.5 )
                    {
                        ResourceAi_ShowStretch( start, last, shown )
                        open = false
                    }
                }
                if ( !open )
                {
                    start = at
                    slope = 0.0
                }
                last = at
                open = moved > -1.0
                if ( !open )
                    ResourceAi_ShowStretch( start, last, shown )
            }
            if ( open )
                ResourceAi_ShowStretch( start, last, shown )
            // Rows keep to the clock, so a sweep never takes longer than its lines stay.
            wait max( began + ( y + rows + 1 ) * ROW_TIME - Time(), IntervalPerTick() )
        }
    }
}

void function ResourceAi_ShowNodes()
{
    const float STEP = 1.0 // nothing here moves
    float shown = STEP + IntervalPerTick() * 2
    while ( true )
    {
        entity viewer = ResourceAi_Viewer()
        if ( viewer != null )
        {
            vector center = viewer.GetOrigin()
            int count = NavMeshNode_GetNodeCount()
            for ( int i = 0; i < count; i++ )
            {
                vector at = NavMeshNode_GetNodePos( i )
                if ( Distance( at, center ) > RESOURCE_AI_REACH )
                    continue
                DebugDrawBox( at, < -6, -6, 0 >, < 6, 6, 12 >, 255, 160, 0, 40, shown )
                DebugDrawText( at + < 0, 0, 20 >, "node " + i, true, shown )
            }
        }
        wait STEP
    }
}

void function ResourceAi_ShowNote( vector start, vector end, string name )
{
    const float STEP = 1.0 // nothing here moves
    float shown = STEP + IntervalPerTick() * 2
    while ( true )
    {
        entity viewer = ResourceAi_Viewer()
        if ( viewer != null && Distance( viewer.GetOrigin(), start ) <= RESOURCE_AI_REACH )
        {
            if ( start != end )
                DebugDrawLine( start, end, 255, 0, 255, true, shown )
            DebugDrawText( ( start + end ) * 0.5, name, true, shown )
        }
        wait STEP
    }
}

void function ResourceAi_ShowNpcs()
{
    const float STEP = 0.2
    while ( true )
    {
        entity viewer = ResourceAi_Viewer()
        if ( viewer != null )
        {
            foreach ( entity npc in GetNPCArray() )
            {
                if ( !IsAlive( npc ) || Distance( npc.GetOrigin(), viewer.GetOrigin() ) > RESOURCE_AI_REACH )
                    continue
                vector top = npc.GetOrigin() + < 0, 0, npc.GetBoundingMaxs().z + 12 >
                DebugDrawText( top, npc.GetClassName() + " " + npc.GetNPCState() + " " + npc.GetCurScheduleName(), true, STEP * 1.5 )
                ResourceAi_ShowGoal( npc, STEP * 1.5 )
            }
        }
        wait STEP
    }
}
)SQ";
// The goal is the last order the map script gave, so it is known only when that script runs NPCs.
constexpr std::string_view ai_draw_goal = R"SQ(
void function ResourceAi_ShowGoal( entity npc, float shown )
{
    if ( !( npc in resourceNpc.goals ) )
        return
    vector goal = resourceNpc.goals[ npc ]
    DebugDrawBox( goal, < -8, -8, 0 >, < 8, 8, 16 >, 0, 255, 0, 60, shown )
    NavMesh_FindMeshPath_Result path = NavMesh_FindMeshPath( npc.GetOrigin(), ResourceAi_Hull( npc ), goal )
    if ( !path.pathFound )
    {
        // Only a jump connects the 2 places, or nothing does.
        DebugDrawLine( npc.GetOrigin(), goal, 255, 255, 0, true, shown )
        return
    }
    vector last = npc.GetOrigin()
    foreach ( vector point in path.points )
    {
        DebugDrawLine( last + < 0, 0, 4 >, point + < 0, 0, 4 >, 0, 255, 0, true, shown )
        last = point
    }
    DebugDrawLine( last + < 0, 0, 4 >, goal + < 0, 0, 4 >, 0, 255, 0, true, shown )
}
)SQ";
constexpr std::string_view ai_draw_no_goal = R"SQ(
void function ResourceAi_ShowGoal( entity npc, float shown )
{
}
)SQ";
struct ScriptedPropKind
{
    std::string_view name, call, needs, code;
};
// `call` plays 1 arrival at the origin and angles of a marker and returns when it has ended (map_scripts_deploy.inl), if
// the condition `needs` holds; the cargo bots are spawned together, 1 per closed node loop.
constexpr ScriptedPropKind scripted_prop_kinds[] = {
    {"flyer", "ResourceProp_Flyer", "ResourceProp_HasLoot( \"flyer\" )", R"SQ(
void function ResourceProp_Flyer( vector origin, vector angles )
{
    entity flyer = Flyers_CreateFlyerWithDeathBox( origin, angles, false )
    flyer.WaitSignal( "OnDestroy" )
}
)SQ"},
    {"dropship", "ResourceProp_Dropship", "", R"SQ(
void function ResourceProp_Dropship( vector origin, vector angles )
{
    array<entity> nobody
    // Nobody is there to see it before the first player.
    while ( GetPlayerArray_Alive().len() == 0 )
        wait 1.0
    waitthread RespawnPlayersInDropshipAtPoint( nobody, origin, angles )
}
)SQ"},
    {"cargo bot", "", "", R"SQ(
void function ResourceProp_CargoBots( int count )
{
    // A level that runs its own cargo bots has already used the path nodes.
    if ( FlagExists( "DronePathsInitialized" ) || !ResourceProp_HasLoot( "cargo bot" ) )
        return
    InitLootDrones()
    InitLootDronePaths()
    InitLootRollers()
    SpawnLootDrones( count )
}
)SQ"}};
constexpr std::string_view scripted_prop_loot = R"SQ(
// The stock scripts fill the flyer's box and the cargo bot's ball with loot and stop on an empty tier.
bool function ResourceProp_HasLoot( string kind )
{
    for ( int tier = 1; tier <= 4; tier++ )
    {
        if ( SURVIVAL_Loot_GetByTier( tier ).len() == 0 )
        {
            printt( "ReBuild:", kind, "not spawned, this game mode has no loot of tier", tier )
            return false
        }
    }
    return true
}
)SQ";
// Closed loops of cargo bot path nodes: the stock script gives each bot 1 of them.
std::size_t cargo_bot_loops(const Document &document)
{
    std::map<std::string, const Entity *> by_guid;
    std::vector<const Entity *> nodes;
    for (const auto &e : document.entities)
        if (e.property("script_name") == "loot_drone_path_node" && e.property("classname") == "script_mover_train_node")
        {
            nodes.push_back(&e);
            if (const auto guid = e.property("link_guid"); !guid.empty())
                by_guid[guid] = &e;
        }
    std::set<ObjectId> used;
    std::size_t loops = 0;
    for (const auto *first : nodes)
    {
        if (used.contains(first->id))
            continue;
        const auto *at = first;
        std::set<ObjectId> seen;
        while (at && seen.insert(at->id).second)
        {
            const auto next = by_guid.find(at->property("link_to_guid_0"));
            at = next == by_guid.end() ? nullptr : next->second;
        }
        if (at != first || seen.size() < 2)
            fail("Entity " + std::to_string(first->id) + " (cargo bot path node) is not part of a closed loop");
        used.insert(seen.begin(), seen.end());
        ++loops;
    }
    return loops;
}
// A script function that returns the narrowest NavMesh hull an NPC's body fits in.
std::string npc_hull_function(std::string_view function)
{
    constexpr std::pair<std::string_view, std::string_view> hulls[] = {
        {"small", "HULL_HUMAN"}, {"med_short", "HULL_PROWLER"}, {"medium", "HULL_MEDIUM"}};
    std::string code = "\nint function " + std::string(function) + "( entity npc )\n{\n    float radius = npc.GetBoundingMaxs().x\n";
    for (const auto &spec : map_navmesh_hull_specs())
        for (const auto &[name, constant] : hulls)
            if (spec.name == name)
                code += "    if ( radius <= " + number(spec.radius) + " )\n        return " + std::string(constant) + "\n";
    return code + "    return HULL_TITAN\n}\n";
}
// Runs after npc_script_output, whose code tells whether the map script gives NPCs orders.
void npcnav_script_output(const Document &document, std::map<std::string, std::string> &shipped_code,
                          std::map<std::string, std::string> &shipped_start, DeployOutput &deploy)
{
    const auto world = std::find_if(document.entities.begin(), document.entities.end(),
                                    [](const Entity &e) { return rb_is_world_class_s3(e.property("classname")); });
    const bool draw = world != document.entities.end() && world->property(show_ai_key) == "1";
    const auto where = [](const Entity &e, const char *key) {
        const auto value = e.property(key);
        return vector_literal(numbers(value.empty() ? "0 0 0" : value, 3, "Entity " + std::to_string(e.id) + " " + key));
    };
    std::string calls, notes;
    std::set<std::string_view> kinds;
    std::size_t bots = 0, arrivals = 0;
    for (const auto &e : document.entities)
    {
        const auto kind = e.property(scripted_prop_key);
        if (kind.empty())
            continue;
        const auto known = std::ranges::find(scripted_prop_kinds, kind, &ScriptedPropKind::name);
        if (known == std::end(scripted_prop_kinds))
            fail("Entity " + std::to_string(e.id) + " has an unknown " + std::string(scripted_prop_key) + " \"" + kind + "\"");
        kinds.insert(known->name);
        if (known->call.empty())
            ++bots;
        else
        {
            const auto defaults = deploy_prop(kind);
            if (!defaults)
                fail("foundation/profiles/rebuild/deploy.json does not say how a " + kind + " arrives");
            const auto arrive = "ResourceProp_Arrive" + std::to_string(arrivals++);
            deploy.code += "\nvoid function " + arrive + "()\n{\n    " + std::string(known->call) + "( " + where(e, "origin") +
                           ", " + where(e, "angles") + " )\n}\n";
            if (!known->needs.empty())
                calls += "    if ( " + std::string(known->needs) + " )\n    ";
            calls += "    thread " + deploy_call(deploy, e, *defaults, arrive) + "\n";
        }
        if (draw)
            notes += "    thread ResourceAi_ShowNote( " + where(e, "origin") + ", " + where(e, "origin") + ", " +
                     squirrel_string(kind + ": scripted, no AI") + " )\n";
    }
    if (bots)
    {
        if (const auto loops = cargo_bot_loops(document); bots > loops)
            fail("The map has " + std::to_string(bots) + " cargo bots but " + std::to_string(loops) +
                 " closed loops of loot_drone_path_node script_mover_train_node nodes: each bot needs its own");
        calls += "    thread ResourceProp_CargoBots( " + std::to_string(bots) + " )\n";
    }
    auto code = std::string();
    if (!kinds.empty())
    {
        code += scripted_prop_loot;
        for (const auto &kind : scripted_prop_kinds)
            if (kinds.contains(kind.name))
                code += kind.code;
    }
    if (draw)
    {
        const auto &profile = ai_navigation_profile();
        for (const auto &e : document.entities)
        {
            if (e.property("classname") != "rb_nav_jump")
                continue;
            const auto start = numbers(e.property("origin"), 3, "navigation jump origin");
            const auto end = numbers(e.property("end"), 3, "navigation jump end");
            const Vec3 a{start[0], start[1], start[2]}, b{end[0], end[1], end[2]};
            unsigned type = unsigned(std::strtoul(e.property("traverse_type").c_str(), nullptr, 10));
            type = type ? type : nav_traverse_type(a, b);
            std::string name = "type " + std::to_string(type);
            for (const auto &t : profile.traverse_types)
                if (t.type == type)
                    name = t.name + ", " + name;
            if (e.property("bidirectional") != "1")
                name += ", 1 way";
            notes += "    thread ResourceAi_ShowNote( " + where(e, "origin") + ", " + where(e, "end") + ", " +
                     squirrel_string(name) + " )\n";
        }
        code += "\nconst float RESOURCE_AI_REACH = " + number(volume_draw_reach) + "\n";
        const bool ordered = shipped_code["SERVER"].find("resourceNpc.goals") != std::string::npos;
        if (ordered)
            code += npc_hull_function("ResourceAi_Hull");
        code += ordered ? ai_draw_goal : ai_draw_no_goal;
        code += ai_draw_runtime;
        calls += "    thread ResourceAi_ShowNavMesh()\n    thread ResourceAi_ShowNodes()\n    thread ResourceAi_ShowNpcs()\n" + notes;
    }
    if (calls.empty())
        return;
    shipped_code["SERVER"] += code + "\nvoid function ResourceNpcNav_Start()\n{\n" + calls + "}\n";
    shipped_start["SERVER"] += "    AddCallback_EntitiesDidLoad( ResourceNpcNav_Start )\n";
}
