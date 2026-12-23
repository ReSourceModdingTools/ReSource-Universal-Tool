// SDK integration fragment. The marker name is local to ReBuild.
// sh_space_elevator.gnut supplies the trigger, forces, effects and cleanup.
// sh_survival_loot.gnut uses GetSkinCount() to bound skin indices.
constexpr char gameplayServer[] = R"nut(#if SERVER
global function RUT_Gameplay_Init

void function RUT_Gameplay_Init()
{
    AddCallback_EntitiesDidLoad( RUT_Gameplay_Loaded )
}

void function RUT_Gameplay_Loaded()
{
    foreach ( marker in GetEntArrayByScriptName( "rut_gravity_lift" ) )
    {
        if ( IsValid( marker ) )
            thread SpaceElevator_PropDeployAtPosition( marker.GetOrigin(), marker.GetAngles() )
    }

    foreach ( name in [ "LootVaultPanel", "LootVaultDoor", "LootVaultDoorRight" ] )
    {
        foreach ( prop in GetEntArrayByScriptName( name ) )
        {
            if ( IsValid( prop ) && prop.GetSkinCount() < 2 )
                printt( "Vault model lacks skin 1", name, prop.GetModelName(), prop.GetOrigin() )
        }
    }
}
#endif
)nut";
