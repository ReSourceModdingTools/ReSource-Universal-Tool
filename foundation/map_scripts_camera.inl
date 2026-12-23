// Map script code for cameras of the Paths tool: a flight a script starts, one shown when a player first spawns, and
// views for spectators with nobody to watch. Each client flies its own camera along the legs of the path evaluator with
// the same formula (path::spline_point), so the game shows what the preview shows. Field of view and depth of field
// change along the way. The server only gives spectators a fixed place to stand, without which the game has no view for
// them. Included by map_scripts.inl before compile(), in its namespace. A map without a camera gets no code.
constexpr const char *camera_globals = "global function ResourceCamera_Play\nglobal function ResourceCamera_Stop\n";
constexpr const char *camera_runtime = R"SQ(
// What a point shows. 0 = field of view of the player, blur as the game has it.
struct ResourceCameraView
{
    float fov
    float nearStart
    float nearEnd
    float farStart
    float farEnd
}
struct ResourceCameraLeg
{
    float start
    float duration
    vector a
    vector b
    vector aSpeed
    vector bSpeed
    vector aAngles
    vector bAngles
    vector aTurn
    vector bTurn
    int fromView
    int toView
}
struct ResourceCamera
{
    string name
    float duration
    float loopStart // below 0: it ends
    bool face
    bool blurs
    array<ResourceCameraView> views
    array<ResourceCameraLeg> legs
}
struct
{
    array<ResourceCamera> byScript
    array<ResourceCamera> onSpawn
    array<ResourceCamera> spectator
    bool spawned = false
    int playing = 0 // cameras a script or a spawn started; spectator views wait for them
} resourceCamera

void function ResourceCamera_View( ResourceCamera data, float fov, float nearStart, float nearEnd, float farStart, float farEnd )
{
    ResourceCameraView view
    view.fov = fov
    view.nearStart = nearStart
    view.nearEnd = nearEnd
    view.farStart = farStart
    view.farEnd = farEnd
    if ( nearEnd > 0.0 || farEnd > 0.0 )
        data.blurs = true
    data.views.append( view )
}

void function ResourceCamera_Leg( ResourceCamera data, float start, float duration, vector a, vector b, vector aSpeed, vector bSpeed, vector aAngles, vector bAngles, vector aTurn, vector bTurn, int fromView, int toView )
{
    ResourceCameraLeg leg
    leg.start = start
    leg.duration = duration
    leg.a = a
    leg.b = b
    leg.aSpeed = aSpeed
    leg.bSpeed = bSpeed
    leg.aAngles = aAngles
    leg.bAngles = bAngles
    leg.aTurn = aTurn
    leg.bTurn = bTurn
    leg.fromView = fromView
    leg.toView = toView
    data.legs.append( leg )
}

vector function ResourceCamera_Point( vector a, vector b, vector aSpeed, vector bSpeed, float duration, float f )
{
    float g = 1.0 - f
    return a + ( b - a ) * ( f * f * ( 3.0 - 2.0 * f ) ) + aSpeed * ( duration * f * g * g ) - bSpeed * ( duration * f * f * g )
}

vector function ResourceCamera_Way( ResourceCameraLeg leg, float f )
{
    float g = 1.0 - f
    return ( leg.b - leg.a ) * ( 6.0 * f * g / leg.duration ) + leg.aSpeed * ( g * ( 1.0 - 3.0 * f ) ) + leg.bSpeed * ( f * ( 3.0 * f - 2.0 ) )
}

// Field of view and blur go from one point to the next while the camera does.
void function ResourceCamera_StartLeg( entity player, entity camera, ResourceCamera data, ResourceCameraLeg leg )
{
    ResourceCameraView from = data.views[ leg.fromView ]
    ResourceCameraView to = data.views[ leg.toView ]
    bool moves = leg.duration > 0.0 && leg.fromView != leg.toView
    camera.SetTargetFOV( from.fov > 0.0 ? from.fov : player.GetFOV(), true, EASING_CUBIC_INOUT, 0.0 )
    if ( moves )
        camera.SetTargetFOV( to.fov > 0.0 ? to.fov : player.GetFOV(), true, EASING_CUBIC_INOUT, leg.duration )
    if ( !data.blurs )
        return

    if ( from.nearEnd > 0.0 )
        DoF_SetNearDepth( from.nearStart, from.nearEnd )
    else
        DoF_SetNearDepthToDefault()
    if ( from.farEnd > 0.0 )
        DoF_SetFarDepth( from.farStart, from.farEnd )
    else
        DoF_SetFarDepthToDefault()
    if ( !moves )
        return
    if ( to.nearEnd > 0.0 )
        DoF_LerpNearDepth( to.nearStart, to.nearEnd, leg.duration )
    else
        DoF_LerpNearDepthToDefault( leg.duration )
    if ( to.farEnd > 0.0 )
        DoF_LerpFarDepth( to.farStart, to.farEnd, leg.duration )
    else
        DoF_LerpFarDepthToDefault( leg.duration )
}

// once: ends after its path, or after 1 round of a loop. Otherwise it goes round, or stays at the end, until stopped.
void function ResourceCamera_Run( entity player, ResourceCamera data, bool once )
{
    player.Signal( "ResourceCamera_Stop" ) // the player has 1 camera at a time
    player.EndSignal( "ResourceCamera_Stop" )
    player.EndSignal( "OnDestroy" )

    entity camera = CreateClientSidePointCamera( data.legs[ 0 ].a, data.legs[ 0 ].aAngles, player.GetFOV() )
    bool blurs = data.blurs
    OnThreadEnd(
        function() : ( player, camera, blurs )
        {
            if ( IsValid( player ) )
                player.ClearMenuCameraEntity()
            if ( IsValid( camera ) )
                camera.Destroy()
            if ( blurs )
            {
                DoF_SetNearDepthToDefault()
                DoF_SetFarDepthToDefault()
            }
        }
    )

    float started = Time()
    int at = -1
    bool shown = false
    while ( true )
    {
        float t = Time() - started
        if ( once && shown && t >= data.duration )
            return
        if ( !once && data.loopStart >= 0.0 )
        {
            while ( t > data.duration )
            {
                started += data.duration - data.loopStart
                t = Time() - started
                at = -1
            }
        }
        int last = at
        if ( at < 0 )
            at = 0
        while ( at + 1 < data.legs.len() && t >= data.legs[ at + 1 ].start )
            at++
        ResourceCameraLeg leg = data.legs[ at ]
        if ( at != last )
            ResourceCamera_StartLeg( player, camera, data, leg )

        float f = leg.duration > 0.0 ? min( ( t - leg.start ) / leg.duration, 1.0 ) : 1.0
        vector angles = ResourceCamera_Point( leg.aAngles, leg.bAngles, leg.aTurn, leg.bTurn, leg.duration, f )
        if ( data.face && leg.duration > 0.0 )
        {
            vector way = ResourceCamera_Way( leg, max( RESOURCE_CAMERA_EDGE, min( f, 1.0 - RESOURCE_CAMERA_EDGE ) ) )
            if ( Length( way ) > 0.0 )
                angles = VectorToAngles( way )
        }
        camera.SetOrigin( ResourceCamera_Point( leg.a, leg.b, leg.aSpeed, leg.bSpeed, leg.duration, f ) )
        camera.SetAngles( angles )
        if ( !shown )
            player.SetMenuCameraEntity( camera )
        shown = true
        WaitFrame()
    }
}

void function ResourceCamera_PlayThread( entity player, array<ResourceCamera> cameras, bool once )
{
    player.EndSignal( "OnDestroy" )
    player.Signal( "ResourceCamera_PlayEnd" )
    player.EndSignal( "ResourceCamera_PlayEnd" )
    resourceCamera.playing++
    OnThreadEnd(
        function() : ()
        {
            resourceCamera.playing--
        }
    )
    foreach ( ResourceCamera data in cameras )
        waitthread ResourceCamera_Run( player, data, once )
}

// For scripts: shows a camera of the map by its name to the player of this client.
void function ResourceCamera_Play( string name )
{
    foreach ( array<ResourceCamera> group in [ resourceCamera.byScript, resourceCamera.onSpawn, resourceCamera.spectator ] )
    {
        foreach ( ResourceCamera data in group )
        {
            if ( data.name != name )
                continue
            thread ResourceCamera_PlayThread( GetLocalClientPlayer(), [ data ], data.loopStart < 0.0 && data.duration > 0.0 )
            return
        }
    }
    printt( "ReBuild camera: the map has no camera named", name )
}

void function ResourceCamera_Stop()
{
    entity player = GetLocalClientPlayer()
    if ( !IsValid( player ) )
        return
    player.Signal( "ResourceCamera_PlayEnd" )
    player.Signal( "ResourceCamera_Stop" )
}
)SQ";
constexpr const char *camera_spawn_runtime = R"SQ(
void function ResourceCamera_OnSpawn()
{
    if ( resourceCamera.spawned )
        return
    resourceCamera.spawned = true
    thread ResourceCamera_PlayThread( GetLocalClientPlayer(), resourceCamera.onSpawn, true )
}
)SQ";
constexpr const char *camera_spectator_runtime = R"SQ(
bool function ResourceCamera_NobodyToWatch( entity player )
{
    int mode = player.GetObserverMode()
    if ( mode == OBS_MODE_STATIC || mode == OBS_MODE_STATIC_LOCKED )
        return true
    if ( mode == OBS_MODE_IN_EYE || mode == OBS_MODE_IN_EYE_SIMPLE || mode == OBS_MODE_CHASE )
        return !IsValid( player.GetObserverTarget() )
    return false
}

// 1 camera that loops or stands still keeps going; otherwise they take turns.
void function ResourceCamera_ShowSpectator( entity player )
{
    player.EndSignal( "OnDestroy" )
    player.EndSignal( "ResourceCamera_SpectatorEnd" )
    bool alone = resourceCamera.spectator.len() == 1
    while ( true )
    {
        foreach ( ResourceCamera data in resourceCamera.spectator )
        {
            while ( resourceCamera.playing > 0 )
                WaitFrame()
            waitthread ResourceCamera_Run( player, data, !alone || ( data.loopStart < 0.0 && data.duration > 0.0 ) )
        }
    }
}

void function ResourceCamera_WatchSpectator( entity player )
{
    player.EndSignal( "OnDestroy" )
    while ( true )
    {
        while ( !ResourceCamera_NobodyToWatch( player ) )
            WaitFrame()
        thread ResourceCamera_ShowSpectator( player )
        while ( ResourceCamera_NobodyToWatch( player ) )
            WaitFrame()
        player.Signal( "ResourceCamera_SpectatorEnd" )
        if ( resourceCamera.playing == 0 )
            player.Signal( "ResourceCamera_Stop" )
    }
}

void function ResourceCamera_StartSpectator( entity player )
{
    thread ResourceCamera_WatchSpectator( player )
}
)SQ";

void camera_script_output(const Document &document, std::map<std::string, std::string> &shipped_global,
                          std::map<std::string, std::string> &shipped_code,
                          std::map<std::string, std::string> &shipped_start,
                          std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    const auto graph = path::build_path_graph(document);
    const auto &catalog = path::catalog();
    const auto vec = [](Vec3 v) { return vector_literal({v.x, v.y, v.z}); };
    struct Made
    {
        ObjectId id{};
        std::string label;
        double duration{};
    };
    std::map<std::string, ObjectId> names;
    std::vector<Made> spectators;
    std::string code, calls, server;
    std::size_t count = 0;
    bool spawns = false;
    for (std::size_t i = 0; i < graph.followers.size(); ++i)
    {
        const auto &me = graph.followers[i];
        const auto &type = catalog.followers[std::size_t(me.type)];
        if (type.motion != path::Motion::Camera)
            continue;
        const auto name = path::value(me.properties, "targetname");
        const auto label = type.label + " " + (name.empty() ? std::to_string(me.id) : "\"" + name + "\"");
        const auto plan = path::plan_path(graph, int(i));
        for (const auto &issue : plan.issues)
            if (issue.error)
                fail(label + (issue.entity == me.id ? ": " : ", point " + std::to_string(issue.entity) + ": ") + issue.text);
        const auto play = path::value(me.properties, "rb_camera_play");
        const bool spawn = play == "spawn", spectate = play == "spectate";
        if (!spawn && !spectate && name.empty())
            fail(label + " needs a name, because a script starts it by name. Select it in the Paths tool and it gets one");
        if (!name.empty())
            if (const auto [it, added] = names.emplace(name, me.id); !added)
                fail(label + " shares its name with camera " + std::to_string(it->second) + ". Give it its own name");

        const auto made = "ResourceCamera_Make" + std::to_string(count++);
        std::string body = "    ResourceCamera data\n    data.name = " + squirrel_string(name) +
                           "\n    data.duration = " + number(plan.duration) + "\n    data.loopStart = " +
                           number(plan.loop_start ? *plan.loop_start : -1) + "\n    data.face = " +
                           (plan.face_motion ? "true" : "false") + "\n";
        std::map<int, int> views; // node, index of its view
        const auto view = [&](int node) {
            const auto [it, added] = views.emplace(node, int(views.size()));
            if (added)
            {
                const auto &properties = node < 0 ? me.properties : graph.nodes[std::size_t(node)].properties;
                body += "    ResourceCamera_View( data";
                for (const auto *key : {"rb_camera_fov", "rb_camera_near_start", "rb_camera_near_end", "rb_camera_far_start",
                                        "rb_camera_far_end"})
                    body += ", " + number(path::setting(properties, key));
                body += " )\n";
            }
            return std::to_string(it->second);
        };
        const auto add = [&](const path::Leg &leg) {
            const auto from = view(leg.from), to = view(leg.to);
            body += "    ResourceCamera_Leg( data, " + number(leg.start) + ", " + number(leg.duration);
            for (const auto &v : {leg.a, leg.b, leg.a_speed, leg.b_speed, leg.a_angles, leg.b_angles, leg.a_turn, leg.b_turn})
                body += ", " + vec(v);
            body += ", " + from + ", " + to + " )\n";
        };
        // A jump takes no time, so the leg after it shows the new place; only a last one is a leg of its own. A camera
        // without a path or a wait is a single view.
        for (const auto &leg : plan.legs)
            if (leg.kind != path::LegKind::Teleport)
                add(leg);
        if (plan.legs.empty() || (plan.legs.back().kind == path::LegKind::Teleport && !plan.loop_start))
        {
            path::Leg stay;
            stay.kind = path::LegKind::Wait;
            stay.start = plan.duration;
            stay.from = stay.to = plan.legs.empty() ? -1 : plan.legs.back().to;
            stay.a = stay.b = plan.legs.empty() ? plan.rest : plan.legs.back().b;
            stay.a_angles = stay.b_angles = plan.legs.empty() ? plan.rest_angles : plan.legs.back().b_angles;
            add(stay);
        }
        code += "\nResourceCamera function " + made + "()\n{\n" + body + "    return data\n}\n";
        calls += std::string("    resourceCamera.") + (spawn ? "onSpawn" : spectate ? "spectator" : "byScript") + ".append( " +
                 made + "() )\n";
        spawns |= spawn;
        if (spectate)
        {
            if (spectators.empty())
            {
                const auto pose = path::pose_at_time(plan, 0);
                // The engine takes 0 0 0 for a place nobody has set.
                if (pose.position.x == 0 && pose.position.y == 0 && pose.position.z == 0)
                    fail(label + " starts at 0 0 0, which the game takes for no place at all. Move it a little");
                server = "    player.SetObserverModeStaticPosition( " + vec(pose.position) +
                         " )\n    player.SetObserverModeStaticAngles( " + vec(pose.angles) +
                         " )\n    player.SetObserverModeStaticFOVOverride( " +
                         number(path::setting(me.properties, "rb_camera_fov")) + " )\n";
            }
            spectators.push_back({me.id, label, plan.duration});
        }
    }
    if (!count)
        return;
    if (warnings && spectators.size() > 1)
        for (const auto &s : spectators)
            if (s.duration <= 0)
                warnings->push_back({s.id, s.label + ": it takes turns with other spectator cameras but shows for 0 seconds. "
                                                     "Set Start after, or give it a path"});
    shipped_global["CLIENT"] += camera_globals;
    shipped_code["CLIENT"] += "\nconst float RESOURCE_CAMERA_EDGE = " + number(path::spline_edge) + "\n" + camera_runtime +
                              (spawns ? camera_spawn_runtime : "") + (spectators.empty() ? "" : camera_spectator_runtime) + code;
    auto &start = shipped_start["CLIENT"];
    for (const auto *signal : {"ResourceCamera_Stop", "ResourceCamera_PlayEnd", "ResourceCamera_SpectatorEnd"})
        start += "    RegisterSignal( " + squirrel_string(signal) + " )\n";
    start += calls;
    if (spawns)
        start += "    AddCallback_OnYouRespawned( ResourceCamera_OnSpawn )\n";
    if (spectators.empty())
        return;
    start += "    AddCallback_OnClientScriptInit( ResourceCamera_StartSpectator )\n";
    shipped_code["SERVER"] += "\n// Where spectators with nobody to watch stand.\nvoid function ResourceCamera_PlaceSpectator( "
                              "entity player )\n{\n" + server + "}\n";
    shipped_start["SERVER"] += "    AddCallback_OnClientConnected( ResourceCamera_PlaceSpectator )\n"
                               "    AddCallback_OnPlayerRespawned( ResourceCamera_PlaceSpectator )\n";
}

void test_camera_scripts()
{
    const auto check = [](bool ok, const std::string &what) {
        if (!ok)
            fail("camera scripts: " + what);
    };
    const auto output = [](const Document &d) {
        std::map<std::string, std::string> global, code, start;
        camera_script_output(d, global, code, start, nullptr);
        return std::array{global["CLIENT"] + code["CLIENT"] + start["CLIENT"], code["SERVER"] + start["SERVER"]};
    };
    const auto has = [](const std::string &text, std::string_view part) { return text.find(part) != text.npos; };
    for (const auto &type : path::catalog().followers)
    {
        if (type.motion != path::Motion::Camera)
            continue;
        const auto &on = path::catalog().nodes[std::size_t(type.node)];
        Document d;
        check(output(d)[0].empty() && output(d)[1].empty(), "a map without a camera gets code");
        const auto add = [&](const std::string &classname, const std::string &editorclass, const char *origin) -> Entity & {
            Entity e;
            e.id = d.next_id++;
            e.properties = {{"classname", classname}, {"editorclass", editorclass}, {"origin", origin}, {"angles", "0 0 0"}};
            d.entities.push_back(std::move(e));
            return d.entities.back();
        };
        const auto refused = [&] {
            try
            {
                output(d);
                return false;
            }
            catch (const std::exception &)
            {
                return true;
            }
        };
        auto &point = add(on.classname, on.editorclass, "800 0 64");
        point.set_property("link_guid", "aa");
        point.set_property("rb_camera_far_start", "300");
        auto &camera = add(type.classes.front(), type.editorclass, "0 0 64");
        camera.set_property("path_speed", "200");
        camera.set_property("link_to_guid_0", "aa");
        check(refused(), "a camera a script cannot name is accepted");
        d.entities[1].set_property("targetname", "intro");
        check(refused(), "a blur with 1 distance is accepted");
        d.entities[0].set_property("rb_camera_far_end", "900");
        auto text = output(d);
        check(has(text[0], "global function ResourceCamera_Play\n") && has(text[0], "data.name = \"intro\"") &&
                  has(text[0], "data.duration = 4.0") && has(text[0], "( data, 0.0, 0.0, 0.0, 300.0, 900.0 )") &&
                  has(text[0], "byScript.append( ResourceCamera_Make0() )") && text[1].empty(),
              "a camera for scripts is wrong");
        d.entities[1].set_property("rb_camera_play", "spawn");
        text = output(d);
        check(has(text[0], "AddCallback_OnYouRespawned( ResourceCamera_OnSpawn )") && text[1].empty(), "a spawn camera is wrong");
        d.entities[1].set_property("rb_camera_play", "spectate");
        text = output(d);
        check(has(text[0], "AddCallback_OnClientScriptInit( ResourceCamera_StartSpectator )") &&
                  has(text[1], "SetObserverModeStaticPosition( <0.0, 0.0, 64.0> )"),
              "a spectator camera is wrong");
        d.entities[1].set_property("origin", "0 0 0");
        check(refused(), "a spectator place the engine ignores is accepted");
    }
}
