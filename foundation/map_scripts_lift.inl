// Map script code for the Gravity lift preset: a column that carries players up and throws them out at the top. It is
// RUT's own, the same in every game, so it asks for no lift ability in the game's scripts. The forces are those of the
// Season 7 lift (sh_space_elevator.gnut): steady rise, pull to the centre, 2 seconds of hover at the top, and leaving
// by walking out. Unlike that ability it stays for the whole match.
// Included by map_scripts.inl before compile(), in its namespace.
constexpr std::string_view lift_functions = R"SQ(
struct ResourceLift
{
    float height
    float speed
}
struct
{
    table<entity, ResourceLift> lifts
    table<entity, entity> riders
} resourceLifts

bool function ResourceMap_LiftCarries( entity player )
{
    return IsAlive( player ) && !player.IsGrappleAttached() && !player.IsZiplining() && !player.ContextAction_IsBusy() && !player.IsPhaseShiftedOrPending()
}

vector function ResourceMap_LiftInput( entity player )
{
    vector wish = player.GetForwardVector() * player.GetInputAxisForward() + player.GetRightVector() * player.GetInputAxisRight()
    wish.z = 0.0
    return Length( wish ) < 0.2 ? <0, 0, 0> : Normalize( wish )
}

// Out of the lift: where the player steers, else where they look.
void function ResourceMap_LiftThrow( entity player )
{
    vector direction = ResourceMap_LiftInput( player )
    if ( Length( direction ) == 0.0 )
    {
        direction = player.GetViewVector()
        direction.z = 0.0
        direction = Normalize( direction )
    }
    player.SetVelocity( direction * 400.0 + <0, 0, 450> )
}

void function ResourceMap_LiftRide( entity trigger, entity player )
{
    player.EndSignal( "OnDeath" )
    player.EndSignal( "OnDestroy" )
    trigger.EndSignal( "OnDestroy" )
    resourceLifts.riders[ player ] <- trigger
    OnThreadEnd(
        function() : ( player )
        {
            if ( player in resourceLifts.riders )
                delete resourceLifts.riders[ player ]
        }
    )

    ResourceLift lift = resourceLifts.lifts[ trigger ]
    vector origin = trigger.GetOrigin()
    float hoverStart = -1.0
    bool carried = false
    while ( trigger.IsTouching( player ) )
    {
        if ( ResourceMap_LiftCarries( player ) )
        {
            carried = true
            vector toCenter = origin - player.GetOrigin()
            float height = -toCenter.z
            toCenter.z = 0.0
            if ( DotProduct( ResourceMap_LiftInput( player ), toCenter ) < 0.0 && height > 0.0 && !player.IsOnGround() )
                break // steering out

            vector velocity = player.GetVelocity()
            if ( Length( toCenter ) > 20.0 )
                velocity = velocity * 0.35 + Normalize( toCenter ) * 30.0

            // The hover counts from the first time at the top: gravity pulls the player a little under it again and again.
            if ( hoverStart < 0.0 && height >= lift.height - 50.0 )
                hoverStart = Time()
            if ( hoverStart >= 0.0 && Time() - hoverStart > 2.0 )
                break
            if ( height < lift.height - 50.0 )
                velocity.z = lift.speed
            else
                velocity.z = height > lift.height ? -100.0 : 0.0
            player.SetVelocity( velocity )
        }
        WaitFrame()
    }
    if ( carried && ResourceMap_LiftCarries( player ) )
        ResourceMap_LiftThrow( player )
    // Still inside while flying out: the ride is over until the player has left the column.
    while ( trigger.IsTouching( player ) && !player.IsOnGround() )
        WaitFrame()
}

void function ResourceMap_LiftEntered( entity trigger, entity ent )
{
    if ( !IsValid( ent ) || !ent.IsPlayer() || ent in resourceLifts.riders || !ent.DoesShareRealms( trigger ) )
        return
    thread ResourceMap_LiftRide( trigger, ent )
}

void function ResourceMap_AddLift( vector origin, float radius, float height, float speed, asset effect, string sound )
{
    entity trigger = CreateEntity( "trigger_cylinder" )
    trigger.SetRadius( radius )
    trigger.SetAboveHeight( height )
    trigger.SetBelowHeight( 0 )
    trigger.kv.triggerFilterNpc = "none"
    trigger.kv.triggerFilterPlayer = "all"
    trigger.kv.triggerFilterNonCharacter = 0
    trigger.SetOrigin( origin )
    DispatchSpawn( trigger )
    ResourceLift lift
    lift.height = height
    lift.speed = speed
    resourceLifts.lifts[ trigger ] <- lift
    trigger.SetEnterCallback( ResourceMap_LiftEntered )
    trigger.SearchForNewTouchingEntity()

    if ( effect != $"" )
    {
        // The effect blows along its forward axis, so it is stood up and stacked over the whole column.
        for ( float z = 0.0; z < height; z += 128.0 )
            StartParticleEffectInWorld( GetParticleSystemIndex( effect ), origin + <0, 0, z>, <-90, 0, 0> )
    }
    if ( sound != "" )
        EmitSoundOnEntity( trigger, sound )
    printt( "Gravity lift at", origin, "radius", radius, "height", height, "speed", speed )
}
)SQ";
void lift_script_output(const Document &document, std::map<std::string, std::string> &shipped_code,
                        std::map<std::string, std::string> &shipped_start)
{
    const GameplayPreset *preset = nullptr;
    for (const auto &p : zipline_gameplay_presets())
        if (p.kind == GameplayKind::Lift)
            preset = &p;
    if (!preset)
        return;
    std::string calls;
    std::set<std::string> effects;
    for (const auto &e : document.entities)
    {
        if (e.property("script_name") != preset->script || e.property("classname") != preset->classname)
            continue;
        const auto label = "Entity " + std::to_string(e.id) + " (gravity lift) ";
        const auto positive = [&](const char *key) {
            const double v = numbers(bin_option(e, preset, key), 1, label + key)[0];
            if (!(v > 0))
                fail(label + key + " must be more than 0");
            return number(v);
        };
        // An emptied key means none, a missing one the preset's.
        const auto named = [&](std::string_view key) {
            for (const auto &[k, v] : e.properties)
                if (k == key)
                    return v;
            return bin_option(e, preset, key);
        };
        const auto effect = named("rut_lift_effect"), sound = named("rut_lift_sound");
        if (!effect.empty())
            effects.insert(effect);
        const auto at = e.origin();
        calls += "    ResourceMap_AddLift( " + vector_literal({at.x, at.y, at.z}) + ", " + positive("rut_lift_radius") +
                 ", " + positive("rut_lift_height") + ", " + positive("rut_lift_speed") + ", $" + squirrel_string(effect) +
                 ", " + squirrel_string(sound) + " )\n";
    }
    if (calls.empty())
        return;
    shipped_code["SERVER"] += std::string(lift_functions) + "\nvoid function ResourceMap_AddLifts()\n{\n" + calls + "}\n";
    for (const auto *realm : {"SERVER", "CLIENT"})
        for (const auto &effect : effects)
            shipped_start[realm] += "    PrecacheParticleSystem( $" + squirrel_string(effect) + " )\n";
    shipped_start["SERVER"] += "    AddCallback_EntitiesDidLoad( ResourceMap_AddLifts )\n";
}
