untyped
// The satchel functions of Season 3 only find mp_weapon_satchel, so this keeps its own list for each owner.
global function ResourceTF2Satchel_Init
global function ResourceTF2Satchel_Activate
global function ResourceTF2Satchel_Deactivate
global function ResourceTF2Satchel_Primary
global function ResourceTF2Satchel_Toss
global function ResourceTF2Satchel_Collision

struct
{
    int sourceID = -1
    table<entity, array<entity> > satchelsByOwner
} file

void function ResourceTF2Satchel_Init()
{
    PrecacheParticleSystem( $"resource/tf2/ordnance/wpn_laser_blink" )
    PrecacheParticleSystem( $"resource/tf2/ordnance/wpn_satchel_clacker_glow_LG_1" )
    PrecacheParticleSystem( $"resource/tf2/ordnance/wpn_satchel_clacker_glow_SM_1" )
    file.sourceID = ResourceTF2OrdnanceOther_DamageSource( "mp_weapon_resource_tf2_satchel", "Satchel" )
}

void function ResourceTF2Satchel_Activate( entity weapon )
{
#if CLIENT
    if ( weapon.GetWeaponOwner() == GetLocalViewPlayer() )
    {
        weapon.PlayWeaponEffect( $"resource/tf2/ordnance/wpn_satchel_clacker_glow_LG_1", $"", "light_large" )
        weapon.PlayWeaponEffect( $"resource/tf2/ordnance/wpn_satchel_clacker_glow_SM_1", $"", "light_small" )
    }
#endif
}
void function ResourceTF2Satchel_Deactivate( entity weapon )
{
#if CLIENT
    if ( weapon.GetWeaponOwner() == GetLocalViewPlayer() )
    {
        weapon.StopWeaponEffect( $"resource/tf2/ordnance/wpn_satchel_clacker_glow_LG_1", $"" )
        weapon.StopWeaponEffect( $"resource/tf2/ordnance/wpn_satchel_clacker_glow_SM_1", $"" )
    }
#endif
}

var function ResourceTF2Satchel_Primary( entity weapon, WeaponPrimaryAttackParams attackParams )
{
#if SERVER
    entity owner = weapon.GetWeaponOwner()
    if ( !IsValid( owner ) || !(owner in file.satchelsByOwner) )
        return 0
    array<entity> live = []
    foreach ( entity satchel in file.satchelsByOwner[owner] )
        if ( IsValid( satchel ) && !satchel.e.isDisabled ) live.append( satchel )
    // The latest first, 0.25 seconds apart.
    live.reverse()
    foreach ( int index, entity satchel in live )
        thread ResourceTF2Satchel_Detonate( satchel, index * 0.25 )
#endif
    // The detonator uses no ammo.
    return 0
}

var function ResourceTF2Satchel_Toss( entity weapon, WeaponPrimaryAttackParams attackParams )
{
#if CLIENT
    if ( !weapon.ShouldPredictProjectiles() ) return 0
#endif
    entity owner = weapon.GetWeaponOwner()
    if ( !IsValid( owner ) ) return 0
    WeaponFireGrenadeParams fire
    fire.pos = owner.OffsetPositionFromView( attackParams.pos, <15,0,0> )
    fire.vel = attackParams.dir
    fire.angVel = <600,RandomFloatRange( -300,300 ),0>
    fire.fuseTime = 0.0
    int flags = weapon.GetWeaponDamageFlags()
    fire.scriptTouchDamageType = flags & ~DF_EXPLOSION
    fire.scriptExplosionDamageType = flags
    fire.clientPredicted = PROJECTILE_PREDICTED
    fire.lagCompensated = true
    fire.useScriptOnDamage = true
    entity satchel = weapon.FireWeaponGrenade( fire )
    if ( satchel == null ) return weapon.GetWeaponSettingInt( eWeaponVar.ammo_per_shot )
    Grenade_Init( satchel, weapon )
    PlayerUsedOffhand( owner, weapon )
#if SERVER
    satchel.ProjectileSetDamageSourceID( file.sourceID )
    satchel.proj.onlyAllowSmartPistolDamage = false
    array<entity> live = []
    if ( owner in file.satchelsByOwner )
        foreach ( entity old in file.satchelsByOwner[owner] )
            if ( IsValid( old ) ) live.append( old )
    live.append( satchel )
    // A player has 3 satchels in the world at most.
    while ( live.len() > 3 )
    {
        entity oldest = live[0]
        live.remove( 0 )
        if ( IsValid( oldest ) ) oldest.Destroy()
    }
    if ( owner in file.satchelsByOwner ) file.satchelsByOwner[owner] = live
    else file.satchelsByOwner[owner] <- live
    thread ResourceTF2Satchel_Lifetime( satchel, owner )
    thread TrapExplodeOnDamage( satchel, 15 )
    SetVisibleEntitiesInConeQueriableEnabled( satchel, true )
    thread EnableTrapWarningSound( satchel, 0, "weapon_proximitymine_closewarning" )
    EmitSoundOnEntityExceptToPlayer( owner, owner, "weapon_r1_satchel_throw" )
    PROTO_PlayTrapLightEffect( satchel, "LIGHT", owner.GetTeam() )
#endif
    return weapon.GetWeaponSettingInt( eWeaponVar.ammo_per_shot )
}

void function ResourceTF2Satchel_Collision( entity satchel, vector pos, vector normal, entity hitEnt, int hitbox, bool isCritical )
{
    if ( hitEnt == satchel.GetOwner() ) return
#if SERVER
    if ( satchel.proj.isPlanted ) return
#endif
    PlantStickyEntity( satchel, { pos = pos, normal = normal, hitEnt = hitEnt, hitbox = hitbox } )
#if SERVER
    if ( !IsValid( satchel.GetOwner() ) ) { satchel.Destroy(); return }
    EmitSoundOnEntity( satchel, "weapon_r1_satchel_attach" )
#endif
}

#if SERVER
void function ResourceTF2Satchel_Lifetime( entity satchel, entity owner )
{
    owner.EndSignal( "OnDestroy" )
    owner.EndSignal( "OnDeath" )
    satchel.EndSignal( "OnDestroy" )
    OnThreadEnd( function() : ( satchel, owner )
    {
        if ( IsValid( satchel ) ) satchel.Destroy()
        if ( owner in file.satchelsByOwner )
        {
            array<entity> remaining = []
            foreach ( entity other in file.satchelsByOwner[owner] )
                if ( other != satchel && IsValid( other ) ) remaining.append( other )
            if ( remaining.len() ) file.satchelsByOwner[owner] = remaining
            else delete file.satchelsByOwner[owner]
        }
    } )
    WaitForever()
}
void function ResourceTF2Satchel_Detonate( entity satchel, float delay )
{
    satchel.EndSignal( "OnDestroy" )
    while ( !satchel.proj.isPlanted ) WaitFrame()
    wait delay
    if ( !satchel.e.isDisabled ) satchel.GrenadeExplode( satchel.GetForwardVector() )
}
#endif
