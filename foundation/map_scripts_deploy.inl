// Arrivals that come again (drop pod, dropship, flyer and any scene with a loop), started by a button beside them or by
// themselves. Data: profiles/rebuild/deploy.json, a scene's own loop, and the deploy keys of the entity it arrives at.
constexpr std::string_view deploy_runtime = R"SQ(
void function ResourceDeploy_Pause( float delay )
{
    if ( delay > 0.0 )
        wait delay
    else
        WaitFrame()
}

// The pause starts when the arrival has ended.
void function ResourceDeploy_Repeat( void functionref() arrive, float delay )
{
    while ( true )
    {
        waitthread arrive()
        ResourceDeploy_Pause( delay )
    }
}

// Nothing arrives until a player presses the button. It takes no press and shows no prompt until the next can start.
void function ResourceDeploy_Button( void functionref() arrive, float delay, asset model, vector origin, vector angles, string prompt, string sound )
{
    entity button = CreatePropDynamic( model, origin, angles, SOLID_VPHYSICS )
    button.EndSignal( "OnDestroy" )
    AddCallback_OnUseEntity( button, void function( entity ent, entity player, int input ) : ( sound )
    {
        if ( ( input & USE_INPUT_DEFAULT ) == 0 )
            return
        ent.UnsetUsable()
        if ( sound != "" )
            EmitSoundOnEntityOnlyToPlayer( ent, player, sound )
        ent.Signal( "ResourceDeploy_Pressed" )
    } )
    while ( true )
    {
        button.SetUsable()
        button.SetUsableByGroup( "pilot" )
        button.SetUsePrompts( prompt, prompt )
        button.WaitSignal( "ResourceDeploy_Pressed" )
        waitthread arrive()
        ResourceDeploy_Pause( delay )
    }
}
)SQ";
const rapidjson::Value *deploy_profile()
{
    const auto *root = rb_profile_json("rebuild/deploy.json");
    return root && rb_profile::text(*root, "schema") == "resource-deploy-v1" ? root : nullptr;
}
std::vector<double> deploy_button_place()
{
    std::vector<double> out;
    if (const auto *at = rb_profile::member(rb_profile::member(deploy_profile(), "button"), "at"); at && at->IsArray())
        for (const auto &v : at->GetArray())
            if (v.IsNumber())
                out.push_back(v.GetDouble());
    out.resize(3);
    return out;
}
constexpr std::string_view scripted_prop_key = "rb_scripted_prop"; // map_scripts_npcnav.inl
std::optional<DeployNode> deploy_prop(const std::string &kind)
{
    const auto *prop = rb_profile::member(rb_profile::member(deploy_profile(), "props"), kind.c_str());
    if (!prop)
        return {};
    return DeployNode{std::string(rb_profile::text(*prop, "title")), std::string(rb_profile::text(*prop, "trigger")),
                      rb_profile::real(*prop, "delay", 0), deploy_button_place()};
}
// The model a scene script gives a character (its variable, up to the bracket of the call); empty when it has none.
std::string first_model(const std::string &text, const std::string &call)
{
    const auto at = text.find(call);
    const auto end = at == text.npos ? at : text.find('"', at + call.size());
    return end == text.npos ? std::string() : text.substr(at + call.size(), end - at - call.size());
}
// Characters the current export leaves open keep the model they have in the earlier one.
void keep_scene_models(std::string &text, const std::string &earlier)
{
    constexpr std::string_view sets = ".SetValueForModelKey( $\"";
    for (std::size_t at = 0; (at = text.find(std::string(sets) + std::string(scene_role_prefix), at)) != text.npos;)
    {
        const auto name = text.find_last_of("\t \n", at) + 1; // file.e_<character>
        const auto call = text.substr(name, at - name) + std::string(sets);
        const auto role = first_model(text, call), kept = first_model(earlier, call);
        at += sets.size();
        if (kept.empty() || kept.starts_with(scene_role_prefix))
            continue;
        const auto what = "$\"" + role + "\"", with = "$\"" + kept + "\"";
        for (std::size_t i = 0; (i = text.find(what, i)) != text.npos; i += with.size())
            text.replace(i, what.size(), with);
        at = 0;
    }
}
// The current export of a scene whose unedited earlier export this is; empty for any other script.
std::string current_export(const MapScript &s)
{
    const auto *old = rb_profile::member(deploy_profile(), "superseded");
    if (!old || !old->IsObject() || s.text.find("global function RutSeq_") == s.text.npos)
        return {};
    std::string hash;
    for (const auto &row : old->GetObject())
    {
        if (!row.value.IsArray())
            continue;
        if (hash.empty())
        {
            auto text = s.text;
            std::erase(text, '\r');
            hash = sha256_hex({reinterpret_cast<const std::uint8_t *>(text.data()), text.size()});
        }
        const auto hashes = rb_profile::strings(&row.value);
        if (std::find(hashes.begin(), hashes.end(), hash) == hashes.end())
            continue;
        std::ifstream file(rb_profile_path("rebuild/sequences/" + std::string(row.name.GetString()) + ".nut"),
                           std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(file)), {});
        std::erase(text, '\r');
        keep_scene_models(text, s.text);
        return text;
    }
    return {};
}
bool deploy_keys_set(const Entity &e)
{
    return !e.property(deploy_trigger_key).empty() || !e.property(deploy_delay_key).empty() ||
           !e.property(deploy_button_key).empty();
}
struct DeployOutput
{
    std::string code;                // arrivals and drivers
    std::vector<Entity> panels;      // carriers of the buttons' world RUIs, not shipped
    std::set<std::string> models;    // to precache
    bool used{};
};
// The call that runs `arrive` (a function that returns when 1 arrival has ended) as the node's keys say. It never returns.
std::string deploy_call(DeployOutput &out, const Entity &node, const DeployNode &defaults, const std::string &arrive)
{
    const auto label = "Entity " + std::to_string(node.id) + " ";
    const auto setting = [&](std::string_view key, std::size_t count, const std::vector<double> &fallback) {
        const auto value = node.property(key);
        return value.empty() ? fallback : numbers(value, count, label + std::string(key));
    };
    const auto placed = [&](const char *key) { return setting(key, 3, {0, 0, 0}); };
    const auto chosen = node.property(deploy_trigger_key);
    const auto trigger = chosen.empty() ? defaults.trigger : chosen;
    const auto choices = deploy_triggers();
    if (std::none_of(choices.begin(), choices.end(), [&](const auto &c) { return c.first == trigger; }))
        fail(label + std::string(deploy_trigger_key) + " \"" + trigger + "\" is not a way to start an arrival");
    const auto delay = setting(deploy_delay_key, 1, {defaults.delay})[0];
    if (!(delay >= 0))
        fail(label + std::string(deploy_delay_key) + " must be 0 seconds or more");
    out.used = true;
    if (trigger != "button")
        return "ResourceDeploy_Repeat( " + arrive + ", " + number(delay) + " )";

    const auto *button = rb_profile::member(deploy_profile(), "button");
    const auto *panel = rb_profile::member(button, "panel");
    const auto *args = rb_profile::member(panel, "args");
    if (!panel || !args || !args->IsObject() || rb_profile::text(*button, "model").empty())
        fail("foundation/profiles/rebuild/deploy.json has no button");
    const auto titled = [&](std::string text) {
        constexpr std::string_view slot = "{title}";
        for (std::size_t at = 0; (at = text.find(slot, at)) != text.npos; at += defaults.title.size())
            text.replace(at, slot.size(), defaults.title);
        return text;
    };
    const auto joined = [](const std::vector<double> &v) {
        std::string text;
        for (const auto n : v)
            text += (text.empty() ? "" : " ") + number(n);
        return text;
    };
    constexpr double degrees = 180 / 3.14159265358979323846;
    const auto base = placed("origin"), turned = placed("angles");
    const auto at = setting(deploy_button_key, 3, defaults.button);
    const double yaw = turned[1] / degrees;
    const double x = at[0] * std::cos(yaw) - at[1] * std::sin(yaw), y = at[0] * std::sin(yaw) + at[1] * std::cos(yaw);
    const std::vector<double> origin{base[0] + x, base[1] + y, base[2] + at[2]};
    // The player stands on the far side of the button and looks over it at the arrival.
    const double look = x == 0 && y == 0 ? turned[1] : std::atan2(-y, -x) * degrees;
    const std::vector<double> angles{0, look + 180 - rb_profile::real(*button, "front_yaw", 0), 0};
    const std::string model(rb_profile::text(*button, "model"));
    out.models.insert(model);

    Entity carrier;
    carrier.id = node.id;
    carrier.set_property("classname", "info_target");
    carrier.set_property("origin", joined({origin[0], origin[1], origin[2] + rb_profile::real(*panel, "lift", 0)}));
    carrier.set_property("angles", joined({0, look, 0}));
    carrier.set_property(std::string(world_rui_key), std::string(rb_profile::text(*panel, "rui")));
    carrier.set_property(std::string(world_rui_size_key),
                         joined({rb_profile::real(*panel, "width", 0), rb_profile::real(*panel, "height", 0)}));
    for (const auto &arg : args->GetObject())
        carrier.set_property(std::string(world_rui_arg_prefix) + arg.name.GetString(),
                             titled(std::string(rb_profile::text(arg.value))));
    out.panels.push_back(std::move(carrier));
    return "ResourceDeploy_Button( " + arrive + ", " + number(delay) + ", $" + squirrel_string(model) + ", " +
           vector_literal(origin) + ", " + vector_literal(angles) + ", " +
           squirrel_string(titled(std::string(rb_profile::text(*button, "prompt")))) + ", " +
           squirrel_string(std::string(rb_profile::text(*button, "sound"))) + " )";
}
