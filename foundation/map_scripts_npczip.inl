// Map script code that lets NPCs ride ziplines. Included by map_scripts.inl before compile(), in its namespace, after
// map_scripts_npcnav.inl.
// The game's AI has no zipline move, so the server script does it: when a cable gets an NPC to its goal in a shorter way
// than its NavMesh does, the NPC walks to the cable, rides it with the stock zipline animations and walks on. Any NPC
// whose model has those animations does it, on every zipline of the map and on those players place.
constexpr std::string_view npc_zip_runtime = R"SQ(
struct ResourceZipSet
{
    array<string> mount
    array<string> slide
    array<string> land
    bool vertical = false
}

// The settled cable and settings of a zipline of the map.
struct ResourceZipCable
{
    array<vector> points
    float speed = 1.0
    float detach = 0.0
}

// How 1 model hangs on a cable.
struct ResourceZipBody
{
    string mount = ""
    string slide = ""
    array<string> land
    vector hand
}

// Where an NPC gets on or off near 1 end of a cable.
struct ResourceZipStop
{
    bool found = false
    vector ground
    float along = 0.0
}

struct ResourceZipLine
{
    entity start
    entity end
    vector startAt
    vector endAt
    array<vector> points
    float length = 0.0
    float speed = 0.0
    float detach = 0.0
    table< string, array<ResourceZipStop> > stops
    int riders = 0
    int from = 0
    float freeAt = 0.0
}

struct ResourceZipRide
{
    ResourceZipLine& line
    int from = 0
    ResourceZipStop& enter
    ResourceZipStop& leave
    float length = 0.0
}

struct ResourceZipEdge
{
    int before = -1
    int ride = -1
    float cost = 0.0
    float bound = 0.0
    bool measured = false
}

struct ResourceZipPlan
{
    vector goal
    int lines = 0
    array<string> used
    bool riding = false
}

struct
{
    array<ResourceZipSet> sets
    array<ResourceZipCable> cables
    array<ResourceZipLine> lines
    table<string, ResourceZipBody> bodies
    table<entity, ResourceZipPlan> plans
    int found = 0
} resourceZip

const float RESOURCE_ZIP_SPEED = 400.0 // what the game moves a rider at when the zipline's speed scale is 1
const float RESOURCE_ZIP_NEVER = 1000000000.0

void function ResourceZip_Set( array<string> mount, array<string> slide, array<string> land, bool vertical )
{
    ResourceZipSet set
    set.mount = mount
    set.slide = slide
    set.land = land
    set.vertical = vertical
    resourceZip.sets.append( set )
}

void function ResourceZip_Cable( array<vector> points, float speed, float detach )
{
    ResourceZipCable cable
    cable.points = points
    cable.speed = speed
    cable.detach = detach
    resourceZip.cables.append( cable )
}

// The cables that exist now. Players and scripts add, move and remove some while the game runs.
void function ResourceZip_FindLines()
{
    for ( int i = resourceZip.lines.len() - 1; i >= 0; i-- )
    {
        ResourceZipLine line = resourceZip.lines[ i ]
        if ( IsValid( line.start ) && IsValid( line.end ) && line.start.GetOrigin() == line.startAt && line.end.GetOrigin() == line.endAt )
            continue
        resourceZip.lines.remove( i )
        resourceZip.found++
    }
    array<entity> starts = GetEntArrayByClass_Expensive( "zipline" )
    foreach ( entity start in starts )
    {
        bool known = false
        foreach ( ResourceZipLine line in resourceZip.lines )
        {
            if ( line.start == start )
                known = true
        }
        if ( known )
            continue
        foreach ( entity end in start.GetLinkEntArray() )
        {
            if ( end.GetClassName() != "zipline_end" )
                continue
            ResourceZipLine line
            line.start = start
            line.end = end
            line.startAt = start.GetOrigin()
            line.endAt = end.GetOrigin()
            line.points = [ line.startAt, line.endAt ]
            line.speed = RESOURCE_ZIP_SPEED
            foreach ( ResourceZipCable cable in resourceZip.cables )
            {
                if ( Distance( cable.points[ 0 ], line.startAt ) > 1.0 || Distance( cable.points[ cable.points.len() - 1 ], line.endAt ) > 1.0 )
                    continue
                line.points = cable.points
                line.speed = RESOURCE_ZIP_SPEED * cable.speed
                line.detach = cable.detach
                break
            }
            for ( int i = 1; i < line.points.len(); i++ )
                line.length += Distance( line.points[ i - 1 ], line.points[ i ] )
            if ( line.length <= 0.0 )
                continue
            resourceZip.lines.append( line )
            resourceZip.found++
            break
        }
    }
}

vector function ResourceZip_PointAt( ResourceZipLine line, float along )
{
    for ( int i = 1; i < line.points.len(); i++ )
    {
        float part = Distance( line.points[ i - 1 ], line.points[ i ] )
        if ( along <= part && part > 0.0 )
            return line.points[ i - 1 ] + ( line.points[ i ] - line.points[ i - 1 ] ) * ( along / part )
        along -= part
    }
    return line.points[ line.points.len() - 1 ]
}

// The way a rider faces: along the cable, level.
vector function ResourceZip_Facing( ResourceZipLine line, int from )
{
    vector way = line.points[ line.points.len() - 1 ] - line.points[ 0 ]
    if ( from == 1 )
        way = way * -1.0
    way = < way.x, way.y, 0 >
    if ( Length( way ) < 1.0 )
        return < 0, 0, 0 >
    return VectorToAngles( way )
}

// Where the origin of a rider is while the hand holds this point of the cable.
vector function ResourceZip_Hang( vector point, vector hand, vector facing )
{
    return point - AnglesToForward( facing ) * hand.x + AnglesToRight( facing ) * hand.y - < 0, 0, hand.z >
}

string function ResourceZip_Pick( entity who, array<string> names )
{
    foreach ( string name in names )
    {
        if ( who.Anim_HasSequence( name ) )
            return name
    }
    return ""
}

// `slide` is empty when the model has no zipline animations. The first question about a model measures where its hand is.
ResourceZipBody function ResourceZip_Body( entity npc, bool vertical )
{
    asset model = npc.GetModelName()
    string key = string( model ) + ( vertical ? " vertical" : "" )
    if ( key in resourceZip.bodies )
        return resourceZip.bodies[ key ]
    ResourceZipBody body
    array<bool> order = [ false ]
    if ( vertical )
        order = [ true, false ]
    foreach ( bool wanted in order )
    {
        foreach ( ResourceZipSet set in resourceZip.sets )
        {
            if ( set.vertical != wanted || body.slide != "" )
                continue
            string mount = ResourceZip_Pick( npc, set.mount )
            string slide = ResourceZip_Pick( npc, set.slide )
            if ( mount == "" || slide == "" )
                continue
            body.mount = mount
            body.slide = slide
            foreach ( string name in set.land )
            {
                if ( npc.Anim_HasSequence( name ) )
                    body.land.append( name )
            }
        }
    }
    if ( body.slide != "" )
    {
        body.hand = < 0, 0, npc.GetBoundingMaxs().z >
        entity probe = CreatePropDynamic( model, npc.GetOrigin(), < 0, 0, 0 > )
        probe.Hide()
        probe.Anim_Play( body.slide )
        wait 0.1 // the first frames still blend in from the model's own pose
        if ( IsValid( probe ) )
        {
            bool measured = false
            foreach ( string name in [ "L_HAND", "R_HAND" ] )
            {
                int hand = probe.LookupAttachment( name )
                if ( hand <= 0 )
                    continue
                vector at = probe.GetAttachmentOrigin( hand ) - probe.GetOrigin()
                if ( !measured || at.z > body.hand.z )
                    body.hand = at
                measured = true
            }
            probe.Destroy()
        }
    }
    resourceZip.bodies[ key ] <- body
    return body
}

bool function ResourceZip_Clear( vector start, vector end, vector mins, vector maxs )
{
    TraceResults hit = TraceHull( start, end, mins, maxs, null, TRACE_MASK_NPCSOLID_BRUSHONLY, TRACE_COLLISION_GROUP_NONE )
    return !hit.startSolid && hit.fraction >= 1.0
}

// The place nearest each end of the cable where this NPC reaches it from the NavMesh, and nothing on the cable between.
array<ResourceZipStop> function ResourceZip_Stops( ResourceZipLine line, entity npc, ResourceZipBody body )
{
    string key = string( npc.GetModelName() )
    if ( key in line.stops )
        return line.stops[ key ]
    vector maxs = npc.GetBoundingMaxs()
    float width = maxs.x * 2.0
    // The part of the body above what its feet step over.
    vector mins = < -maxs.x, -maxs.x, RESOURCE_ZIP_STEP >
    vector facing = ResourceZip_Facing( line, 0 )
    // As far as the game lets a rider get off, and never less than an arm's length.
    float grab = max( line.detach, body.hand.z )
    array<ResourceZipStop> stops
    for ( int side = 0; side < 2; side++ )
    {
        ResourceZipStop stop
        for ( float away = 0.0; away <= line.length * 0.5 && !stop.found; away += width )
        {
            float along = side == 0 ? away : line.length - away
            vector feet = ResourceZip_Hang( ResourceZip_PointAt( line, along ), body.hand, facing )
            vector ornull near = NavMesh_ClampPointForAIWithExtents( feet, npc, < grab, grab, body.hand.z > )
            if ( near == null )
                continue
            vector ground = expect vector( near )
            if ( ground.z > feet.z + RESOURCE_ZIP_STEP || Distance2D( ground, feet ) > grab )
                continue
            vector over = < ground.x, ground.y, max( feet.z, ground.z ) >
            if ( !ResourceZip_Clear( over, ground, mins, maxs ) || !ResourceZip_Clear( feet, over, mins, maxs ) )
                continue
            stop.found = true
            stop.ground = ground
            stop.along = along
        }
        stops.append( stop )
    }
    if ( stops[ 0 ].found && stops[ 1 ].found )
    {
        array<vector> way = ResourceZip_Way( line, stops[ 0 ].along, stops[ 1 ].along )
        for ( int i = 1; i < way.len(); i++ )
        {
            if ( !ResourceZip_Clear( ResourceZip_Hang( way[ i - 1 ], body.hand, facing ), ResourceZip_Hang( way[ i ], body.hand, facing ), mins, maxs ) )
                stops[ 0 ].found = false
        }
    }
    line.stops[ key ] <- stops
    return stops
}

// The points of the cable from 1 place on it to another, both included.
array<vector> function ResourceZip_Way( ResourceZipLine line, float start, float end )
{
    array<vector> way
    float low = min( start, end )
    float high = max( start, end )
    float along = 0.0
    way.append( ResourceZip_PointAt( line, low ) )
    for ( int i = 1; i < line.points.len() - 1; i++ )
    {
        along += Distance( line.points[ i - 1 ], line.points[ i ] )
        if ( along > low && along < high )
            way.append( line.points[ i ] )
    }
    way.append( ResourceZip_PointAt( line, high ) )
    if ( start > end )
        way.reverse()
    return way
}

)SQ"
                                              R"SQ(// The way over the NavMesh. The engine returns the way to the closest place when there is none to the goal.
float function ResourceZip_Walk( entity npc, vector start, vector goal, bool fromNpc )
{
    NavMesh_FindMeshPath_Result path = NavMesh_FindMeshPath( start, ResourceZip_Hull( npc ), goal )
    if ( !path.navMeshOK || !path.startPolyOK || !path.goalPolyOK )
        return RESOURCE_ZIP_NEVER
    // Jumps connect places the path does not.
    if ( !path.pathFound && !( fromNpc && NavMesh_IsPosReachableForAI( npc, goal ) ) )
        return RESOURCE_ZIP_NEVER
    float length = 0.0
    vector last = start
    // The points are the centers of the polygons; the first and the last hold the start and the goal.
    for ( int i = 1; i < path.points.len() - 1; i++ )
    {
        length += Distance( last, path.points[ i ] )
        last = path.points[ i ]
    }
    return length + Distance( last, goal )
}

string function ResourceZip_RideName( ResourceZipRide ride )
{
    return string( ride.line.start.GetEntIndex() ) + " " + ride.from
}

// The first zipline of the shortest way to the goal, or an empty list when walking is the shortest. Every walk is measured only
// once a straight line says it may be part of the shortest way.
array<ResourceZipRide> function ResourceZip_Choose( entity npc, vector goal, array<string> used )
{
    npc.EndSignal( "OnDestroy" )
    npc.EndSignal( "OnDeath" )
    vector origin = npc.GetOrigin()
    float best = ResourceZip_Walk( npc, origin, goal, true )
    int bestFirst = -1
    array<ResourceZipRide> rides
    foreach ( ResourceZipLine line in clone resourceZip.lines )
    {
        if ( !IsValid( line.start ) || !IsValid( line.end ) || !line.start.Zipline_IsEnabled() )
            continue
        // Even in a straight line this cable is a detour.
        float there = min( Distance( origin, line.startAt ), Distance( origin, line.endAt ) )
        if ( there - line.detach - npc.GetBoundingMaxs().z * 2.0 > best )
            continue
        ResourceZipBody body = ResourceZip_Body( npc, line.start.Zipline_IsVertical() )
        if ( body.slide == "" || !IsValid( line.start ) )
            continue
        bool fresh = !( string( npc.GetModelName() ) in line.stops )
        array<ResourceZipStop> stops = ResourceZip_Stops( line, npc, body )
        if ( fresh )
            WaitFrame()
        if ( !stops[ 0 ].found || !stops[ 1 ].found || !IsValid( line.start ) )
            continue
        for ( int from = 0; from < 2; from++ )
        {
            ResourceZipRide ride
            ride.line = line
            ride.from = from
            ride.enter = stops[ from ]
            ride.leave = stops[ 1 - from ]
            ride.length = fabs( stops[ 1 ].along - stops[ 0 ].along )
            if ( !used.contains( ResourceZip_RideName( ride ) ) )
                rides.append( ride )
        }
    }
    array<float> costs
    array<int> firsts
    array<ResourceZipEdge> open
    foreach ( ResourceZipRide ride in rides )
    {
        costs.append( RESOURCE_ZIP_NEVER )
        firsts.append( -1 )
    }
    ResourceZip_Reach( rides, costs, open, -1, origin, 0.0, goal, best )
    while ( open.len() > 0 )
    {
        int at = 0
        for ( int i = 1; i < open.len(); i++ )
        {
            if ( open[ i ].bound < open[ at ].bound )
                at = i
        }
        ResourceZipEdge edge = open[ at ]
        open.remove( at )
        if ( edge.bound >= best )
            break
        if ( costs[ edge.ride ] < RESOURCE_ZIP_NEVER )
            continue
        ResourceZipRide ride = rides[ edge.ride ]
        if ( !edge.measured )
        {
            vector start = edge.before < 0 ? origin : rides[ edge.before ].leave.ground
            float walk = ResourceZip_Walk( npc, start, ride.enter.ground, edge.before < 0 )
            WaitFrame()
            if ( walk >= RESOURCE_ZIP_NEVER )
                continue
            edge.cost = edge.cost + walk + ride.length
            edge.bound = edge.cost + Distance( ride.leave.ground, goal )
            edge.measured = true
            open.append( edge )
            continue
        }
        costs[ edge.ride ] = edge.cost
        firsts[ edge.ride ] = edge.before < 0 ? edge.ride : firsts[ edge.before ]
        float rest = ResourceZip_Walk( npc, ride.leave.ground, goal, false )
        WaitFrame()
        if ( rest < RESOURCE_ZIP_NEVER && edge.cost + rest < best )
        {
            best = edge.cost + rest
            bestFirst = firsts[ edge.ride ]
        }
        ResourceZip_Reach( rides, costs, open, edge.ride, ride.leave.ground, edge.cost, goal, best )
    }
    array<ResourceZipRide> chosen
    if ( bestFirst >= 0 )
        chosen.append( rides[ bestFirst ] )
    return chosen
}

void function ResourceZip_Reach( array<ResourceZipRide> rides, array<float> costs, array<ResourceZipEdge> open, int before, vector start, float cost, vector goal, float best )
{
    for ( int i = 0; i < rides.len(); i++ )
    {
        if ( costs[ i ] < RESOURCE_ZIP_NEVER )
            continue
        ResourceZipEdge edge
        edge.before = before
        edge.ride = i
        edge.cost = cost
        edge.bound = cost + Distance( start, rides[ i ].enter.ground ) + rides[ i ].length + Distance( rides[ i ].leave.ground, goal )
        if ( edge.bound < best )
            open.append( edge )
    }
}

bool function ResourceZip_HasOrder( entity npc )
{
    return npc.GetAssaultPointOrigin() != < 0, 0, 0 >
}

// Where the NPC is on its way to: the place it was ordered to, else an enemy it cannot see, else whom it follows.
vector ornull function ResourceZip_Goal( entity npc )
{
    float width = npc.GetBoundingMaxs().x * 2.0
    if ( ResourceZip_HasOrder( npc ) )
    {
        vector ordered = npc.GetAssaultPointOrigin()
        if ( Distance( ordered, npc.GetOrigin() ) > max( npc.AssaultGetGoalRadius(), width ) + npc.GetBoundingMaxs().z )
            return ordered
    }
    entity enemy = npc.GetEnemy()
    if ( IsValid( enemy ) )
    {
        if ( npc.CanSee( enemy ) )
            return null
        return npc.GetEnemyLKP()
    }
    entity leader = npc.GetFollowTarget()
    if ( IsValid( leader ) )
        return leader.GetOrigin()
    return null
}

bool function ResourceZip_Free( entity npc )
{
    return IsAlive( npc ) && !IsValid( npc.GetParent() ) && !npc.Anim_IsActive() && npc.IsInterruptable()
}

void function ResourceZip_Move( entity mover, array<vector> places, float time )
{
    mover.EndSignal( "OnDestroy" )
    float length = 0.0
    vector last = mover.GetOrigin()
    foreach ( vector place in places )
    {
        length += Distance( last, place )
        last = place
    }
    last = mover.GetOrigin()
    foreach ( vector place in places )
    {
        float part = Distance( last, place )
        last = place
        if ( part <= 0.0 )
            continue
        float step = max( time * part / length, IntervalPerTick() )
        mover.NonPhysicsMoveTo( place, step, 0.0, 0.0 )
        wait step
    }
}

void function ResourceZip_LetGo( entity npc )
{
    npc.ClearParent()
    StopSoundOnEntity( npc, "3p_zipline_loop" )
    EmitSoundOnEntity( npc, "3p_zipline_detach" )
}

void function ResourceZip_Ride( entity npc, ResourceZipRide ride, ResourceZipBody body )
{
    npc.EndSignal( "OnDestroy" )
    npc.EndSignal( "OnDeath" )
    ResourceZipLine line = ride.line
    line.start.EndSignal( "OnDestroy" )
    line.end.EndSignal( "OnDestroy" )
    entity mover = CreateOwnedScriptMover( npc )
    mover.EndSignal( "OnDestroy" )
    line.riders++
    line.from = ride.from
    vector facing = ResourceZip_Facing( line, ride.from )
    float mounting = npc.GetSequenceDuration( body.mount )
    // The next rider has room once this one is a body's width down the cable.
    line.freeAt = Time() + mounting + npc.GetBoundingMaxs().x * 2.0 / line.speed

    OnThreadEnd(
        function() : ( npc, mover, line )
        {
            line.riders--
            // A ride that was cut short leaves the NPC on the cable with the slide playing.
            if ( IsValid( npc ) && npc.GetParent() == mover )
            {
                ResourceZip_LetGo( npc )
                if ( IsAlive( npc ) )
                    npc.Anim_Stop()
            }
            if ( IsValid( mover ) )
                mover.Destroy()
        }
    )

    mover.SetAngles( facing )
    npc.SetParent( mover, "ref", false, 0.0 )
    array<vector> way = ResourceZip_Way( line, ride.enter.along, ride.leave.along )
    vector hang = ResourceZip_Hang( way[ 0 ], body.hand, facing )
    vector up = npc.GetOrigin()
    EmitSoundOnEntity( npc, "3p_zipline_attach" )
    thread ResourceZip_Move( mover, [ < up.x, up.y, max( up.z, hang.z ) >, hang ], mounting )
    waitthread PlayAnim( npc, body.mount, mover, "ref" )
    if ( !IsAlive( npc ) || npc.GetParent() != mover )
        return
    mover.NonPhysicsStop()
    mover.SetOrigin( hang )
    EmitSoundOnEntity( npc, "3p_zipline_loop" )
    thread PlayAnim( npc, body.slide, mover, "ref" )
    array<vector> places
    for ( int i = 1; i < way.len(); i++ )
        places.append( ResourceZip_Hang( way[ i ], body.hand, facing ) )
    waitthread ResourceZip_Move( mover, places, ride.length / line.speed )
    if ( !IsAlive( npc ) || npc.GetParent() != mover )
        return

    // Off the cable to above the ground, then a fall.
    vector feet = mover.GetOrigin()
    vector ground = ride.leave.ground
    vector over = < ground.x, ground.y, max( feet.z, ground.z ) >
    waitthread ResourceZip_Move( mover, [ over ], Distance( feet, over ) / line.speed )
    waitthread ResourceZip_Move( mover, [ ground ], sqrt( 2.0 * ( over.z - ground.z ) / GetConVarFloat( "sv_gravity" ) ) )
    ResourceZip_LetGo( npc )
    if ( body.land.len() == 0 )
    {
        npc.Anim_Stop()
        return
    }
    thread AnimDoneStuckInSolidFailSafe( npc )
    waitthread PlayAnim( npc, body.land.getrandom() )
}

// Walks to the cable, rides it, and gives back the order the NPC had.
void function ResourceZip_Take( entity npc, ResourceZipRide ride, ResourceZipPlan plan )
{
    npc.EndSignal( "OnDestroy" )
    npc.EndSignal( "OnDeath" )
    plan.riding = true
    OnThreadEnd(
        function() : ( plan )
        {
            plan.riding = false
        }
    )
    ResourceZipBody body = ResourceZip_Body( npc, ride.line.start.Zipline_IsVertical() )
    bool ordered = ResourceZip_HasOrder( npc )
    vector order = npc.GetAssaultPointOrigin()
    float radius = npc.AssaultGetGoalRadius()
    float height = npc.AssaultGetGoalHeight()
    float width = npc.GetBoundingMaxs().x * 2.0
    npc.EnableBehavior( "Assault" )
    npc.AssaultPointClamped( ride.enter.ground )
    npc.AssaultSetGoalRadius( width )
    npc.AssaultSetGoalHeight( npc.GetBoundingMaxs().z )
    vector mine = npc.GetAssaultPointOrigin()

    vector last = npc.GetOrigin()
    float moved = Time()
    bool arrived = false
    while ( npc.GetAssaultPointOrigin() == mine && IsValid( ride.line.start ) && IsValid( ride.line.end ) && ride.line.start.Zipline_IsEnabled() )
    {
        vector at = npc.GetOrigin()
        arrived = Distance2D( at, ride.enter.ground ) <= width * 2.0 && fabs( at.z - ride.enter.ground.z ) <= npc.GetBoundingMaxs().z
        bool open = ride.line.riders == 0 || ( ride.line.from == ride.from && Time() >= ride.line.freeAt )
        if ( arrived && open && ResourceZip_Free( npc ) )
        {
            waitthread ResourceZip_Ride( npc, ride, body )
            break
        }
        if ( Distance( at, last ) > width || arrived )
        {
            last = at
            moved = Time()
        }
        else if ( Time() - moved > 3.0 ) // as long as the map script's own walks wait for a blocked NPC
        {
            break
        }
        wait 0.1
    }
    // A new order given on the way stands.
    if ( !IsAlive( npc ) || npc.GetAssaultPointOrigin() != mine )
        return
    if ( ordered )
    {
        npc.AssaultPointClamped( order )
        npc.AssaultSetGoalRadius( radius )
        npc.AssaultSetGoalHeight( height )
    }
    else
    {
        npc.DisableBehavior( "Assault" )
    }
}

void function ResourceZip_Consider( entity npc )
{
    npc.EndSignal( "OnDestroy" )
    npc.EndSignal( "OnDeath" )
    if ( !( npc in resourceZip.plans ) )
    {
        ResourceZipPlan fresh
        fresh.lines = -1
        resourceZip.plans[ npc ] <- fresh
    }
    ResourceZipPlan plan = resourceZip.plans[ npc ]
    if ( plan.riding || !ResourceZip_Free( npc ) )
        return
    vector ornull wanted = ResourceZip_Goal( npc )
    if ( wanted == null )
        return
    vector goal = expect vector( wanted )
    bool same = Distance( goal, plan.goal ) <= npc.GetBoundingMaxs().x * 2.0
    // The answer stands until the goal or the cables change, or a ride has ended.
    if ( same && plan.lines == resourceZip.found )
        return
    if ( !same )
        plan.used.clear()
    plan.goal = goal
    plan.lines = resourceZip.found
    array<ResourceZipRide> chosen = ResourceZip_Choose( npc, goal, plan.used )
    if ( chosen.len() == 0 || !ResourceZip_Free( npc ) )
        return
    ResourceZipRide ride = chosen[ 0 ]
    if ( !IsValid( ride.line.start ) || !IsValid( ride.line.end ) )
        return
    plan.used.append( ResourceZip_RideName( ride ) ) // the same ride never serves the same goal again
    plan.lines = -1
    thread ResourceZip_Take( npc, ride, plan )
}

bool function ResourceZip_CanRide( entity npc )
{
    foreach ( ResourceZipSet set in resourceZip.sets )
    {
        if ( ResourceZip_Pick( npc, set.mount ) != "" && ResourceZip_Pick( npc, set.slide ) != "" )
            return true
    }
    return false
}

void function ResourceZip_Run()
{
    table<string, bool> riders
    while ( true )
    {
        wait 1.0
        array<entity> npcs = GetNPCArray()
        if ( npcs.len() == 0 )
            continue
        ResourceZip_FindLines()
        if ( resourceZip.lines.len() == 0 )
            continue
        array<entity> gone
        foreach ( entity npc, ResourceZipPlan plan in resourceZip.plans )
        {
            if ( !IsValid( npc ) )
                gone.append( npc )
        }
        foreach ( entity npc in gone )
            delete resourceZip.plans[ npc ]
        foreach ( entity npc in npcs )
        {
            if ( !IsAlive( npc ) )
                continue
            string model = string( npc.GetModelName() )
            if ( !( model in riders ) )
                riders[ model ] <- ResourceZip_CanRide( npc )
            if ( riders[ model ] )
                waitthread ResourceZip_Consider( npc )
        }
    }
}
)SQ";
// A sequence is found by its own name when the model's package lists it, or by its file, in either slash style.
std::string npc_zip_names(const std::vector<std::string> &names, const std::vector<std::string> &files)
{
    std::string out;
    const auto add = [&](const std::string &name) { out += (out.empty() ? "" : ", ") + squirrel_string(name); };
    for (const auto &name : names)
    {
        add(name);
        const auto ending = "/" + rsr::lower(name) + ".rseq";
        for (const auto &file : files)
            if (rsr::lower(file).ends_with(ending))
            {
                add(file);
                auto slashed = file;
                std::replace(slashed.begin(), slashed.end(), '/', '\\');
                add(slashed);
            }
    }
    return out.empty() ? "[]" : "[ " + out + " ]";
}
// Runs last of the NPC outputs. A map without a zipline gets none of it.
void npczip_script_output(const Document &document, std::map<std::string, std::string> &shipped_code,
                          std::map<std::string, std::string> &shipped_start,
                          std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    std::vector<ZiplinePair> pairs;
    std::string error;
    // The zipline build itself reports a pair it cannot read.
    if (!inspect_zipline_pairs(document, pairs, error) || pairs.empty())
        return;
    const auto *root = rb_profile_json("rebuild/npc-zipline-ride.json");
    const auto *sets = root ? rb_profile::member(root, "sets") : nullptr;
    if (!root || rb_profile::text(*root, "schema") != "resource-npc-zipline-ride-v1" || !sets || !sets->IsArray())
        fail("foundation/profiles/rebuild/npc-zipline-ride.json is missing or has another schema");
    const auto names = [](const rapidjson::Value &set, const char *key) {
        std::vector<std::string> out;
        if (const auto *v = rb_profile::member(&set, key); v && v->IsString())
            out.push_back(v->GetString());
        else if (v && v->IsArray())
            for (const auto &x : v->GetArray())
                if (x.IsString())
                    out.push_back(x.GetString());
        return out;
    };
    std::vector<std::string> suffixes;
    for (const auto &set : sets->GetArray())
        for (const char *key : {"mount", "slide", "land"})
            for (const auto &name : names(set, key))
                suffixes.push_back("/" + rsr::lower(name) + ".rseq");
    std::vector<std::string> files;
    std::string why;
    auto index = installed_asset_index(&why);
    while (!index && why.empty())
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        index = installed_asset_index(&why);
    }
    if (index)
        files = index->names_ending(std::vector<std::string_view>(suffixes.begin(), suffixes.end()));
    else if (warnings)
        warnings->push_back({pairs.front().start, "NPCs on ziplines use only the zipline animations their own model lists, "
                                                  "because the installed assets could not be read: " + why});
    std::string calls;
    for (const auto &set : sets->GetArray())
    {
        const auto *vertical = rb_profile::member(&set, "vertical");
        calls += "    ResourceZip_Set( " + npc_zip_names(names(set, "mount"), files) + ", " +
                 npc_zip_names(names(set, "slide"), files) + ", " + npc_zip_names(names(set, "land"), files) + ", " +
                 (vertical && vertical->IsBool() && vertical->GetBool() ? "true" : "false") + " )\n";
    }
    for (const auto &pair : pairs)
    {
        std::string points;
        for (const auto &p : zipline_path(pair.draft))
            points += (points.empty() ? "" : ", ") + vector_literal({p.x, p.y, p.z});
        calls += "    ResourceZip_Cable( [ " + points + " ], " + number(pair.draft.speed_scale) + ", " +
                 number(double(pair.draft.detach_distance)) + " )\n";
    }
    shipped_code["SERVER"] += "\nconst float RESOURCE_ZIP_STEP = " + number(map_navmesh_hull_specs()[0].climb) + "\n" +
                              npc_hull_function("ResourceZip_Hull") + std::string(npc_zip_runtime) +
                              "\nvoid function ResourceZip_Start()\n{\n" + calls + "    thread ResourceZip_Run()\n}\n";
    shipped_start["SERVER"] += "    AddCallback_EntitiesDidLoad( ResourceZip_Start )\n";
}
