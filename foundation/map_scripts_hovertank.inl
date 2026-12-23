// Map script code for placed hover tanks (the Hover tank preset). The tank itself is the game's own: _hovertank.gnut
// SpawnHoverTank with its engine effects, sounds, jet wash, turret, rider volume, bob, sway, shake and rumble (the
// _Cheap variant King's Canyon uses leaves the last 4 out). It is spawned where it was placed, already hovering, so no
// flight path is needed. The game steps the bob from wherever the tank is, which drifts when it never flies, so
// ResourceMap_HoldHoverTank applies the same bob and sway amounts around the placed position. The
// ziplines follow mp/levels/mp_rr_canyonlands_common.nut FireHoverTankZiplines, which cannot be copied because it uses
// that level's own state: the same 3 attachments and pairing rule, and the level's launch sequence copied from the
// installed game (named by the preset). Included by map_scripts.inl before compile(), in its namespace.
constexpr std::string_view hovertank_functions = R"SQ(
// Bob and sway are the amounts the game computes each frame (calmer while a player rides), applied with the timing of its
// own hover tank flight code. Everything on the tank follows: linked parts are its children and it is a pusher.
void function ResourceMap_HoldHoverTank( HoverTank hoverTank, vector origin, vector angles )
{
    entity mover = hoverTank.flightMover
    mover.EndSignal( "OnDestroy" )

    // Stock levels move their hover tanks only after loot was placed on them.
    if ( FlagExists( "Survival_LootSpawned" ) )
        FlagWait( "Survival_LootSpawned" )

    while ( true )
    {
        mover.NonPhysicsMoveTo( origin + < 0, 0, hoverTank.addativeBobAmount >, HOVER_TANK_FLY_FRAME_UPDATE_TIME * 2.0, 0.0, 0.0 )
        mover.NonPhysicsRotateTo( ClampAngles( angles + hoverTank.addativeRotationAmount ), HOVER_TANK_FLY_FRAME_UPDATE_TIME * 2.0, 0.0, 0.0 )
        wait HOVER_TANK_FLY_FRAME_UPDATE_TIME
    }
}

void function ResourceMap_SpawnHoverTank( string instanceName, string groundName )
{
    // The game hides every hover tank that is not spawned yet once entities have loaded: spawn after that.
    WaitFrame()

    entity placed = GetEntByScriptNameInInstance( "_hover_tank_mover", instanceName )
    vector origin = placed.GetOrigin()
    vector angles = placed.GetAngles()
    HoverTank hoverTank = SpawnHoverTank( instanceName )
    entity mover = hoverTank.flightMover
    HoverTankTeleportToPosition( hoverTank, origin, angles )
    Signal( hoverTank, "StopAddativeOnlyThread" )
    thread ResourceMap_HoldHoverTank( hoverTank, origin, angles )
    mover.EndSignal( "OnDestroy" )

    // The ziplines shoot out once somebody is there to see it.
    while ( GetPlayerArray_Alive().len() == 0 )
        WaitFrame()

    mover.AllowZiplines()
    mover.AllowMantle()

    // Each ground point is dropped onto what is below it; one that sits inside the ground is found from the tank's height.
    array<vector> targets
    foreach ( entity ground in GetEntArrayByScriptNameInInstance( groundName, instanceName ) )
    {
        vector at = ground.GetOrigin()
        vector bottom = < at.x, at.y, -MAX_WORLD_COORD >
        TraceResults down = TraceLine( at + < 0, 0, 1 >, bottom, [ mover ], TRACE_MASK_SOLID, TRACE_COLLISION_GROUP_NONE )
        if ( down.startSolid )
            down = TraceLine( < at.x, at.y, mover.GetOrigin().z >, bottom, [ mover ], TRACE_MASK_SOLID, TRACE_COLLISION_GROUP_NONE )
        if ( down.fraction < 1.0 )
            targets.append( down.endPos )
    }

    array<string> tags = [ "ZIPLINE_R", "ZIPLINE_L", "ZIPLINE_B" ]
    array<vector> dirs = [ mover.GetRightVector() * -1, mover.GetRightVector(), mover.GetForwardVector() * -1 ]
    for ( int i = 0; i < tags.len(); i++ )
    {
        vector start = mover.GetAttachmentOrigin( mover.LookupAttachment( tags[ i ] ) )
        float bestDot = 0.707 // ZIPLINE_ATTACH_FOV of the stock script
        int best = -1
        for ( int j = 0; j < targets.len(); j++ )
        {
            float dot = DotProduct( Normalize( FlattenVec( targets[ j ] - start ) ), dirs[ i ] )
            if ( dot > bestDot )
            {
                bestDot = dot
                best = j
            }
        }
        if ( best == -1 )
            continue

        vector end = targets[ best ]
        targets.remove( best )
        array<entity> ziplineEnts = CreateZipline( start, end )
        ziplineEnts[ 0 ].SetParent( mover, tags[ i ], true )
)SQ";
void hovertank_script_output(const Document &document, const Catalog *catalog,
                             std::map<std::string, std::string> &shipped_code,
                             std::map<std::string, std::string> &shipped_start,
                             std::map<std::pair<std::string, std::size_t>,
                                      std::pair<std::set<std::string>, std::string>> &copied_pieces,
                             std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    const GameplayPreset *tank = nullptr;
    for (const auto &p : zipline_gameplay_presets())
        if (p.kind == GameplayKind::HoverTank)
            tank = &p;
    if (!tank)
        return;
    std::map<std::string, ObjectId> instances;
    std::string calls;
    ObjectId first{};
    for (const auto &e : document.entities)
    {
        // Only tanks this preset placed: a stock map's own tanks belong to that map's scripts.
        const auto ground = e.property(hover_tank_ground_key);
        if (ground.empty() || e.property("script_name") != tank->script)
            continue;
        const auto label = "Entity " + std::to_string(e.id) + " (hover tank)";
        const auto instance = e.property("instance_name");
        if (instance.empty())
            fail(label + " has no instance_name, which the game finds its parts by");
        if (const auto [other, fresh] = instances.emplace(instance, e.id); !fresh)
            fail(label + " shares instance_name \"" + instance + "\" with entity " + std::to_string(other->second) +
                 ": each hover tank and its parts need their own");
        // SpawnHoverTank stops the script when the instance does not hold exactly 1 of each part.
        for (const auto &part : tank->parts)
        {
            if (part.ground)
                continue;
            const auto script = part.property("script_name");
            const auto count = std::ranges::count_if(document.entities, [&](const Entity &x) {
                return x.property("script_name") == script && x.property("instance_name") == instance;
            });
            if (count != 1)
                fail(label + " needs exactly 1 " + script + " with instance_name \"" + instance + "\", the map has " +
                     std::to_string(count));
        }
        first = first ? first : e.id;
        calls += "    thread ResourceMap_SpawnHoverTank( " + squirrel_string(instance) + ", " + squirrel_string(ground) +
                 " )\n";
    }
    if (calls.empty())
        return;
    std::optional<Extracted> launch;
    if (catalog)
        launch = extract_shipped(*catalog, tank->script_file, tank->script_function);
    if (!launch && warnings)
        warnings->push_back({first, std::string("Hover tank ziplines appear without their launch: ") + tank->script_function +
                                        " was not found in the installed game's " + tank->script_file});
    auto &code = shipped_code["SERVER"];
    if (launch)
    {
        // Shared with the other shipped copies, so a piece 2 features use is defined once.
        for (const auto &[at, piece] : launch->pieces)
        {
            auto &copied = copied_pieces[at];
            copied.first.insert("SERVER");
            copied.second = piece;
        }
        for (const auto &line : launch->precache)
            shipped_start["SERVER"] += "    " + line + "\n";
    }
    code += std::string(hovertank_functions);
    if (launch)
        code += "        thread " + launch->root + "( ziplineEnts, start, end )\n";
    code += "    }\n}\nvoid function ResourceMap_SpawnHoverTanks()\n{\n" + calls + "}\n";
    shipped_start["SERVER"] += "    AddCallback_EntitiesDidLoad( ResourceMap_SpawnHoverTanks )\n";
}
