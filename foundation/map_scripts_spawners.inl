// Map script code that lets any server script of the map trigger the NPC spawners placed in it: all at once or one after
// the other with a random delay. Included by map_scripts.inl before map_scripts_npc.inl, which emits it.
// Squirrel takes global declarations only before the first function, so they are a part of their own.
constexpr const char *spawner_globals = R"SQ(global function ResourceSpawners_GetAll
global function ResourceSpawners_GetByName
global function ResourceSpawners_GetByKey
global function ResourceSpawners_GetLinked
global function ResourceSpawners_GetKey
global function ResourceSpawners_AddKind
global function ResourceSpawners_Precache
global function ResourceSpawners_NewRun
global function ResourceSpawners_Start
global function ResourceSpawners_Cancel
global function ResourceSpawners_Spawn
global function ResourceSpawners_SpawnRandomDelay

// 1 group of spawners and how they are triggered. Start it as often as wanted, 1 wave after the other.
global struct ResourceSpawnRun
{
    string label                                            // its name in the console
    array<entity> spawners
    float delayMin = 0.0                                    // seconds between 2 spawners; 0 and 0 is all at once
    float delayMax = 0.0
    bool shuffle = false                                    // a new random order at every start
    bool keepBlocked = false                                // keep an NPC that stands in a wall
    void functionref( entity, entity ) onSpawned = null     // the NPC, its spawner
    void functionref( entity ) onDied = null                // the NPC; test it with IsValid
    void functionref( entity, string ) onFailed = null      // the spawner, the cause; test it with IsValid
    void functionref() onFinished = null                    // every spawner had its turn, or the run was cancelled
    void functionref() onAllDead = null                     // finished, and none of its NPCs lives

    // Kept up to date by the run; only read these.
    array<entity> alive
    array<float> times                                      // when each NPC of this start came
    int spawned
    int failed
    int died
    int pending
    bool running
    bool cancelled
    bool cleared
    int serial
    table<entity, string> names
}
)SQ";
constexpr const char *spawner_runtime = R"SQ(
// A brush above or around a placed spawner, as heights from the spawner.
struct ResourceSpawnSolid
{
    vector origin
    float low
    float high
}

// What can be triggered besides the game's own spawners: class name of a placed point, and the function that spawns from it.
struct
{
    table<string, entity functionref( entity )> kinds
    array<ResourceSpawnSolid> solids
} resourceSpawners

void function ResourceSpawners_AddKind( string classname, entity functionref( entity ) spawnFunc )
{
    resourceSpawners.kinds[ classname ] <- spawnFunc
}

// The value of a key as it was set in ReBuild; empty when it is not set.
string function ResourceSpawners_GetKey( entity spawner, string key )
{
    if ( !IsValid( spawner ) )
        return ""
    if ( IsSpawner( spawner ) )
    {
        table keys = spawner.GetSpawnEntityKeyValues()
        return key in keys ? string( keys[ key ] ) : ""
    }
    return spawner.HasKey( key ) ? spawner.GetValueForKey( key ) : ""
}

float function ResourceSpawners_GetNumber( entity spawner, string key, float missing )
{
    string value = ResourceSpawners_GetKey( spawner, key )
    return value == "" ? missing : float( value )
}

// Every spawner in the map, in the order the map has them; placed points such as the MRVN one come after them.
array<entity> function ResourceSpawners_GetAll()
{
    array<string> classes = ResourceSpawners_MapClasses()
    foreach ( string settings in GetAllNPCSettings() )
    {
        var base = Dev_GetAISettingByKeyField_Global( settings, "BaseClass" )
        if ( base == null )
            continue
        string baseClass = expect string( base )
        if ( !classes.contains( baseClass ) )
            classes.append( baseClass )
    }

    array<entity> found
    foreach ( string classname in classes )
    {
        array<entity> spawners = GetSpawnerArrayByClassName( classname )
        found.extend( spawners )
    }
    found.sort( int function( entity a, entity b )
    {
        return a.GetEntIndex() - b.GetEntIndex()
    } )
    // Placed points come last: they exist only on the server and have no entity index.
    foreach ( string classname, spawnFunc in resourceSpawners.kinds )
        found.extend( GetEntArrayByClass_Expensive( classname ) )
    return found
}

// By the name in the Properties panel: the script name, or the target name.
array<entity> function ResourceSpawners_GetByName( string name )
{
    array<entity> found
    foreach ( entity spawner in ResourceSpawners_GetAll() )
    {
        if ( spawner.GetScriptName() == name || ResourceSpawners_GetKey( spawner, "targetname" ) == name )
            found.append( spawner )
    }
    if ( found.len() == 0 )
        printt( "ReBuild spawners: no spawner is named", name )
    return found
}

// By any key, for example script_group, squadname or a key of your own.
array<entity> function ResourceSpawners_GetByKey( string key, string value )
{
    array<entity> found
    foreach ( entity spawner in ResourceSpawners_GetAll() )
    {
        if ( ResourceSpawners_GetKey( spawner, key ) == value )
            found.append( spawner )
    }
    if ( found.len() == 0 )
        printt( "ReBuild spawners: no spawner has", key, "set to", value )
    return found
}

// The spawners that an entity, for example a trigger, is linked to.
array<entity> function ResourceSpawners_GetLinked( entity from )
{
    array<entity> found
    foreach ( entity ent in from.GetLinkEntArray() )
    {
        if ( IsSpawner( ent ) || ent.GetClassName() in resourceSpawners.kinds )
            found.append( ent )
    }
    if ( found.len() == 0 )
        printt( "ReBuild spawners: no spawner is linked to", from )
    return found
}

string function ResourceSpawners_Describe( entity spawner )
{
    if ( !IsValid( spawner ) )
        return "a deleted spawner"
    string name = spawner.GetScriptName()
    if ( name == "" )
        name = ResourceSpawners_GetKey( spawner, "targetname" )
    if ( name == "" )
        name = "unnamed"
    string kind = IsSpawner( spawner ) ? spawner.GetSpawnEntityClassName() : spawner.GetClassName()
    string settings = ResourceSpawners_GetKey( spawner, "leveled_aisettings" )
    string place = IsSpawner( spawner ) ? ResourceSpawners_GetKey( spawner, "origin" ) : string( spawner.GetOrigin() )
    if ( settings != "" )
        kind += " " + settings
    return name + " (" + kind + " at " + place + ")"
}

ResourceSpawnRun function ResourceSpawners_NewRun( array<entity> spawners, float delayMin = 0.0, float delayMax = 0.0 )
{
    ResourceSpawnRun run
    run.spawners = clone spawners
    run.delayMin = delayMin
    run.delayMax = delayMax
    ResourceSpawners_KeepNames( run )
    return run
}

// Kept from the start, so a spawner that is deleted later can still be named.
void function ResourceSpawners_KeepNames( ResourceSpawnRun run )
{
    foreach ( entity spawner in run.spawners )
    {
        if ( IsValid( spawner ) )
            run.names[ spawner ] <- ResourceSpawners_Describe( spawner )
    }
}

// All at once. Returns the NPCs.
array<entity> function ResourceSpawners_Spawn( array<entity> spawners )
{
    ResourceSpawnRun run = ResourceSpawners_NewRun( spawners )
    ResourceSpawners_Start( run )
    return clone run.alive
}

// 1 after the other, with a random time between them.
ResourceSpawnRun function ResourceSpawners_SpawnRandomDelay( array<entity> spawners, float delayMin, float delayMax )
{
    ResourceSpawnRun run = ResourceSpawners_NewRun( spawners, delayMin, delayMax )
    ResourceSpawners_Start( run )
    return run
}

// False when the run is still busy with its last start.
bool function ResourceSpawners_Start( ResourceSpawnRun run )
{
    if ( run.running )
    {
        printt( "ReBuild spawners:", run.label, "is still running, so it was not started again" )
        return false
    }
    run.serial++
    run.running = true
    run.cancelled = false
    run.cleared = false
    run.times = []
    run.spawned = 0
    run.failed = 0
    run.died = 0
    run.pending = run.spawners.len()
    run.delayMin = max( run.delayMin, 0.0 )
    if ( run.delayMax < run.delayMin )
        run.delayMax = run.delayMin
    ResourceSpawners_KeepNames( run )

    array<entity> order = clone run.spawners
    if ( run.shuffle )
        order.randomize()
    printt( "ReBuild spawners:", run.label, "start", run.serial, "spawners", order.len(), "delay", run.delayMin, "to", run.delayMax, "shuffle", run.shuffle )
    if ( order.len() == 0 )
        ResourceSpawners_Finish( run )
    else
        thread ResourceSpawners_Work( run, order, run.serial )
    return true
}

// Stops what has not spawned yet. The NPCs that are there stay.
void function ResourceSpawners_Cancel( ResourceSpawnRun run )
{
    if ( !run.running )
        return
    run.serial++
    run.cancelled = true
    ResourceSpawners_Finish( run )
}

)SQ"
                                            R"SQ(// A changed serial means the run was cancelled, or started again after that, while this waited.
void function ResourceSpawners_Work( ResourceSpawnRun run, array<entity> order, int serial )
{
    // The delay lies between 2 NPCs, so after a spawner that failed at once the next one has its turn without another.
    bool waits = false
    foreach ( entity spawner in order )
    {
        float delay = 0.0
        if ( waits && run.delayMax > 0.0 )
        {
            delay = RandomFloatRange( run.delayMin, run.delayMax )
            wait delay
        }
        if ( run.serial != serial )
            return
        // A thread each, so a script error at 1 spawner does not stop the others.
        int failed = run.failed
        thread ResourceSpawners_Turn( run, spawner, serial, delay )
        waits = run.failed == failed
    }
}

// 1 spawner's part. Its own repeat keys and delay work as they do for the game's trigger_spawn.
void function ResourceSpawners_Turn( ResourceSpawnRun run, entity spawner, int serial, float delay )
{
    int count = int( max( 1.0, ResourceSpawners_GetNumber( spawner, "repeat_count", 1.0 ) ) )
    float repeatMin = ResourceSpawners_GetNumber( spawner, "repeat_delay_min", 0.0 )
    float repeatMax = max( repeatMin, ResourceSpawners_GetNumber( spawner, "repeat_delay_max", 0.0 ) )
    float repeatMult = ResourceSpawners_GetNumber( spawner, "repeat_delay_mult", 1.0 )
    bool deathWait = ResourceSpawners_GetKey( spawner, "repeat_death_wait" ) != "0"
    string pauseFlag = ResourceSpawners_GetKey( spawner, "repeat_pause_flag" )
    float ownDelay = ResourceSpawners_GetNumber( spawner, "script_delay", 0.0 )
    if ( ownDelay > 0.0 )
        wait ownDelay

    while ( run.serial == serial )
    {
        if ( pauseFlag != "" && FlagExists( pauseFlag ) )
        {
            FlagWaitClear( pauseFlag )
            if ( run.serial != serial )
                return
        }
        entity npc = ResourceSpawners_SpawnOne( run, spawner, delay + ownDelay )
        count--
        if ( count <= 0 || !IsValid( npc ) )
            break
        if ( deathWait )
            WaitSignal( npc, "OnDeath", "OnDestroy" )
        float pause = repeatMax > 0.0 ? RandomFloatRange( repeatMin, repeatMax ) : 0.0
        wait pause
        repeatMin *= repeatMult
        repeatMax *= repeatMult
    }

    if ( run.serial != serial )
        return
    run.pending--
    if ( run.pending <= 0 )
        ResourceSpawners_Finish( run )
}

// Why a spawner cannot work; empty when it can.
string function ResourceSpawners_Missing( entity spawner )
{
    if ( !IsValid( spawner ) )
        return "it was deleted"
    if ( !IsSpawner( spawner ) && !( spawner.GetClassName() in resourceSpawners.kinds ) )
        return "it is not a spawner"
    string settings = ResourceSpawners_GetKey( spawner, "leveled_aisettings" )
    if ( settings != "" )
        return ResourceSpawners_HasSettings( settings ) ? "" : "this game has no AI settings named " + settings
    if ( !IsSpawner( spawner ) )
        return ""
    // Without the key the game takes the settings with the name of the class, and not every class has those.
    string kind = spawner.GetSpawnEntityClassName()
    if ( kind.find( "npc_" ) == 0 && !ResourceSpawners_HasSettings( kind ) )
        return "this game has no AI settings named " + kind + ", so the spawner needs leveled_aisettings"
    return ""
}

// Asks the game itself: GetAllNPCSettings is a short list for the developer menu, not every settings file.
bool function ResourceSpawners_HasSettings( string settings )
{
    try
    {
        return Dev_GetAISettingByKeyField_Global( settings, "BaseClass" ) != null
    }
    catch ( error )
    {
    }
    return false
}

// Makes the models of these AI settings ready. The game does that only while the map starts, and a spawner with a model
// that is not ready fails.
void function ResourceSpawners_Precache( string settings )
{
    if ( !ResourceSpawners_HasSettings( settings ) )
    {
        printt( "ReBuild spawners: no models made ready, this game has no AI settings named", settings )
        return
    }
    foreach ( string key in [ "DefaultModelName", "DefaultModelName_IMC", "DefaultModelName_MIL" ] )
    {
        try
        {
            if ( Dev_GetAISettingByKeyField_Global( settings, key ) == null )
                continue
            asset model = Dev_GetAISettingAssetByKeyField_Global( settings, key )
            if ( model == $"" || ModelIsPrecached( model ) )
                continue
            PrecacheModel( model )
            printt( "ReBuild spawners: made ready", model, "for", settings )
        }
        catch ( error )
        {
            printt( "ReBuild spawners: FAILED to make the", key, "of", settings, "ready because", error )
        }
    }
}

entity function ResourceSpawners_Make( entity spawner )
{
    if ( !IsSpawner( spawner ) )
    {
        entity functionref( entity ) spawnFunc = resourceSpawners.kinds[ spawner.GetClassName() ]
        return spawnFunc( spawner )
    }
    entity npc = spawner.SpawnEntity()
    if ( !IsValid( npc ) )
        return null
    try
    {
        DispatchSpawn( npc )
    }
    catch ( error )
    {
        // Without this the half-made NPC stays in the level.
        if ( IsValid( npc ) )
            npc.Destroy()
        throw error
    }
    return npc
}

// Inside the world or a fixed prop. The lower part of the body is left out, because it reaches into a slope or a step
// also where an NPC can stand. The spawn flag of the game that allows it is obeyed.
bool function ResourceSpawners_IsBlocked( entity npc, entity spawner )
{
    if ( !npc.IsNPC() || ( int( ResourceSpawners_GetNumber( spawner, "spawnflags", 0.0 ) ) & SF_NPC_ALLOW_SPAWN_SOLID ) != 0 )
        return false
    vector low = npc.GetBoundingMins()
    vector high = npc.GetBoundingMaxs()
    float lift = min( high.x, ( high.z - low.z ) * 0.5 )
    vector origin = npc.GetOrigin()
    TraceResults hit = TraceHull( origin, origin + <0, 0, 1>, <low.x, low.y, low.z + lift>, high, npc, TRACE_MASK_NPCWORLDSTATIC, TRACE_COLLISION_GROUP_NONE )
    return hit.startSolid || ResourceSpawners_IsInsideBrush( origin, ( low.z + lift + high.z ) * 0.5 )
}

// Inside a brush of the map. A trace cannot tell: the game keeps brushes as surfaces that stop it from both sides, and a
// body that touches none of them counts as free. So the map compiler says where brushes are above and around each placed
// spawner. A spawner that a script has moved away has no such data.
bool function ResourceSpawners_IsInsideBrush( vector origin, float middle )
{
    foreach ( ResourceSpawnSolid solid in resourceSpawners.solids )
    {
        float height = origin.z + middle - solid.origin.z
        if ( Distance2D( origin, solid.origin ) < 1.0 && height > solid.low && height < solid.high )
            return true
    }
    return false
}

void function ResourceSpawners_AddSolid( vector origin, float low, float high )
{
    ResourceSpawnSolid solid
    solid.origin = origin
    solid.low = low
    solid.high = high
    resourceSpawners.solids.append( solid )
}

entity function ResourceSpawners_SpawnOne( ResourceSpawnRun run, entity spawner, float delay )
{
    string who = spawner in run.names ? run.names[ spawner ] : ResourceSpawners_Describe( spawner )
    string why = ResourceSpawners_Missing( spawner )
    entity npc = null
    if ( why == "" )
    {
        try
        {
            npc = ResourceSpawners_Make( spawner )
        }
        catch ( error )
        {
            why = "script error: " + error
        }
        if ( why == "" && !IsValid( npc ) )
            why = "the game could not create it"
    }
    if ( why == "" && !run.keepBlocked && ResourceSpawners_IsBlocked( npc, spawner ) )
    {
        why = "its place is inside a wall or a prop"
        npc.Destroy()
    }
    if ( why != "" )
    {
        run.failed++
        printt( "ReBuild spawners:", run.label, "FAILED", who, "because", why )
        void functionref( entity, string ) onFailed = run.onFailed
        if ( onFailed != null )
            thread onFailed( spawner, why )
        return null
    }

    if ( npc.IsNPC() && ResourceSpawners_GetKey( spawner, "rb_npc_ai_off" ) == "1" )
        ResourceNpc_TurnOff( npc, "" )
    run.spawned++
    run.times.append( Time() )
    run.alive.append( npc )
    printt( "ReBuild spawners:", run.label, "spawned", run.spawned, who, npc, "at", npc.GetOrigin(), "after", delay, "s, time", Time() )
    thread ResourceSpawners_Watch( run, npc )
    void functionref( entity, entity ) onSpawned = run.onSpawned
    if ( onSpawned != null )
        thread onSpawned( npc, spawner )
    return npc
}

void function ResourceSpawners_Watch( ResourceSpawnRun run, entity npc )
{
    if ( !npc.IsNPC() || IsAlive( npc ) )
        WaitSignal( npc, "OnDeath", "OnDestroy" )
    run.alive.fastremovebyvalue( npc )
    run.died++
    printt( "ReBuild spawners:", run.label, "lost 1 NPC, alive", run.alive.len(), "still to spawn", run.pending )
    void functionref( entity ) onDied = run.onDied
    if ( onDied != null )
        thread onDied( npc )
    ResourceSpawners_CheckAllDead( run )
}

void function ResourceSpawners_Finish( ResourceSpawnRun run )
{
    run.running = false
    printt( "ReBuild spawners:", run.label, run.cancelled ? "cancelled" : "finished", "spawned", run.spawned, "failed", run.failed, "not spawned", run.pending, "alive", run.alive.len() )
    run.pending = 0
    void functionref() onFinished = run.onFinished
    if ( onFinished != null )
        thread onFinished()
    ResourceSpawners_CheckAllDead( run )
}

void function ResourceSpawners_CheckAllDead( ResourceSpawnRun run )
{
    if ( run.running || run.cleared || run.alive.len() > 0 )
        return
    run.cleared = true
    thread ResourceSpawners_AllDead( run )
}

// A frame later, so a script that starts the next wave from here cannot loop within 1 frame.
void function ResourceSpawners_AllDead( ResourceSpawnRun run )
{
    WaitFrame()
    printt( "ReBuild spawners:", run.label, "all dead" )
    void functionref() onAllDead = run.onAllDead
    if ( onAllDead != null )
        thread onAllDead()
}

)SQ";
// The points the game's own scripts spawn from: class, and that script's function. Others come from ResourceSpawners_AddKind.
constexpr std::pair<std::string_view, std::string_view> spawner_kinds[] = {{"info_spawnpoint_marvin", "SpawnAmbientMarvin"}};
bool spawner_kind(const Entity &e)
{
    return std::any_of(std::begin(spawner_kinds), std::end(spawner_kinds),
                       [cls = e.property("classname")](const auto &kind) { return kind.first == cls; });
}
// A spawner of the map: the editor's own class, or an NPC turned into one with the game's key.
bool map_spawner(const Entity &e)
{
    return entity_output::authored_spawner(e) || (npc_actor_class(e.property("classname")) && e.property("spawner") == "1");
}
bool spawner_scripts_needed(const Document &document)
{
    return std::any_of(document.entities.begin(), document.entities.end(), map_spawner) ||
           std::any_of(document.entities.begin(), document.entities.end(), spawner_kind) ||
           std::any_of(document.scripts.begin(), document.scripts.end(),
                       [](const auto &s) { return has_server(s.realm); });
}
// The AI settings the map's spawners use: the key, else the class name, as the game chooses them.
std::set<std::string> spawner_settings(const Document &document)
{
    std::set<std::string> out;
    for (const auto &e : document.entities)
        if (map_spawner(e))
        {
            auto settings = e.property("leveled_aisettings");
            if (settings.empty())
                settings = e.property(entity_output::authored_spawner(e) ? "spawnclass" : "classname");
            if (!settings.empty())
                out.insert(settings);
        }
    return out;
}
// Where solid brushes lie on the vertical line through each spawner, as heights from its origin. The brushes of the world
// and of its groups count, as far as they stop NPCs; those below the spawner are left out.
std::string spawner_solids(const Document &document)
{
    struct Plane
    {
        Vec3 normal;
        double distance{};
    };
    std::vector<std::vector<Plane>> solids;
    std::string code;
    for (const auto &e : document.entities)
    {
        if (!map_spawner(e) && !spawner_kind(e))
            continue;
        if (solids.empty())
            for (const auto &world : document.entities)
                if (const auto cls = world.property("classname"); cls == "worldspawn" || cls == "func_group")
                    for (const auto &brush : world.brushes)
                    {
                        std::vector<FacePolygon> faces;
                        std::string broken; // the compiler leaves such a brush out and reports it
                        if (!polygons(brush, faces, broken) || faces.empty())
                            continue;
                        // A volume is a clip only when every face names the same one, as the compiler has it.
                        const auto *tool = tool_contents(brush.faces[faces.front().face_index].material);
                        if (tool && !(tool->contents & (contents_solid | contents_monster_clip)) &&
                            std::all_of(faces.begin(), faces.end(), [&](const FacePolygon &face) {
                                return tool_contents(brush.faces[face.face_index].material) == tool;
                            }))
                            continue;
                        auto &planes = solids.emplace_back();
                        for (const auto &face : faces)
                        {
                            const auto &at = brush.faces[face.face_index].points;
                            const auto normal = normalized(cross(at[2] - at[0], at[1] - at[0]));
                            planes.push_back({normal, dot(normal, at[0])});
                        }
                    }
        const auto origin = e.origin();
        for (const auto &planes : solids)
        {
            double low = -std::numeric_limits<double>::infinity(), high = -low;
            for (const auto &plane : planes)
            {
                const double room = plane.distance - dot(plane.normal, origin);
                if (std::abs(plane.normal.z) < 1e-9)
                {
                    if (room <= 0)
                        high = low;
                }
                else if (plane.normal.z > 0)
                    high = std::min(high, room / plane.normal.z);
                else
                    low = std::max(low, room / plane.normal.z);
            }
            if (high <= low || high <= 0)
                continue;
            char line[256];
            std::snprintf(line, sizeof(line), "    ResourceSpawners_AddSolid( <%.3f, %.3f, %.3f>, %.3f, %.3f )\n", origin.x, origin.y,
                          origin.z, low + 0.0, high + 0.0); // + 0.0: never "-0.000"
            code += line;
        }
    }
    return code;
}
// The classes the map's spawners make, so a class without AI settings in this game is found as well.
std::string spawner_classes(const Document &document)
{
    std::set<std::string> classes;
    for (const auto &e : document.entities)
        if (map_spawner(e))
            if (const auto cls = e.property(entity_output::authored_spawner(e) ? "spawnclass" : "classname"); !cls.empty())
                classes.insert(cls);
    std::string code = "array<string> function ResourceSpawners_MapClasses()\n{\n    array<string> classes\n";
    for (const auto &cls : classes)
        code += "    classes.append( " + squirrel_string(cls) + " )\n";
    return code + "    return classes\n}\n";
}
