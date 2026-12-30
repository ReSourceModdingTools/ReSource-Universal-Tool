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
void trigger_script_output(const Document &document, std::map<std::string, std::string> &shipped_code,
                           std::map<std::string, std::string> &shipped_start)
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
