// Map script code for map music (the Map music preset: a marker whose rut_music_track names a setting of the player's
// music pack). The game's own firing range plays its music the same way, in gamemodes/survival/cl_gamemode_survival.nut
// (PlayFiringRangeMusicForPlayer): the event is the music pack's own, so it follows the music volume and no event name
// is written here. Included by map_scripts.inl before compile(), in its namespace; uses its literal helpers.
constexpr std::string_view music_functions = R"SQ(
void function ResourceMap_PlayMusic( entity player, string track )
{
    // Under the firing range playlist the game already plays its music itself.
    if ( !IsValid( player ) || IsFiringRangeGameMode() )
        return

    player.EndSignal( "OnDestroy" )

    ItemFlavor musicPack = GetMusicPackForPlayer( player )
    if ( !IsValid( player ) )
        return

    string desiredMusicTrack = GetGlobalSettingsString( ItemFlavor_GetAsset( musicPack ), track )
    if ( desiredMusicTrack != "" )
        EmitSoundOnEntity( player, desiredMusicTrack )
}
)SQ";
void music_script_output(const Document &document, std::map<std::string, std::string> &shipped_code,
                         std::map<std::string, std::string> &shipped_start)
{
    const GameplayPreset *music = nullptr;
    for (const auto &p : zipline_gameplay_presets())
        if (p.kind == GameplayKind::Music)
            music = &p;
    if (!music)
        return;
    std::set<std::string> tracks;
    for (const auto &e : document.entities)
    {
        if (e.property("script_name") != music->script)
            continue;
        const auto track = e.property("rut_music_track");
        const auto label = "Entity " + std::to_string(e.id) + " (map music) rut_music_track";
        if (track.empty())
            fail(label + " names no music pack setting");
        // A settings field name: letters, digits and underscores.
        if (!std::ranges::all_of(track, [](unsigned char c) { return std::isalnum(c) || c == '_'; }))
            fail(label + " \"" + track + "\" is not a music pack setting name");
        tracks.insert(track);
    }
    if (tracks.empty())
        return;
    shipped_code["CLIENT"] += std::string(music_functions);
    for (const auto &track : tracks)
        shipped_start["CLIENT"] += "    AddCreateCallback( \"player\", void function( entity player ) {\n        thread "
                                   "ResourceMap_PlayMusic( player, " +
                                   squirrel_string(track) + " )\n    } )\n";
}
