untyped
// The Smokescreen function of Season 3 adds EMP pulses, so the smoke is made here.
global function ResourceTF2Smoke_Init
global function ResourceTF2Smoke_Collision

const asset RESOURCE_TF2_SMOKE_GROUND = $"resource/tf2/ordnance/P_wpn_smk_electric_pilot"
const asset RESOURCE_TF2_SMOKE_AIR = $"resource/tf2/ordnance/P_wpn_smk_electric_pilot_air"

struct { int sourceID = -1 } file

void function ResourceTF2Smoke_Init()
{
    PrecacheParticleSystem( RESOURCE_TF2_SMOKE_GROUND )
    PrecacheParticleSystem( RESOURCE_TF2_SMOKE_AIR )
    file.sourceID = ResourceTF2OrdnanceOther_DamageSource( "mp_weapon_resource_r2_grenade_electric_smoke", "Electric Smoke Grenade" )
}

void function ResourceTF2Smoke_Collision( entity projectile, vector pos, vector normal, entity hitEnt, int hitbox, bool isCritical )
{
    if ( hitEnt == projectile.GetOwner() || projectile.GrenadeHasIgnited() )
        return
    table collision = { pos = pos, normal = normal, hitEnt = hitEnt, hitbox = hitbox }
    // The projectile stays as the source of the damage.
#if CLIENT
    if ( projectile.IsClientOnly() ) // The engine hides the server's projectile for everyone.
#endif
        projectile.Hide()
    bool planted = PlantStickyEntity( projectile, collision, <90,0,0> )
#if SERVER
    bool airborneFX = !planted || ( IsValid( hitEnt ) && ( hitEnt.IsPlayer() || hitEnt.IsTitan() || hitEnt.IsNPC() ) )
    if ( !planted )
    {
        projectile.SetVelocity( <0,0,0> )
        projectile.StopPhysics()
    }
    thread ResourceTF2Smoke_Deploy( projectile, airborneFX ? RESOURCE_TF2_SMOKE_AIR : RESOURCE_TF2_SMOKE_GROUND )
    // Only the server starts the smoke.
    projectile.GrenadeIgnite()
#endif
    projectile.SetDoesExplode( false )
}

#if SERVER
void function ResourceTF2Smoke_Deploy( entity projectile, asset fx )
{
    entity owner = projectile.GetThrower()
    if ( !IsValid( owner ) )
        return
    owner.EndSignal( "OnDestroy" )
    RadiusDamageData damage = GetRadiusDamageDataFromProjectile( projectile, owner )
    // The smoke lasts as long as the ignition time in the settings and hurts after 1 second.
    float lifetime = expect float( projectile.ProjectileGetWeaponInfoFileKeyField( "grenade_ignition_time" ) )
    float damageDelay = 1.0
    float tick = 0.1
    vector angles = projectile.GetAngles()
    vector origin = projectile.GetOrigin() + AnglesToUp( angles ) * 2.0
    entity effect = StartParticleEffectInWorld_ReturnEntity( GetParticleSystemIndex( fx ), origin, angles )
    effect.SetOwner( owner )
    effect.RemoveFromAllRealms()
    effect.AddToOtherEntitysRealms( owner )
    EffectSetControlPointVector( effect, 1, <lifetime,0,0> )
    entity blocker = CreateEntity( "trace_volume" )
    blocker.kv.targetname = UniqueString( "resource_tf2_smoke" )
    float xyRadius = 230.0 * 0.7071
    float zRadius = 170.0 * 0.7071
    blocker.kv.origin = origin + <0,0,zRadius * 0.5>
    blocker.kv.angles = angles
    DispatchSpawn( blocker )
    // The box inside the round cloud.
    blocker.SetBox( <-xyRadius,-xyRadius,-zRadius> * 0.9, <xyRadius,xyRadius,zRadius> * 1.1 )
    blocker.kv.contents = int( blocker.kv.contents ) | CONTENTS_OPAQUE
    blocker.RemoveFromAllRealms()
    blocker.AddToOtherEntitysRealms( owner )
    entity danger = CreateEntity( "info_target" )
    DispatchSpawn( danger )
    danger.SetOrigin( origin )
    SetTeam( danger, owner.GetTeam() )
    AI_CreateDangerousArea_Static( danger, projectile, damage.explosionRadius * 1.5, TEAM_INVALID, true, true, origin )
    CreateNoSpawnArea( TEAM_ANY, TEAM_ANY, origin, lifetime, 470.0 )
    EmitSoundAtPosition( TEAM_ANY, origin, "explo_electric_smoke_impact" )
    OnThreadEnd( function() : ( effect, blocker, danger, projectile )
    {
        if ( IsValid( effect ) ) { EffectStop( effect ); effect.Destroy() }
        if ( IsValid( blocker ) ) blocker.Destroy()
        if ( IsValid( danger ) ) danger.Destroy()
        if ( IsValid( projectile ) ) projectile.Destroy()
    } )
    float finish = Time() + lifetime
    wait damageDelay
    while ( Time() < finish )
    {
        RadiusDamage( origin, owner, owner, damage.explosionDamage * tick,
            damage.explosionDamageHeavyArmor * tick, damage.explosionInnerRadius,
            damage.explosionRadius, SF_ENVEXPLOSION_MASK_BRUSHONLY, 0.0, 0.0,
            DF_ELECTRICAL | DF_NO_HITBEEP,
            file.sourceID )
        wait tick
    }
}
#endif
