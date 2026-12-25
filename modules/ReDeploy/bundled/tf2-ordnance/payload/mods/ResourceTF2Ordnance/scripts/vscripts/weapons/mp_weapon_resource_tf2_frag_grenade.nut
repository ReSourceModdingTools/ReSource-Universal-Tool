untyped

global function ResourceTF2Frag_Init
global function ResourceTF2Frag_OnTossPrep
global function ResourceTF2Frag_OnTossRelease
global function ResourceTF2Frag_OnTossCancel
global function ResourceTF2Frag_OnDeactivate
#if SERVER
global function ResourceTF2Frag_OnNpcToss
#endif

const string TF2_FRAG_CLASS = "mp_weapon_resource_tf2_frag_grenade"
const string TF2_FRAG_RELEASE = "ResourceTF2FragReleased"
const string TF2_FRAG_DEACTIVATE = "ResourceTF2FragDeactivated"
const string TF2_FRAG_WARNING = "weapon_vortex_gun_explosivewarningbeep"
const float TF2_FRAG_WARNING_TIME = 1.0

void function ResourceTF2Frag_Init()
{
    RegisterSignal( TF2_FRAG_RELEASE )
    RegisterSignal( TF2_FRAG_DEACTIVATE )
}

void function ResourceTF2Frag_OnTossPrep( entity weapon, WeaponTossPrepParams prepParams )
{
    if ( weapon.GetWeaponClassName() != TF2_FRAG_CLASS )
        return
    entity owner = weapon.GetWeaponOwner()
    if ( !IsValid( owner ) )
        return
    // Cancel a previous charge session before starting this one.
    weapon.Signal( TF2_FRAG_DEACTIVATE )
    weapon.w.startChargeTime = Time()
    weapon.EmitWeaponSound_1p3p( GetGrenadeDeploySound_1p( weapon ), GetGrenadeDeploySound_3p( weapon ) )
#if SERVER
    thread ResourceTF2Frag_Cook( weapon, owner )
    thread ResourceTF2Frag_DropOnDeath( weapon, owner )
#elseif CLIENT
    if ( owner.IsPlayer() )
        owner.p.grenadePulloutTime = Time()
#endif
}

void function ResourceTF2Frag_OnDeactivate( entity weapon )
{
    if ( weapon.GetWeaponClassName() != TF2_FRAG_CLASS )
        return
    StopSoundOnEntity( weapon, TF2_FRAG_WARNING )
    weapon.Signal( TF2_FRAG_DEACTIVATE )
}

int function ResourceTF2Frag_Throw( entity weapon, WeaponPrimaryAttackParams attackParams, float directionScale )
{
    if ( weapon.GetWeaponClassName() != TF2_FRAG_CLASS )
        return 0
    entity owner = weapon.GetWeaponOwner()
    if ( !IsValid( owner ) )
        return 0
    weapon.EmitWeaponSound_1p3p( GetGrenadeThrowSound_1p( weapon ), GetGrenadeThrowSound_3p( weapon ) )
    bool predicted = PROJECTILE_PREDICTED
    bool lagCompensated = PROJECTILE_LAG_COMPENSATED
#if SERVER
    if ( weapon.IsForceReleaseFromServer() )
    {
        predicted = false
        lagCompensated = false
    }
#endif
    // This takes the cook time off the fuse and sets the team and the realms.
    entity grenade = Grenade_Launch( weapon, attackParams.pos, attackParams.dir * directionScale, predicted, lagCompensated )
#if SERVER
    if ( IsValid( grenade ) )
        grenade.ProjectileSetDamageSourceID( eDamageSourceId.mp_weapon_frag_grenade )
#endif
    weapon.Signal( TF2_FRAG_RELEASE )
    StopSoundOnEntity( weapon, TF2_FRAG_WARNING )
    PlayerUsedOffhand( owner, weapon, true, grenade )
    if ( IsValid( grenade ) )
        grenade.proj.savedDir = owner.GetViewForward()
    return weapon.GetWeaponSettingInt( eWeaponVar.ammo_per_shot )
}

var function ResourceTF2Frag_OnTossRelease( entity weapon, WeaponPrimaryAttackParams attackParams )
{
    return ResourceTF2Frag_Throw( weapon, attackParams, 1.0 )
}

var function ResourceTF2Frag_OnTossCancel( entity weapon, WeaponPrimaryAttackParams attackParams )
{
    // A cancelled throw drops the live grenade.
    return ResourceTF2Frag_Throw( weapon, attackParams, 0.2 )
}

#if SERVER
void function ResourceTF2Frag_Cook( entity weapon, entity owner )
{
    weapon.EndSignal( "OnDestroy" )
    weapon.EndSignal( TF2_FRAG_DEACTIVATE )
    weapon.EndSignal( TF2_FRAG_RELEASE )
    owner.EndSignal( "OnDeath" )
    owner.EndSignal( "OnDestroy" )
    OnThreadEnd( function() : ( weapon )
    {
        if ( IsValid( weapon ) )
            StopSoundOnEntity( weapon, TF2_FRAG_WARNING )
    } )
    float cookTime = weapon.GetWeaponSettingFloat( eWeaponVar.max_cook_time )
    if ( cookTime <= 0.0 )
        return
    float warningDelay = max( 0.0, cookTime - TF2_FRAG_WARNING_TIME )
    if ( warningDelay > 0.0 )
        wait warningDelay
    EmitSoundOnEntity( weapon, TF2_FRAG_WARNING )
    wait min( cookTime, TF2_FRAG_WARNING_TIME )
    if ( !IsValid( weapon.GetWeaponOwner() ) || weapon.GetWeaponOwner() != owner )
        return
    // The release animation creates the grenade, with almost no fuse left.
    weapon.ForceReleaseFromServer()
    weapon.Signal( TF2_FRAG_RELEASE )
}

void function ResourceTF2Frag_DropOnDeath( entity weapon, entity owner )
{
    weapon.EndSignal( "OnDestroy" )
    weapon.EndSignal( TF2_FRAG_DEACTIVATE )
    weapon.EndSignal( TF2_FRAG_RELEASE )
    owner.EndSignal( "OnDestroy" )
    owner.WaitSignal( "OnDeath" )
    if ( !IsValid( weapon ) || !IsValid( owner ) || IsAlive( owner ) )
        return
    float baseFuse = weapon.GetGrenadeFuseTime()
    float elapsed = Time() - weapon.w.startChargeTime
    if ( baseFuse != 0.0 && baseFuse - elapsed <= -0.1 )
        return
    vector velocity = owner.GetForwardVector() * weapon.GetWeaponSettingFloat( eWeaponVar.grenade_death_drop_velocity_scale )
    velocity.z += weapon.GetWeaponSettingFloat( eWeaponVar.grenade_death_drop_velocity_extraUp )
    if ( weapon.GetWeaponPrimaryClipCountMax() > 0 )
    {
        int remaining = weapon.GetWeaponPrimaryClipCount() - weapon.GetWeaponSettingInt( eWeaponVar.ammo_per_shot )
        weapon.SetWeaponPrimaryClipCountAbsolute( maxint( 0, remaining ) )
    }
    entity grenade = Grenade_Launch( weapon, owner.GetOrigin(), velocity, PROJECTILE_NOT_PREDICTED, PROJECTILE_NOT_LAG_COMPENSATED )
    if ( IsValid( grenade ) )
        grenade.ProjectileSetDamageSourceID( eDamageSourceId.mp_weapon_frag_grenade )
    PlayerUsedOffhand( owner, weapon, true, grenade )
    StopSoundOnEntity( weapon, TF2_FRAG_WARNING )
}

void function ResourceTF2Frag_OnNpcToss( entity weapon, entity grenade )
{
    Grenade_OnPlayerNPCTossGrenade_Common( weapon, grenade )
    if ( IsValid( grenade ) )
        grenade.ProjectileSetDamageSourceID( eDamageSourceId.mp_weapon_frag_grenade )
}
#endif
