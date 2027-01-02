// Map script code for loot bins that name their own loot (rut_bin_loot: a loot group, rut_bin_count: how many items)
// and for bins with a lower compartment (rut_bin_lower_loot, rut_bin_lower_count, rut_bin_lower_passives: the passives
// whose owners can open it).
// Included by map_scripts.inl before compile(), in its namespace; uses its literal helpers.
constexpr std::string_view bin_functions = R"SQ(
void function ResourceMap_FillBin( vector origin, string lootGroup, int items )
{
    // The game fills every bin itself once the loot zones are known, replacing what is inside.
    if ( FlagExists( "Survival_LootZonesLoaded" ) )
        FlagWait( "Survival_LootZonesLoaded" )
    WaitFrame()
    entity nearest = null
    foreach ( entity bin in GetAllLootBins() )
    {
        if ( IsValid( bin ) && ( nearest == null || Distance( bin.GetOrigin(), origin ) < Distance( nearest.GetOrigin(), origin ) ) )
            nearest = bin
    }
    if ( nearest != null )
        RefreshLootBin( nearest, lootGroup, items )
}
)SQ";
// The Season 3 bin script (mp/sh_lootbin.gnut) has the lower compartment's open flag (eGradeFlags.IS_OPEN_SECRET), its
// loot mark (isSecretLoot) and where its loot lies, but nothing that opens it. This opens it, on both realms: the
// client needs the same answer to "can this player use the bin" to offer the prompt.
constexpr std::string_view lower_bin_shared = R"SQ(
struct ResourceLowerBin
{
    vector origin
    string lootGroup
    int items
    array<string> passives
}
struct
{
    array<ResourceLowerBin> placed
    table<entity, ResourceLowerBin> bins
    table<entity, bool functionref( entity, entity )> stockCanUse
#if SERVER
    table<entity, array<entity> > loot
#else
    table<entity, string functionref( entity )> stockText
#endif
} resourceLowerBins

void function ResourceMap_AddLowerBin( vector origin, string lootGroup, int items, array<string> passives )
{
    ResourceLowerBin lower
    lower.origin = origin
    lower.lootGroup = lootGroup
    lower.items = items
    lower.passives = passives
    resourceLowerBins.placed.append( lower )
}

// Links a spawned bin to the lower compartment placed inside its bounds. False when it has none.
bool function ResourceMap_LinkLowerBin( entity bin )
{
    foreach ( ResourceLowerBin lower in resourceLowerBins.placed )
    {
        if ( Distance( bin.GetOrigin(), lower.origin ) > Length( bin.GetBoundingMaxs() ) )
            continue
        resourceLowerBins.bins[ bin ] <- lower
        resourceLowerBins.stockCanUse[ bin ] <- bin.e.canUseEntityCallback
        ClearCallback_CanUseEntityCallback( bin )
        SetCallback_CanUseEntityCallback( bin, ResourceMap_CanUseLowerBin )
        return true
    }
    return false
}

bool function ResourceMap_OpensLowerBin( entity player, entity bin )
{
    if ( !IsValid( player ) || !player.IsPlayer() )
        return false
    foreach ( string passive in resourceLowerBins.bins[ bin ].passives )
    {
        if ( passive in ePassives && PlayerHasPassive( player, ePassives[ passive ] ) )
            return true
    }
    return false
}

// A bin somebody else already opened stays usable for a player who can open its lower compartment.
bool function ResourceMap_CanUseLowerBin( entity player, entity bin )
{
    bool functionref( entity, entity ) stock = resourceLowerBins.stockCanUse[ bin ]
    if ( stock == null || stock( player, bin ) )
        return true
    if ( !LootBin_IsOpen( bin ) || LootBin_IsBusy( bin ) || GradeFlagsHas( bin, eGradeFlags.IS_OPEN_SECRET ) )
        return false
    if ( player.GetWeaponDisableFlags() == WEAPON_DISABLE_FLAGS_ALL || Bleedout_IsBleedingOut( player ) )
        return false
    return ResourceMap_OpensLowerBin( player, bin )
}
)SQ";
constexpr std::string_view lower_bin_server = R"SQ(
void function ResourceMap_OpenLowerBin( entity bin )
{
    GradeFlagsSet( bin, eGradeFlags.IS_OPEN_SECRET )
    ResourceLowerBin lower = resourceLowerBins.bins[ bin ]
    array<string> refs
    foreach ( string ref in SURVIVAL_GetMultipleWeightedItemsFromGroup( lower.lootGroup, lower.items ) )
    {
        if ( SURVIVAL_Loot_IsRefValid( ref ) )
            refs.append( ref )
    }
    if ( refs.len() == 0 )
        Warning( "Supply bin lower compartment: loot group " + lower.lootGroup + " gave no items\n" )
    foreach ( int i, string ref in refs )
    {
        LootData data = SURVIVAL_Loot_GetLootDataByRef( ref )
        Point p = GetLootBinSpawnLocation( bin, i, refs.len() )
        // From the regular row to the lower one, as LootBin_SpawnAndSetupCompartmentLootInsideAsNecessary places it.
        vector origin = p.origin + RotateVector( <24, 0, -16>, bin.GetAngles() )
        vector angles = data.lootType == eLootType.AMMO ? AnglesCompose( p.angles, <0, 90, 0> ) : p.angles
        entity loot = SpawnGenericLoot( ref, origin, angles, data.countPerDrop )
        if ( !IsValid( loot ) )
            continue
        loot.RemoveFromAllRealms()
        loot.AddToOtherEntitysRealms( bin )
        SetItemSpawnSource( loot, eSpawnSource.LOOTBIN, bin )
        loot.e.isSecretLoot = true
        loot.SetParent( bin )
        resourceLowerBins.loot[ bin ].append( loot )
    }
}

// The game calls this once per filling, so a refilled bin gets its lower compartment back too.
void function ResourceMap_LowerBinOpened( entity player, entity bin, array<string> contents )
{
    if ( !( bin in resourceLowerBins.bins ) )
        return
    GradeFlagsClear( bin, eGradeFlags.IS_OPEN_SECRET )
    foreach ( entity loot in resourceLowerBins.loot[ bin ] )
    {
        if ( IsValid( loot ) && loot.GetParent() == bin )
            loot.Destroy()
    }
    resourceLowerBins.loot[ bin ].clear()
    if ( ResourceMap_OpensLowerBin( player, bin ) )
        ResourceMap_OpenLowerBin( bin )
}

void function ResourceMap_UseLowerBin( entity bin, entity player, int useInputFlags )
{
    if ( LootBin_OnUse( bin, player, useInputFlags ) || ( useInputFlags & USE_INPUT_DEFAULT ) == 0 )
        return
    if ( !LootBin_IsOpen( bin ) || LootBin_IsBusy( bin ) || GradeFlagsHas( bin, eGradeFlags.IS_OPEN_SECRET ) )
        return
    if ( !ResourceMap_OpensLowerBin( player, bin ) )
        return
    EmitSoundOnEntity( bin, SOUND_LOOT_BIN_OPEN )
    ResourceMap_OpenLowerBin( bin )
}

// Which openers this game really has: the passive must exist and a character must carry it.
void function ResourceMap_ReportLowerBinOpeners()
{
    array<string> seen
    foreach ( ResourceLowerBin lower in resourceLowerBins.placed )
    {
        foreach ( string passive in lower.passives )
        {
            if ( seen.contains( passive ) )
                continue
            seen.append( passive )
            string carriers = ""
            foreach ( ItemFlavor character in GetAllCharacters() )
            {
                asset ability = GetGlobalSettingsAsset( ItemFlavor_GetAsset( character ), "passive1" )
                if ( ability != $"" && GetGlobalSettingsString( ability, "passiveScriptRef" ) == passive )
                    carriers += " " + ItemFlavor_GetHumanReadableRef( character )
            }
            if ( !( passive in ePassives ) )
                printt( "Supply bin lower compartment: skipped " + passive + ", this game has no such passive" )
            else if ( carriers == "" )
                printt( "Supply bin lower compartment: skipped " + passive + ", no character carries it" )
            else
                printt( "Supply bin lower compartment: " + passive + " opens it, carried by" + carriers )
        }
    }
}

void function ResourceMap_LinkLowerBins_Thread()
{
    // The game sets a placed bin up when the entities have loaded; its own use handler is there after that.
    WaitFrame()
    foreach ( entity bin in GetAllLootBins() )
    {
        if ( !IsValid( bin ) || !ResourceMap_LinkLowerBin( bin ) )
            continue
        resourceLowerBins.loot[ bin ] <- []
        // The game's handler plays the opening again on an open bin. ResourceMap_UseLowerBin opens a closed bin
        // through the game's LootBin_OnUse, which does not.
        bin.e.onUseEntityCallbacks.clear()
        AddCallback_OnUseEntity( bin, ResourceMap_UseLowerBin )
    }
    ResourceMap_ReportLowerBinOpeners()
}

void function ResourceMap_LinkLowerBins()
{
    thread ResourceMap_LinkLowerBins_Thread()
}
)SQ";
constexpr std::string_view lower_bin_client = R"SQ(
string function ResourceMap_LowerBinText( entity bin )
{
    if ( LootBin_IsOpen( bin ) && ResourceMap_CanUseLowerBin( GetLocalViewPlayer(), bin ) )
        return "#SURVIVAL_LOOTBIN_OPEN"
    string functionref( entity ) stock = resourceLowerBins.stockText[ bin ]
    return stock == null ? "" : stock( bin )
}

void function ResourceMap_LowerBinCreated_Thread( entity bin )
{
    bin.EndSignal( "OnDestroy" )
    // After the game's own create callback for the bin, whichever of the 2 runs first.
    WaitFrame()
    if ( !GetAllLootBins().contains( bin ) || !ResourceMap_LinkLowerBin( bin ) )
        return
    resourceLowerBins.stockText[ bin ] <- bin.e.entTextOverrideCallback
    bin.e.entTextOverrideCallback = ResourceMap_LowerBinText
}

void function ResourceMap_LowerBinCreated( entity bin )
{
    thread ResourceMap_LowerBinCreated_Thread( bin )
}
)SQ";
// A bin's own key, else its preset's, so bins placed before the preset had the key get it too.
std::string bin_option(const Entity &e, const GameplayPreset *preset, std::string_view key)
{
    if (const auto own = e.property(key); !own.empty() || !preset)
        return own;
    for (const auto &[k, v] : preset->properties)
        if (k == key)
            return v;
    return {};
}
void lower_bin_script_output(const Document &document, const Catalog *catalog,
                             std::map<std::string, std::string> &shipped_code,
                             std::map<std::string, std::string> &shipped_start)
{
    std::string calls;
    for (const auto &e : document.entities)
    {
        const auto *preset = identify_zipline_gameplay(e);
        const auto group = bin_option(e, preset, "rut_bin_lower_loot");
        if (group.empty())
            continue;
        const auto label = "Entity " + std::to_string(e.id) + " (loot bin) ";
        const double items = numbers(bin_option(e, preset, "rut_bin_lower_count"), 1, label + "rut_bin_lower_count")[0];
        if (items < 0 || items != std::floor(items))
            fail(label + "rut_bin_lower_count must be a whole number, 0 for no lower compartment");
        if (items == 0)
            continue;
        std::istringstream words(bin_option(e, preset, "rut_bin_lower_passives"));
        std::string passives;
        for (std::string word; words >> word;)
            passives += (passives.empty() ? "" : ", ") + squirrel_string(word);
        if (passives.empty())
            fail(label + "rut_bin_lower_passives names no passive, so nobody could open the lower compartment");
        const auto at = e.origin();
        calls += "    ResourceMap_AddLowerBin( " + vector_literal({at.x, at.y, at.z}) + ", " + squirrel_string(group) +
                 ", " + std::to_string(static_cast<long long>(items)) + ", [ " + passives + " ] )\n";
    }
    if (calls.empty())
        return;
    std::string server(lower_bin_server);
    // The mark is for the game's own readers of it (Loba's shop). A game without them has no such entity member.
    constexpr std::string_view mark = "        loot.e.isSecretLoot = true\n";
    if (catalog && !catalog->words.contains("isSecretLoot"))
        server.erase(server.find(mark), mark.size());
    shipped_code["SERVER"] += std::string(lower_bin_shared) + server;
    shipped_code["CLIENT"] += std::string(lower_bin_shared) + std::string(lower_bin_client);
    shipped_start["SERVER"] += calls + "    Survival_AddCallback_OnLootbinOpened( ResourceMap_LowerBinOpened )\n"
                                       "    AddCallback_EntitiesDidLoad( ResourceMap_LinkLowerBins )\n";
    shipped_start["CLIENT"] += calls + "    AddCreateCallback( \"prop_dynamic\", ResourceMap_LowerBinCreated )\n";
}
void bin_script_output(const Document &document, std::map<std::string, std::string> &shipped_code,
                       std::map<std::string, std::string> &shipped_start)
{
    std::string calls;
    for (const auto &e : document.entities)
    {
        const auto group = e.property("rut_bin_loot");
        if (group.empty())
            continue;
        const auto label = "Entity " + std::to_string(e.id) + " (loot bin) rut_bin_count";
        const double items = numbers(e.property("rut_bin_count"), 1, label)[0];
        if (items < 1 || items != std::floor(items))
            fail(label + " must be a whole number of 1 or more");
        const auto at = e.origin();
        calls += "    thread ResourceMap_FillBin( " + vector_literal({at.x, at.y, at.z}) + ", " + squirrel_string(group) +
                 ", " + std::to_string(static_cast<long long>(items)) + " )\n";
    }
    if (calls.empty())
        return;
    shipped_code["SERVER"] += std::string(bin_functions) + "\nvoid function ResourceMap_FillBins()\n{\n" + calls + "}\n";
    shipped_start["SERVER"] += "    AddCallback_EntitiesDidLoad( ResourceMap_FillBins )\n";
}
