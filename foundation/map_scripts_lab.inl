// Map script code for the Legend lab door and panel presets, for a game whose own scripts do not know them. It does
// what sh_canyonlands_caustic_lore.nut does where the game has it: the doors start locked, and the first use of a panel
// by 1 of the 2 legends opens every lab door on the map.
// Included by map_scripts.inl before compile(), in its namespace. @PANEL@ and @DOOR@ are the presets' script names.
constexpr std::string_view lab_shared = R"SQ(
bool function ResourceMap_OpensLab( entity player )
{
    if ( !IsValid( player ) || !player.IsPlayer() )
        return false
    ItemFlavor character = LoadoutSlot_GetItemFlavor( ToEHI( player ), Loadout_CharacterClass() )
    return [ "character_caustic", "character_wattson" ].contains( ItemFlavor_GetHumanReadableRef( character ).tolower() )
}
)SQ";
constexpr std::string_view lab_server = R"SQ(
void function ResourceMap_LabPanelUsed( entity panel, entity player, int useInputFlags )
{
    if ( !ResourceMap_OpensLab( player ) )
    {
        EmitSoundOnEntityOnlyToPlayer( panel, player, "menu_deny" )
        return
    }
    EmitSoundOnEntity( panel, "lootVault_Access" )
    foreach ( entity other in GetEntArrayByScriptName( "@PANEL@" ) )
    {
        other.UnsetUsable()
        other.SetSkin( 0 )
    }
    foreach ( entity door in GetEntArrayByScriptName( "@DOOR@" ) )
    {
        if ( !IsDoor( door ) )
            continue
        if ( IsCodeDoor( door ) )
            door.SetDoorLocked( false )
        OpenDoor( door, player )
    }
}

void function ResourceMap_SetUpLab()
{
    foreach ( entity panel in GetEntArrayByScriptName( "@PANEL@" ) )
    {
        panel.SetSkin( 1 )
        panel.SetUsable()
        panel.SetUsableByGroup( "pilot" )
        panel.AddUsableValue( USABLE_CUSTOM_HINTS )
        AddCallback_OnUseEntity_ServerOnly( panel, ResourceMap_LabPanelUsed )
    }
    foreach ( entity door in GetEntArrayByScriptName( "@DOOR@" ) )
    {
        if ( !IsDoor( door ) )
            continue
        door.SetSkin( 1 )
        door.UnsetUsable()
        door.SetTakeDamageType( DAMAGE_NO )
        door.e.canBurn = false
        door.SetCanBeMeleed( false )
        if ( IsCodeDoor( door ) )
            door.SetDoorLocked( true )
    }
}
)SQ";
constexpr std::string_view lab_client = R"SQ(
string function ResourceMap_LabPanelText( entity panel )
{
    return ResourceMap_OpensLab( GetLocalViewPlayer() ) ? "%use% Open the lab doors" : "Only Caustic or Wattson can use this"
}

void function ResourceMap_LabPanelCreated( entity panel )
{
    if ( panel.GetScriptName() == "@PANEL@" )
        AddEntityCallback_GetUseEntOverrideText( panel, ResourceMap_LabPanelText )
}
)SQ";
void lab_script_output(const Document &document, const Catalog *catalog, std::map<std::string, std::string> &shipped_code,
                       std::map<std::string, std::string> &shipped_start)
{
    const GameplayPreset *door = nullptr, *panel = nullptr;
    for (const auto &p : zipline_gameplay_presets())
    {
        if (p.kind == GameplayKind::LabDoor)
            door = &p;
        else if (p.kind == GameplayKind::LabPanel)
            panel = &p;
    }
    if (!door || !panel || (catalog && catalog->literals.contains(panel->script)))
        return; // the game's own scripts set them up
    if (std::none_of(document.entities.begin(), document.entities.end(), [&](const Entity &e) {
            const auto name = e.property("script_name");
            return name == door->script || name == panel->script;
        }))
        return;
    const auto named = [&](std::string_view code) {
        std::string out(code);
        for (const auto &[mark, name] : {std::pair<std::string_view, std::string>{"@PANEL@", panel->script},
                                         std::pair<std::string_view, std::string>{"@DOOR@", door->script}})
            for (auto at = out.find(mark); at != out.npos; at = out.find(mark, at + name.size()))
                out.replace(at, mark.size(), name);
        return out;
    };
    shipped_code["SERVER"] += std::string(lab_shared) + named(lab_server);
    shipped_code["CLIENT"] += std::string(lab_shared) + named(lab_client);
    shipped_start["SERVER"] += "    AddCallback_EntitiesDidLoad( ResourceMap_SetUpLab )\n";
    shipped_start["CLIENT"] += "    AddCreateCallback( \"prop_dynamic\", ResourceMap_LabPanelCreated )\n";
}
