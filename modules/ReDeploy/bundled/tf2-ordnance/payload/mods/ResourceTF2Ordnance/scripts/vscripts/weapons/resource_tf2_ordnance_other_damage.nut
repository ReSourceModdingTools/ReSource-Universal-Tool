untyped
global function ResourceTF2OrdnanceOther_DamageSource
// A weapon registered at run time is in this table, not in the eDamageSourceId enum.
int function ResourceTF2OrdnanceOther_DamageSource( string runtimeClass, string displayName )
{
    RegisterCustomWeaponDamageDef( runtimeClass, displayName )
    foreach ( int sourceID, string weaponRef in DamageSourceIDToStringTable() )
        if ( weaponRef == runtimeClass ) return sourceID
    // When there is no room left, the kill shows as the Season 3 weapon of the same kind.
    switch ( runtimeClass )
    {
        case "mp_weapon_resource_tf2_grenade_emp": return eDamageSourceId.mp_weapon_grenade_emp
        case "mp_weapon_resource_tf2_grenade_electric_smoke": return eDamageSourceId.mp_weapon_grenade_electric_smoke
        case "mp_weapon_resource_tf2_satchel": return eDamageSourceId.mp_weapon_satchel
    }
    Assert( false, "No damage source for " + runtimeClass )
    return -1
}
