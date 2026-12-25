untyped
// It goes off on what it hits. The arc star of Season 3 sticks and counts down.
global function ResourceTF2Arc_Init
global function ResourceTF2Arc_Collision

struct { int sourceID = -1 } file

void function ResourceTF2Arc_Init()
{
    int sourceID = ResourceTF2OrdnanceOther_DamageSource( "mp_weapon_resource_tf2_grenade_emp", "Arc Grenade" )
    file.sourceID = sourceID
#if SERVER
    if ( sourceID != eDamageSourceId.mp_weapon_grenade_emp )
        AddDamageCallbackSourceID( sourceID, EMP_DamagedPlayerOrNPC )
    // Shields take electric damage only from the damage sources in this list.
    level._empForcedCallbacks[sourceID] <- true
#endif
}

void function ResourceTF2Arc_Collision( entity projectile, vector pos, vector normal, entity hitEnt, int hitbox, bool isCritical )
{
    if ( hitEnt == projectile.GetOwner() || projectile.GrenadeHasIgnited() )
        return
    table collision = { pos = pos, normal = normal, hitEnt = hitEnt, hitbox = hitbox }
    // The ignition time in its settings runs from here.
    PlantStickyEntity( projectile, collision )
#if SERVER
    projectile.ProjectileSetDamageSourceID( file.sourceID )
    projectile.GrenadeIgnite()
#endif
}
