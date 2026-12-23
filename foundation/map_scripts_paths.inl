// Map script code for what follows a path without a stock script behind it: floating physics movers, trains with
// their cars and air ships. Included by map_scripts.inl before compile(), in its namespace; uses its literal
// helpers and the path evaluator, so the game gets the same numbers the preview shows. Followers with a stock
// script (movers, rotators, seesaws) are only checked, and get what they carry attached where the stock script does
// not do it. A map without either gets no code.
constexpr const char *path_nodes_runtime = R"SQ(
bool function ResourcePath_Flag( entity node, string key )
{
    return node.HasKey( key ) && node.GetValueForKey( key ) != ""
}

float function ResourcePath_Number( entity node, string key )
{
    return ResourcePath_Flag( node, key ) ? float( node.GetValueForKey( key ) ) : 0.0
}

entity function ResourcePath_Pick( entity mover, entity at )
{
    array<entity> nodes = GetNextMoverPathNodes( at )
    if ( nodes.len() == 0 )
        return null
    if ( at != mover && mover.GetTargetName() != "" )
    {
        foreach ( entity node in nodes )
        {
            if ( node.HasKey( "script_noteworthy" ) && node.GetValueForKey( "script_noteworthy" ) == mover.GetTargetName() )
                return node
        }
    }
    return nodes.getrandom()
}
)SQ";
// The engine moves a physics mover once per think, so it counts as arrived within one think of travel or its bob.
constexpr const char *path_physics_runtime = R"SQ(
void function ResourcePath_Physics( entity mover, float speed, float pull, float bob, bool face, float delay )
{
    EndSignal( mover, "OnDestroy" )
    mover.SetMaxSpeed( speed )
    mover.SetAccelScale( pull )
    mover.SetBobScale( bob )
    if ( delay > 0.0 )
        wait delay

    entity node = ResourcePath_Pick( mover, mover )
    while ( IsValid( node ) )
    {
        vector goal = node.GetOrigin()
        float yaw = node.GetAngles().y
        if ( face && Distance( goal, mover.GetOrigin() ) > 0.0 )
            yaw = VectorToAngles( goal - mover.GetOrigin() ).y
        mover.SetDesiredYaw( yaw )
        mover.SetMoveToPositionWorld( goal )
        float reach = max( speed * RESOURCE_PATH_THINK, bob )
        while ( Distance( mover.GetOrigin(), goal ) > reach )
            WaitFrame()

        mover.Signal( "ReachedPathNode", { pathNode = node } )
        if ( ResourcePath_Flag( node, "scr_flag_set" ) )
            FlagSet( node.GetValueForKey( "scr_flag_set" ) )
        if ( ResourcePath_Flag( node, "scr_flag_clear" ) )
            FlagClear( node.GetValueForKey( "scr_flag_clear" ) )
        if ( ResourcePath_Flag( node, "scr_flag_wait" ) )
            FlagWait( node.GetValueForKey( "scr_flag_wait" ) )
        if ( ResourcePath_Flag( node, "scr_flag_wait_clear" ) )
            FlagWaitClear( node.GetValueForKey( "scr_flag_wait_clear" ) )
        float hold = ResourcePath_Number( node, "path_wait" )
        if ( hold > 0.0 )
            wait hold
        if ( ResourcePath_Number( node, "path_speed" ) > 0.0 )
        {
            speed = ResourcePath_Number( node, "path_speed" )
            mover.SetMaxSpeed( speed )
        }
        // Lets the server go on when nodes stand within reach of each other.
        WaitFrame()
        node = ResourcePath_Pick( mover, node )
    }
    mover.Signal( "ReachedPathEnd" )
}
)SQ";
constexpr const char *path_train_runtime = R"SQ(
struct ResourceTrain
{
    float speed
    float accel
    float delay
    float roll
    float rollMax
    float rollAhead
    array<string> cars
    array<float> spacing
}

float function ResourcePath_StopTime( entity node )
{
    return ( node.HasKey( "path_wait" ) && node.GetValueForKey( "path_wait" ) != "" ) ? float( node.GetValueForKey( "path_wait" ) ) : 0.0
}

// The next node the train stops at: one with a stop time, or the end of the track. Walked along the track itself,
// because a stop node the train cannot reach hangs the server. null = a loop without stops.
entity function ResourcePath_NextStop( entity from )
{
    array<entity> passed
    entity node = from.GetNextTrainNode()
    while ( IsValid( node ) && !passed.contains( node ) )
    {
        if ( ResourcePath_StopTime( node ) > 0.0 || !IsValid( node.GetNextTrainNode() ) )
            return node
        passed.append( node )
        node = node.GetNextTrainNode()
    }
    return null
}

void function ResourcePath_Train( entity train, entity first, ResourceTrain data )
{
    EndSignal( train, "OnDestroy" )
    // Carries and pushes players, as the game's own trains do.
    train.SetPusher( true )
    if ( data.roll > 0.0 )
        train.Train_AutoRoll( data.roll, data.rollMax, data.rollAhead )

    float behind = 0.0
    entity front = train
    foreach ( int i, string name in data.cars )
    {
        array<entity> found = GetEntArrayByName_Expensive( name )
        if ( found.len() == 0 )
        {
            printt( "ReBuild train", train.GetTargetName(), "has no car", name )
            continue
        }
        entity car = found[ 0 ]
        car.SetPusher( true )
        behind += data.spacing[ i ] > 0.0 ? data.spacing[ i ] : car.GetBoundingMaxs().x - front.GetBoundingMins().x
        if ( data.roll > 0.0 )
            car.Train_AutoRoll( data.roll, data.rollMax, data.rollAhead )
        car.Train_Follow( train, behind )
        front = car
    }

    if ( data.delay > 0.0 )
        wait data.delay
    train.Train_MoveToTrainNodeEx( first, 0, 0, data.speed, data.accel )
    entity at = first
    while ( true )
    {
        entity stop = ResourcePath_NextStop( at )
        if ( !IsValid( stop ) )
            return
        // A loop with 1 stop: leave the station before asking for the same one again.
        if ( stop == at )
        {
            do
            {
                WaitSignal( train, "OnArriveAtTrainNode" )
            }
            while ( train.Train_GetLastNode() == at )
        }
        train.Train_SetStopNode( stop )
        WaitSignal( train, "OnTrainStopped" )
        float hold = ResourcePath_StopTime( stop )
        if ( hold <= 0.0 || !IsValid( stop.GetNextTrainNode() ) )
            return
        wait hold
        at = stop
        train.Train_SetStopNode( null )
        train.Train_MoveToTrainNodeEx( train.Train_GetLastNode(), train.Train_GetLastDistance(), 0, data.speed, data.accel )
    }
}
)SQ";
constexpr const char *path_air_runtime = R"SQ(
// loop: fly round and round. nodeSpeed: use the speed of the nodes. last = first: 1 node, fly straight to it.
void function ResourcePath_Air( entity ship, entity first, entity last, bool loop, bool nodeSpeed, float delay )
{
    EndSignal( ship, "OnDestroy" )
    EndSignal( ship, "OnDeath" )
    if ( delay > 0.0 )
        wait delay
    if ( loop )
        ship.FlyPath( first )
    else if ( first == last )
        ship.FlyToPoint( first.GetOrigin() )
    else if ( nodeSpeed )
        ship.FlyToNodeUseNodeSpeed( last )
    else
        ship.FlyToNodeViaPath( last )
}
)SQ";
constexpr const char *path_attach_runtime = R"SQ(
// Attaches what these movers carry, where no stock script does it. byParent: the carried things link to the mover and
// have one of the classes; otherwise the mover links to them, and the classes are its path nodes.
void function ResourcePath_Attach( string moverClass, string editorClass, bool byParent, array<string> classes )
{
    foreach ( entity mover in GetEntArrayByClass_Expensive( moverClass ) )
    {
        if ( GetEditorClass( mover ) != editorClass )
            continue
        array<entity> linked = byParent ? mover.GetLinkParentArray() : mover.GetLinkEntArray()
        foreach ( entity child in linked )
        {
            if ( classes.contains( child.GetClassName() ) != byParent || IsValid( child.GetParent() ) )
                continue
            if ( !byParent && child.HasKey( "no_parent" ) && child.GetValueForKey( "no_parent" ) != "" )
                continue
            child.SetParent( mover, "", true )
        }
    }
}
)SQ";
constexpr const char *path_find_runtime = R"SQ(
entity function ResourcePath_Find( string name )
{
    array<entity> found = GetEntArrayByName_Expensive( name )
    if ( found.len() > 0 )
        return found[ 0 ]
    printt( "ReBuild path: nothing in the map is named", name )
    return null
}
)SQ";

// Empty when the model can carry a physics mover; otherwise why not, in plain words.
std::string path_model_problem(const std::string &model)
{
    if (model.empty())
        return "needs a model with collision";
    const auto package = npc_asset_package(model);
    if (package.empty())
        return {}; // not in the installed packages; the asset checks of the build report that
    try
    {
        const auto pkg = open_rpak_metadata(package);
        for (const auto &asset : pkg.assets)
            if (asset.type == "mdl_" && rsr::lower(asset.name) == rsr::lower(model))
            {
                const auto data = model_metadata(pkg, asset);
                if (!data.collision || data.collision->triangles.empty())
                    return "its model " + model + " has no collision, and a floating mover needs it";
            }
    }
    catch (const std::exception &)
    {
        // A model whose metadata cannot be read is reported by the model checks of the build.
    }
    return {};
}

void path_script_output(const Document &document, std::map<std::string, std::string> &shipped_code,
                        std::map<std::string, std::string> &shipped_start,
                        std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    const auto graph = path::build_path_graph(document);
    if (graph.followers.empty())
        return;
    const auto &catalog = path::catalog();
    std::map<std::string, std::size_t> names;
    for (const auto &e : document.entities)
        if (auto name = e.property("targetname"); !name.empty())
            ++names[std::move(name)];
    std::string calls;
    std::set<path::Motion> used;
    std::set<int> attached; // follower types whose children the map script attaches
    // The stock mover script reads these without creating them, and a level script is what would: every path node's
    // flags are made during map init, before any mover starts. A switch track starts switched on.
    std::map<std::string, bool> flags; // name, starts on
    for (const auto &node : graph.nodes)
    {
        for (const auto *key : {"scr_flag_set", "scr_flag_clear", "scr_flag_wait", "scr_flag_wait_clear"})
            if (auto name = path::value(node.properties, key); !name.empty())
                flags.emplace(std::move(name), false);
        if (auto name = path::value(node.properties, "switchtrack_flag"); !name.empty())
            flags[std::move(name)] = true;
    }
    for (const auto &[name, on] : flags)
        shipped_start["SERVER"] += "    FlagInit( " + squirrel_string(name) + (on ? ", true" : "") + " )\n";
    for (std::size_t i = 0; i < graph.followers.size(); ++i)
    {
        const auto &me = graph.followers[i];
        const auto &type = catalog.followers[std::size_t(me.type)];
        if (me.lead >= 0 || type.motion == path::Motion::Camera) // cameras: map_scripts_camera.inl
            continue;
        const auto own = path::value(me.properties, "targetname");
        const auto label = type.label + " " + (own.empty() ? std::to_string(me.id) : "\"" + own + "\"");
        const bool generated = type.runtime == "generated";
        const auto plan = path::plan_path(graph, int(i));
        for (const auto &issue : plan.issues)
        {
            if (!issue.error)
                continue;
            const auto text = label + (issue.entity == me.id ? ": " : ", node " + std::to_string(issue.entity) + ": ") + issue.text;
            if (generated)
                fail(text);
            if (warnings)
                warnings->push_back({issue.entity, text});
        }
        if (type.attach_children && !me.children.empty())
            attached.insert(me.type);
        if (!generated)
            continue;
        const auto named = [&](const path::Properties &properties, const std::string &what) {
            const auto name = path::value(properties, "targetname");
            if (name.empty())
                fail(what + " needs a name so the map script can find it. Select it in the Paths tool and it gets one");
            if (names[name] > 1)
                fail(what + " shares its name \"" + name + "\" with something else. Give it its own name");
            return squirrel_string(name);
        };
        const auto set = [&](std::string_view key) { return number(path::setting(me.properties, key)); };
        const auto find = [](const std::string &name) { return "ResourcePath_Find( " + name + " )"; };
        std::string code = "        entity mover = " + find(named(me.properties, label)) + "\n";
        const auto delay = number(std::max(path::setting(me.properties, "start_delay"), 0.0));
        switch (type.motion)
        {
        case path::Motion::Physics: {
            if (const auto why = path_model_problem(path::value(me.properties, "model")); !why.empty())
                fail(label + " " + why);
            code += "        if ( IsValid( mover ) )\n            thread ResourcePath_Physics( mover, " + set("path_speed") + ", " +
                    set("rb_path_pull") + ", " + set("rb_path_bob") + ", " +
                    (path::enabled(me.properties, "rb_path_face") ? "true" : "false") + ", " + delay + " )\n";
            break;
        }
        case path::Motion::Train: {
            const auto &first = graph.nodes[std::size_t(me.first.front())];
            code += "        entity node = " + find(named(first.properties, "The first track node of " + label)) +
                    "\n        ResourceTrain data\n        data.speed = " + set("path_speed") + "\n        data.accel = " +
                    set("rb_path_accel") + "\n        data.delay = " + delay + "\n        data.roll = " + set("rb_path_roll") +
                    "\n        data.rollMax = " + set("rb_path_roll_max") + "\n        data.rollAhead = " +
                    set("rb_path_roll_ahead") + "\n";
            // Cars front to back. Several cars behind the same one would stand in each other.
            for (std::size_t at = i; type.children == "cars";)
            {
                const auto &front = graph.followers[at];
                if (front.children.size() > 1)
                    fail(label + ": " + std::to_string(front.children.size()) +
                         " cars are linked to the same car. Link each car to the one in front of it");
                if (front.children.empty())
                    break;
                at = std::size_t(graph.follower(front.children.front()));
                const auto &car = graph.followers[at];
                code += "        data.cars.append( " + named(car.properties, "Car " + std::to_string(car.id) + " of " + label) +
                        " )\n        data.spacing.append( " +
                        number(std::max(path::setting(car.properties, "rb_path_spacing"), 0.0)) + " )\n";
            }
            code += "        if ( IsValid( mover ) && IsValid( node ) )\n            thread ResourcePath_Train( mover, node, data )\n";
            break;
        }
        case path::Motion::Air: {
            std::set<int> seen;
            int at = me.first.front(), last = at;
            bool speeds = false;
            while (at >= 0 && seen.insert(at).second)
            {
                const auto &node = graph.nodes[std::size_t(at)];
                speeds |= path::number(node.properties, "speed").value_or(0) > 0;
                last = at;
                at = node.next.empty() ? -1 : node.next.front();
            }
            const auto &first = graph.nodes[std::size_t(me.first.front())];
            code += "        entity first = " + find(named(first.properties, "The first path node of " + label)) +
                    "\n        entity last = " +
                    find(named(graph.nodes[std::size_t(last)].properties, "The last path node of " + label)) +
                    "\n        if ( IsValid( mover ) && IsValid( first ) && IsValid( last ) )\n            thread ResourcePath_Air( "
                    "mover, first, last, " + (at >= 0 ? "true" : "false") + ", " + (speeds ? "true" : "false") + ", " + delay +
                    " )\n";
            break;
        }
        default: continue;
        }
        used.insert(type.motion);
        calls += "    {\n" + code + "    }\n";
    }
    std::string attach; // before anything starts to move, so what is carried keeps its place
    for (const int index : attached)
    {
        const auto &type = catalog.followers[std::size_t(index)];
        const bool by_parent = type.children == "parents";
        std::vector<std::string> classes = type.child_classes;
        if (!by_parent)
        {
            classes.clear();
            for (const auto &node : catalog.nodes)
                if (std::find(classes.begin(), classes.end(), node.classname) == classes.end())
                    classes.push_back(node.classname);
        }
        std::string list;
        for (const auto &name : classes)
            list += (list.empty() ? " " : ", ") + squirrel_string(name);
        for (const auto &name : type.classes)
            attach += "    ResourcePath_Attach( " + squirrel_string(name) + ", " + squirrel_string(type.editorclass) + ", " +
                      (by_parent ? "true" : "false") + ", [" + list + " ] )\n";
    }
    calls = attach + calls;
    if (calls.empty())
        return;
    std::string code;
    if (!used.empty())
        code += path_find_runtime;
    if (!attached.empty())
        code += path_attach_runtime;
    if (used.contains(path::Motion::Physics))
        code += "\nconst float RESOURCE_PATH_THINK = " + number(catalog.limits.physics_think) + "\n" +
                std::string(path_nodes_runtime) + path_physics_runtime;
    if (used.contains(path::Motion::Train))
        code += path_train_runtime;
    if (used.contains(path::Motion::Air))
        code += path_air_runtime;
    code += "\nvoid function ResourcePath_Start()\n{\n" + calls + "}\n";
    shipped_code["SERVER"] += code;
    shipped_start["SERVER"] += "    AddCallback_EntitiesDidLoad( ResourcePath_Start )\n";
}
