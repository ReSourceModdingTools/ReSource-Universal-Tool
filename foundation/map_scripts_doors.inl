// Included in map_scripts.inl (anonymous namespace, above compile): the server script of the "Vault key" gameplay
// preset. The game's vault opens once and binds its doors only at map load, so after the first opening a panel of our
// own takes the key and opens the same doors.
struct VaultScript
{
    std::string code, start; // server code, and its line in ResourceMap_ServerInit
};
constexpr std::string_view vault_functions = R"RUT(
// A key on the ground that players see from afar, as the game drops its own.
entity function ResourceMap_SpawnKey( string item, vector origin )
{
    entity key = SpawnGenericLoot( item, origin + <0, 0, 2> )
    if ( IsValid( key ) )
        SURVIVAL_Loot_DisableNetworkDistanceCullingManaged( key )
    return key
}

void function ResourceMap_VaultKey( string item, vector origin, float respawn )
{
    if ( !SURVIVAL_Loot_IsRefValid( item ) )
    {
        printt( "ReBuild vault key: the game has no loot item " + item )
        return
    }
    while ( true )
    {
        entity key = ResourceMap_SpawnKey( item, origin )
        if ( IsValid( key ) )
            WaitSignal( key, "OnDestroy" )
        if ( respawn <= 0.0 )
            return
        wait respawn
    }
}

void function ResourceMap_VaultPanelUsed( entity panel, entity player, int useInputFlags, string item )
{
    if ( panel.e.isBusy || !IsBitFlagSet( useInputFlags, USE_INPUT_LONG ) )
        return
    if ( SURVIVAL_CountItemsInInventory( player, item ) == 0 )
    {
        EmitSoundOnEntityOnlyToPlayer( panel, player, "menu_deny" )
        return
    }
    panel.e.isBusy = true
    SURVIVAL_RemoveFromPlayerInventory( player, item, 1 )
    Signal( panel, "ResourceMapVaultOpen" )
}

void function ResourceMap_VaultReset( string item, vector origin, float radiusSqr, float openTime )
{
    array<entity> panels = GetEntArrayByScriptName( "LootVaultPanel" )
    if ( panels.len() == 0 )
        return
    entity panel = GetClosest( panels, origin )
    vector panelOrigin = panel.GetOrigin()
    vector panelAngles = panel.GetAngles()
    asset panelModel = panel.GetModelName()
    array<entity> nearby = GetEntArrayByScriptName( "LootVaultDoor" )
    nearby.extend( GetEntArrayByScriptName( "LootVaultDoorRight" ) )
    array<entity> doors
    foreach ( entity door in nearby )
    {
        if ( IsCodeDoor( door ) && DistanceSqr( door.GetOrigin(), panelOrigin ) <= radiusSqr )
            doors.append( door )
    }

    // The game's own panel dissolves when the vault is opened.
    while ( IsValid( panel ) )
        wait 0.25
    wait 2.0

    while ( true )
    {
        wait openTime
        bool closed = false
        while ( !closed )
        {
            closed = true
            foreach ( entity door in doors )
            {
                if ( !IsValid( door ) || !IsDoorOpen( door ) )
                    continue
                closed = false
                door.SetDoorLocked( false )
                CloseDoor( door, null )
            }
            wait 1.0
        }
        foreach ( entity door in doors )
        {
            if ( IsValid( door ) )
                door.SetDoorLocked( true )
        }

        entity next = CreatePropDynamic( panelModel, panelOrigin, panelAngles, SOLID_VPHYSICS )
        next.SetSkin( 1 )
        next.SetUsable()
        next.SetUsableByGroup( "pilot" )
        next.SetUsePrompts( "#HINT_VAULT_USE", "#HINT_VAULT_USE" )
        // The key item rides in the callback's capture: this script is typed, so entity .s slots do not compile.
        AddCallback_OnUseEntity_ServerOnly( next, void function( entity usedPanel, entity user, int useFlags ) : ( item ) {
            ResourceMap_VaultPanelUsed( usedPanel, user, useFlags, item )
        } )
        WaitSignal( next, "ResourceMapVaultOpen", "OnDestroy" )

        if ( IsValid( next ) )
        {
            EmitSoundAtPosition( TEAM_ANY, panelOrigin, "LootVault_Access" )
            next.UnsetUsable()
            next.SetSkin( 0 )
            next.Dissolve( ENTITY_DISSOLVE_CORE, panelOrigin, 200 )
        }
        wait 2.0
        EmitSoundAtPosition( TEAM_ANY, panelOrigin, "LootVault_Open" )
        foreach ( entity door in doors )
        {
            if ( IsValid( door ) )
                OpenDoor( door, null )
        }
    }
}
)RUT";
VaultScript vault_script(const Document &document)
{
    const GameplayPreset *key = nullptr, *panel = nullptr;
    for (const auto &p : zipline_gameplay_presets())
    {
        if (p.kind == GameplayKind::VaultKey)
            key = &p;
        else if (p.kind == GameplayKind::VaultPanel)
            panel = &p;
    }
    VaultScript out;
    if (!key || !panel)
        return out;
    std::vector<const Entity *> markers, panels;
    for (const auto &e : document.entities)
        if (e.property("script_name") == key->script)
            markers.push_back(&e);
        else if (e.property("script_name") == panel->script)
            panels.push_back(&e);
    if (markers.empty())
        return out;
    const auto literal = [](Vec3 v) { return vector_literal({v.x, v.y, v.z}); };
    std::string calls;
    std::set<const Entity *> resets; // 1 marker drives each panel
    for (const auto *e : markers)
    {
        const auto label = "Entity " + std::to_string(e->id) + " (vault key) ";
        const auto seconds = [&](const char *name) {
            const auto text = e->property(name);
            const double v = text.empty() ? 0 : numbers(text, 1, label + name)[0];
            if (v < 0)
                fail(label + name + " must be 0 or more seconds");
            return v;
        };
        const auto item = e->property("rut_key_item");
        if (item.empty())
            fail(label + "names no loot item in rut_key_item");
        calls += "    thread ResourceMap_VaultKey( " + squirrel_string(item) + ", " + literal(e->origin()) + ", " +
                 number(seconds("rut_key_respawn")) + " )\n";
        const double reset = seconds("rut_vault_reset");
        const Entity *nearest = nullptr;
        for (const auto *p : panels)
            if (!nearest || length(p->origin() - e->origin()) < length(nearest->origin() - e->origin()))
                nearest = p;
        if (reset > 0 && nearest && resets.insert(nearest).second)
            calls += "    thread ResourceMap_VaultReset( " + squirrel_string(item) + ", " + literal(nearest->origin()) +
                     ", " + number(panel->door_radius_sqr) + ", " + number(reset) + " )\n";
    }
    out.code = std::string(vault_functions) + "\nvoid function ResourceMap_VaultKeys()\n{\n" + calls + "}\n";
    out.start = "    RegisterSignal( \"ResourceMapVaultOpen\" )\n"
                "    AddCallback_EntitiesDidLoad( ResourceMap_VaultKeys )\n";
    return out;
}
