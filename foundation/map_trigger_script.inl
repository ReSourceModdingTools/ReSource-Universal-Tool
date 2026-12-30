// Server scripts for a map's triggers (map_scripts.inl includes this in its namespace, before compile()).
// Always: creates the triggers whose shape no entity file can hold (TriggerCompileInput::script_volumes).
// worldspawn _resource_log_triggers "1": the server console tells which triggers exist and every output they fire.
// Each class logs the outputs the entity schema lists for it, so new classes need nothing here.
constexpr std::string_view trigger_log_runtime = R"SQ(
void function ResourceMap_LogTrigger( string name, string className, vector origin, array<string> outputs )
{
    entity trigger
    foreach ( entity ent in GetEntArrayByClass_Expensive( className ) )
    {
        if ( Distance( ent.GetOrigin(), origin ) < 1.0 )
            trigger = ent
    }
    if ( !IsValid( trigger ) )
    {
        printt( "ReBuild trigger:", name, className, "MISSING at", origin )
        return
    }
    printt( "ReBuild trigger:", name, className, "found at", origin )
    table<string, float> last // some outputs fire every tick: 1 line per second is enough
    foreach ( string output in outputs )
    {
        if ( !trigger.HasOutput( output ) )
        {
            printt( "ReBuild trigger:", name, "has no output", output )
            continue
        }
        last[output] <- -1.0
        trigger.ConnectOutput( output, void function( entity self, entity activator, entity caller, var value ) : ( name, output, last )
        {
            if ( Time() - last[output] < 1.0 )
                return
            last[output] = Time()
            printt( "ReBuild trigger:", name, "fired", output, "by", activator, "value", value )
        } )
    }
}

void function ResourceMap_LogTriggerCallbacks( entity trigger, string name )
{
    trigger.SetEnterCallback( void function( entity self, entity ent ) : ( name )
    {
        printt( "ReBuild trigger:", name, "enter callback", ent )
    } )
    trigger.SetLeaveCallback( void function( entity self, entity ent ) : ( name )
    {
        printt( "ReBuild trigger:", name, "leave callback", ent )
    } )
}
)SQ";
// Named places (map_places.hpp). Where the mode runs the map zones of sh_map_zones.nut, that script shows the name and
// this one only adds the sound the mode gives no tier for. In every other mode this script tells the player's client
// itself, under the client's own rules: nothing while the HUD is hidden, and not again for the last 2 names.
constexpr std::string_view place_runtime = R"SQ(
table<entity, array<string> > s_resourceMapPlacesShown

void function ResourceMap_PlaceEntered( entity player, int zoneId, string name, int tier, bool zoneIsLive )
{
    if ( !IsValid( player ) || !player.IsPlayer() )
        return
    if ( !zoneIsLive )
        Remote_CallFunction_Replay( player, "SCB_OnPlayerEntersMapZone", zoneId, tier )
    if ( player.GetCinematicEventFlags() & (CE_FLAG_HIDE_MAIN_HUD | CE_FLAG_INTRO) )
        return
    if ( !( player in s_resourceMapPlacesShown ) )
        s_resourceMapPlacesShown[player] <- []
    array<string> shown = s_resourceMapPlacesShown[player]
    if ( shown.contains( name ) )
        return
    shown.append( name )
    if ( shown.len() > 2 )
        shown.remove( 0 )
    if ( tier < RESOURCE_MAP_PLACE_SOUND_TIER )
        return
    if ( zoneIsLive && MapZones_GetTierForZone( zoneId ) >= RESOURCE_MAP_PLACE_SOUND_TIER )
        return // the client plays it
    EmitSoundOnEntityOnlyToPlayer( player, player, RESOURCE_MAP_PLACE_SOUND )
}

void function ResourceMap_Place( string zone, string name, int tier )
{
    if ( MapZones_GetCount() == 0 )
        return // the mode has no map zones
    int zoneId = MapZones_GetZoneIdForTriggerName( zone )
    if ( zoneId < 0 )
        return
    bool zoneIsLive = MapZones_GetTierForZone( zoneId ) >= 0
    foreach ( entity trigger in GetEntArrayByClass_Expensive( "trigger_multiple" ) )
    {
        if ( GetEditorClass( trigger ) != "trigger_pve_zone" || !trigger.HasKey( "zone_name" ) )
            continue
        if ( trigger.GetValueForKey( "zone_name" ) != zone )
            continue
        trigger.ConnectOutput( "OnStartTouch", void function( entity self, entity activator, entity caller, var value ) : ( zoneId, name, tier, zoneIsLive )
        {
            ResourceMap_PlaceEntered( activator, zoneId, name, tier, zoneIsLive )
        } )
    }
}
)SQ";
void trigger_script_output(const Document &document, std::map<std::string, std::string> &shipped_code,
                           std::map<std::string, std::string> &shipped_start, std::string_view map,
                           std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    const auto &profile = rb_triggers::trigger_profile();
    bool log = false;
    Document triggers;
    triggers.next_id = document.next_id;
    for (const auto &e : document.entities)
    {
        const auto cls = e.property("classname");
        if (rb_is_world_class_s3(cls))
            log |= e.property(log_triggers_key) == "1";
        else if (find_trigger_class(cls))
            triggers.entities.push_back(e);
    }
    if (triggers.entities.empty())
        return;
    const auto places = plan_places(document, document.scripts, warnings);
    if (Document with_places; apply_places(triggers, places, with_places))
        triggers = std::move(with_places);
    // The build reports the findings of the same call for the entity files.
    bsp::TriggerCompileInput compiled;
    std::vector<std::pair<ObjectId, std::string>> reported;
    std::string error;
    if (!bsp::collect_trigger_volumes(triggers, compiled, error, &reported))
        fail("map triggers: " + error);
    const auto titles = volume_titles(document);
    std::string functions, starts;
    std::size_t index = 0;
    const auto start = [&](const std::string &body) {
        const auto function = "ResourceMap_Trigger" + std::to_string(index++);
        functions += "\nvoid function " + function + "()\n" + body;
        starts += "    AddCallback_EntitiesDidLoad( " + function + " )\n";
    };
    const auto name_of = [&](const bsp::TriggerVolume &volume) {
        if (const auto title = titles.find(volume.entity); title != titles.end())
            return title->second;
        const auto name = volume.properties.property("targetname");
        return name.empty() ? volume.properties.property("classname") + " " + std::to_string(volume.entity) : name;
    };
    const auto log_call = [&](const bsp::TriggerVolume &volume) {
        const auto cls = std::string(profile.compiled_class(volume.properties.property("classname")));
        std::string outputs;
        if (const auto *schema = rb_find_entity_s3(cls))
            for (const auto &field : schema->fields)
                if (field.is_output())
                    outputs += (outputs.empty() ? " " : ", ") + squirrel_string(std::string(field.name));
        return "    ResourceMap_LogTrigger( " + squirrel_string(name_of(volume)) + ", " + squirrel_string(cls) + ", " +
               vector_literal({volume.origin.x, volume.origin.y, volume.origin.z}) + ", [" + outputs + " ] )\n";
    };
    for (const auto &volume : compiled.script_volumes)
    {
        auto body = volume.script;
        if (log)
        {
            // server_script ends its block with the brace of the scope that holds `trigger`.
            body.erase(body.rfind('}'));
            body += "    ResourceMap_LogTriggerCallbacks( trigger, " + squirrel_string(name_of(volume)) + " )\n" +
                    log_call(volume) + "}\n";
        }
        start(body);
    }
    if (!places.places.empty())
    {
        shipped_code["SERVER"] += "\nconst int RESOURCE_MAP_PLACE_SOUND_TIER = " +
                                  std::to_string(profile.places.sound_from_tier) +
                                  "\nconst string RESOURCE_MAP_PLACE_SOUND = " +
                                  squirrel_string(std::string(profile.places.sound)) + "\n" + std::string(place_runtime);
        std::string calls;
        for (const auto &place : places.places)
            calls += "    ResourceMap_Place( " + squirrel_string(place.zone) + ", " + squirrel_string(place.name) + ", " +
                     std::to_string(place.tier) + " )\n";
        start("{\n" + calls + "}\n");
        if (!places.own_table)
            for (const auto realm : {"SERVER", "CLIENT"}) // both read their own copy of the table
                shipped_start[realm] += "    if ( MapZones_GetCount() == 0 )\n        " +
                                        std::string(profile.places.register_function) + "( $" +
                                        squirrel_string(place_table_name(std::string(map))) + " )\n";
    }
    if (log)
        for (const auto &volume : compiled.volumes)
        {
            const auto cls = volume.properties.property("classname");
            if (rb_triggers::base_trigger(cls) && !rb_triggers::client_class(cls))
                start("{\n" + log_call(volume) + "}\n");
        }
    if (starts.empty())
        return;
    shipped_code["SERVER"] += (log ? std::string(trigger_log_runtime) : std::string()) + functions;
    shipped_start["SERVER"] += starts;
}
