// Signals and flags of the map: every name its entities, scripts and animations use is registered when the map starts.
// Included by formats/map_scripts.inl. Where names are found: foundation/profiles/rebuild/map-script-names.json.
namespace
{
const rapidjson::Value &script_name_rules()
{
    const auto *root = rb_profile_json("rebuild/map-script-names.json");
    if (!root)
        fail("profiles/rebuild/map-script-names.json is missing or not valid");
    return *root;
}
std::vector<std::string> split_names(std::string_view text, std::string_view separators)
{
    std::vector<std::string> out;
    for (std::size_t at = 0; (at = text.find_first_not_of(separators, at)) != text.npos;)
    {
        const auto end = std::min(text.find_first_of(separators, at), text.size());
        out.emplace_back(text.substr(at, end - at));
        at = end;
    }
    return out;
}
// Every string literal of a script with the function it is passed to, outside comments. whole: the literal is not joined
// to another value. more: another argument follows it.
template <class Fn> void each_literal(std::string_view text, Fn &&fn)
{
    std::vector<std::string_view> open; // callee of each open bracket
    std::string_view word;
    char before = '\0';
    const auto skip = [&](std::size_t i) { // over spaces and comments
        while (i < text.size())
            if (std::isspace(static_cast<unsigned char>(text[i])))
                ++i;
            else if (text.substr(i, 2) == "//")
                i = std::min(text.find('\n', i), text.size());
            else if (text.substr(i, 2) == "/*")
                i = std::min(text.find("*/", i + 2), text.size() - 2) + 2;
            else
                break;
        return i;
    };
    for (std::size_t i = skip(0); i < text.size(); i = skip(i))
    {
        const char c = text[i];
        if (c == '"')
        {
            std::string value;
            for (++i; i < text.size() && text[i] != '"'; ++i)
                value += text[i] == '\\' && i + 1 < text.size() ? text[++i] : text[i];
            i = skip(std::min(i + 1, text.size()));
            const char after = i < text.size() ? text[i] : '\0';
            fn(open.empty() ? std::string_view{} : open.back(), value, before != '+' && after != '+', after == ',');
            before = '"';
            word = {};
        }
        else if (std::isalnum(static_cast<unsigned char>(c)) || c == '_')
        {
            const auto from = i;
            while (i < text.size() && (std::isalnum(static_cast<unsigned char>(text[i])) || text[i] == '_'))
                ++i;
            word = text.substr(from, i - from);
            before = 'a';
        }
        else
        {
            if (c == '(' || c == '[' || c == '{')
                open.push_back(c == '(' ? word : std::string_view{});
            else if ((c == ')' || c == ']' || c == '}') && !open.empty())
                open.pop_back();
            word = {};
            before = c;
            ++i;
        }
    }
}
struct RealmNames
{
    std::set<std::string> signals;
    std::map<std::string, bool> flags; // name, starts on
    void add(std::string_view kind, const std::string &name, bool on = false)
    {
        if (!valid_script_name(name))
            return;
        if (kind == "signal")
            signals.insert(name);
        else
            flags[name] |= on;
    }
};
struct MapNames
{
    RealmNames server, client;
    std::set<std::string> server_own, client_own; // flags a script creates with its own start value
    bool empty() const
    {
        return server.signals.empty() && server.flags.empty() && client.signals.empty() && client.flags.empty();
    }
    void add_script(std::string_view realm, std::string_view text)
    {
        const auto &rules = script_name_rules();
        std::map<std::string, std::string, std::less<>> kinds; // function, kind
        if (const auto *calls = rb_profile::member(&rules, "calls"); calls && calls->IsArray())
            for (const auto &call : calls->GetArray())
                for (auto &function : rb_profile::strings(rb_profile::member(&call, "functions")))
                    kinds.emplace(std::move(function), rb_profile::text(call, "kind"));
        const auto init = rb_profile::text(rules, "flag_init"), exists = rb_profile::text(rules, "flag_exists");
        // A script that asks whether a flag exists does without it: created here, nobody would ever set it.
        std::set<std::string> optional;
        each_literal(text, [&](std::string_view callee, const std::string &value, bool whole, bool) {
            if (whole && callee == exists)
                optional.insert(value);
        });
        each_literal(text, [&](std::string_view callee, const std::string &value, bool whole, bool more) {
            if (!whole)
                return;
            if (callee == init && more)
            {
                if (has_server(realm))
                    server_own.insert(value);
                if (has_client(realm))
                    client_own.insert(value);
            }
            const auto kind = kinds.find(callee);
            if (kind == kinds.end() || (kind->second == "flag" && optional.contains(value)))
                return;
            if (has_server(realm))
                server.add(kind->second, value);
            if (has_client(realm))
                client.add(kind->second, value);
        });
    }
};
MapNames map_names(const Document &document)
{
    const auto &rules = script_name_rules();
    MapNames out;
    const auto separators = rb_profile::text(rules, "entity_separators");
    const auto client_classes = rb_profile::strings(rb_profile::member(&rules, "client_classes"));
    struct Key
    {
        std::string name, kind;
        bool on;
    };
    std::vector<Key> keys;
    if (const auto *list = rb_profile::member(&rules, "entity_keys"); list && list->IsArray())
        for (const auto &rule : list->GetArray())
        {
            const auto *on = rb_profile::member(&rule, "on");
            for (auto &name : rb_profile::strings(rb_profile::member(&rule, "keys")))
                keys.push_back({std::move(name), std::string(rb_profile::text(rule, "kind")),
                                on && on->IsBool() && on->GetBool()});
        }
    for (const auto &e : document.entities)
    {
        const bool client =
            std::find(client_classes.begin(), client_classes.end(), e.property("classname")) != client_classes.end();
        for (const auto &[key, value] : e.properties)
        {
            if (key.starts_with(event_name_prefix))
            {
                // "<realm> <kind> <name>", written by store_event_names.
                const auto first = value.find(' '), second = first == value.npos ? first : value.find(' ', first + 1);
                if (second == value.npos)
                    continue;
                auto &realm = has_client(std::string_view(value).substr(0, first)) ? out.client : out.server;
                realm.add(std::string_view(value).substr(first + 1, second - first - 1), value.substr(second + 1));
                continue;
            }
            for (const auto &k : keys)
                if (k.name == key)
                    for (const auto &name : split_names(value, separators))
                        (client ? out.client : out.server).add(k.kind, name, k.on);
        }
    }
    for (const auto &s : document.scripts)
        out.add_script(s.realm, s.text);
    return out;
}
constexpr std::string_view register_signal_function = "ResourceMap_RegisterSignal";
// The game may have registered a signal already, and only it knows.
std::string register_signal_code()
{
    return "void function " + std::string(register_signal_function) +
           "( string name )\n{\n    if ( !IsValidSignal( name ) )\n        RegisterSignal( name )\n}\n\n";
}
std::string signal_lines(const RealmNames &names)
{
    std::string out;
    for (const auto &name : names.signals)
        out += "    " + std::string(register_signal_function) + "( " + squirrel_string(name) + " )\n";
    return out;
}
// FlagInit keeps a flag that exists, so these lines come after everything that creates flags with a start value.
std::string flag_lines(const RealmNames &names, const std::set<std::string> &own)
{
    std::string out;
    for (const auto &[name, on] : names.flags)
        if (!own.contains(name))
            out += "    FlagInit( " + squirrel_string(name) + (on ? ", true" : "") + " )\n";
    return out;
}
} // namespace
bool valid_script_name(std::string_view name)
{
    return !name.empty() && std::none_of(name.begin(), name.end(), [](unsigned char c) { return c <= ' ' || c == '"'; });
}
std::vector<EventName> event_names(std::string_view options)
{
    const auto &rules = script_name_rules();
    std::vector<EventName> out;
    const auto words = split_names(options, rb_profile::text(rules, "event_separator"));
    if (words.size() < 2)
        return out;
    if (const auto *events = rb_profile::member(&rules, "events"); events && events->IsArray())
        for (const auto &rule : events->GetArray())
            if (rb_profile::text(rule, "token") == words[0])
                for (const auto &realm : rb_profile::strings(rb_profile::member(&rule, "realms")))
                    out.push_back({realm, std::string(rb_profile::text(rule, "kind")), words[1]});
    return out;
}
bool store_event_names(Entity &world, const std::set<EventName> &names)
{
    const auto before = world.properties;
    std::erase_if(world.properties, [](const auto &p) { return p.first.starts_with(event_name_prefix); });
    std::size_t index = 0;
    for (const auto &n : names)
        world.set_property(std::string(event_name_prefix) + std::to_string(index++), n.realm + " " + n.kind + " " + n.name);
    return world.properties != before;
}
bool store_packed_models(Entity &world, const std::map<std::string, std::string> &models)
{
    const auto before = world.properties;
    std::erase_if(world.properties, [](const auto &p) { return p.first.starts_with(packed_model_prefix); });
    std::size_t index = 0;
    for (const auto &[original, packed] : models)
        world.set_property(std::string(packed_model_prefix) + std::to_string(index++), original + " " + packed);
    return world.properties != before;
}
std::set<std::string> scene_models(const Document &document)
{
    std::set<std::string> out;
    for (const auto &s : document.scripts)
    {
        auto now = s;
        if (auto text = current_export(s); !text.empty())
            now.text = std::move(text);
        if (const auto scene = scene_script(now))
            out.insert(scene->models.begin(), scene->models.end());
    }
    return out;
}
std::set<std::string> plain_script_models(const Document &document)
{
    std::set<std::string> out;
    for (const auto &s : document.scripts)
        if (!scene_script(s))
            for (auto &literal : script_literals(s.text))
                if (lower(literal).ends_with(".rmdl"))
                    out.insert(literal);
    return out;
}
// The document with the packed names in its scene scripts and without the keys that carried them; nothing without keys.
static std::optional<Document> with_packed_models(const Document &document)
{
    std::map<std::string, std::string> models;
    for (const auto &e : document.entities)
        for (const auto &[key, value] : e.properties)
            if (key.starts_with(packed_model_prefix))
                if (const auto space = value.rfind(' '); space != value.npos)
                    models.emplace(value.substr(0, space), value.substr(space + 1));
    if (models.empty())
        return {};
    auto out = document;
    for (auto &e : out.entities)
        std::erase_if(e.properties, [](const auto &p) { return p.first.starts_with(packed_model_prefix); });
    constexpr std::string_view asset = "$\"";
    for (auto &s : out.scripts)
    {
        if (!scene_script(s))
            continue;
        for (std::size_t at = 0; (at = s.text.find(asset, at)) != s.text.npos;)
        {
            at += asset.size();
            const auto end = s.text.find('"', at);
            if (end == s.text.npos)
                break;
            auto name = lower(s.text.substr(at, end - at));
            std::replace(name.begin(), name.end(), '\\', '/');
            if (const auto packed = models.find(name); packed != models.end())
            {
                s.text.replace(at, end - at, packed->second);
                at += packed->second.size() + 1;
            }
            else
                at = end + 1;
        }
    }
    return out;
}
std::set<std::string> script_literals(std::string_view text)
{
    std::set<std::string> out;
    each_literal(text, [&](std::string_view, const std::string &value, bool, bool) { out.insert(value); });
    return out;
}
static void test_script_names()
{
    const auto check = [](bool ok, const char *what) {
        if (!ok)
            fail(std::string("script names: ") + what);
    };
    Document d;
    Entity world;
    world.id = d.next_id++;
    world.set_property("classname", "worldspawn");
    std::set<EventName> found;
    for (const char *options : {"signal:from_anim", "flagset:anim_flag", "other:thing", "signal", "signal:with:parm"})
        for (auto &n : event_names(options))
            found.insert(std::move(n));
    check(found.size() == 5, "animation events are not read");
    check(store_event_names(world, found) && !store_event_names(world, found), "event names are not kept once");
    d.entities.push_back(world);
    const auto text = [&] {
        for (const auto &file : compile(d, "mp_names_test", nullptr))
            if (file.path.ends_with("_resource.gnut"))
                return file.text;
        return std::string();
    };
    const auto count = [](const std::string &all, std::string_view what) {
        std::size_t n = 0;
        for (std::size_t at = 0; (at = all.find(what, at)) != all.npos; at += what.size())
            ++n;
        return n;
    };
    auto made = text();
    check(count(made, "ResourceMap_RegisterSignal( \"from_anim\" )") == 2, "a signal of an animation is not registered");
    check(count(made, "FlagInit( \"anim_flag\" )") == 1, "a flag of an animation is not created");
    Entity trigger;
    trigger.id = d.next_id++;
    trigger.set_property("classname", "trigger_multiple");
    trigger.set_property("scr_flagTrueAll", "gate_a gate_b");
    trigger.set_property("scr_flagSet", "act_a,own_flag");
    trigger.set_property("switchtrack_flag", "track");
    d.entities.push_back(trigger);
    d.scripts.push_back({"mine.nut", "SERVER",
                         "void function Mine( entity ent )\n{\n\t/* FlagInit( \"gate_a\", true ) */\n"
                         "\tFlagInit( \"own_flag\", true )\n\tent.EndSignal( \"mine_a\", \"mine_b\" )\n"
                         "\tent.Signal( \"mine_c\", { parm = \"not_a_signal\" } )\n\tent.Signal( \"part\" + 1 )\n"
                         "\tif ( FlagExists( \"maybe\" ) )\n\t\tFlagWait( \"maybe\" )\n}\n",
                         false});
    made = text();
    for (const char *line : {"FlagInit( \"gate_a\" )", "FlagInit( \"gate_b\" )", "FlagInit( \"act_a\" )",
                             "FlagInit( \"track\", true )", "RegisterSignal( \"mine_a\" )", "RegisterSignal( \"mine_b\" )",
                             "RegisterSignal( \"mine_c\" )"})
        check(count(made, line) == 1, "a name of an entity or a script is missing");
    check(!count(made, "own_flag") && !count(made, "not_a_signal") && !count(made, "\"part\"") &&
              !count(made, "maybe"),
          "a name is registered that should not be");
    // A scene names the packed copy of a model; another script keeps the name it was written with.
    const std::string original = "mdl/a/b.rmdl", packed = "mdl/mrvn/b.rmdl";
    d.scripts.push_back({"scene.nut", "SERVER",
                         "global function RutSeq_packed_Init\nvoid function RutSeq_packed_Init()\n{\n"
                         "\tPrecacheModel( $\"mdl/a/b.rmdl\" )\n\tPrecacheModel( $\"mdl/a/c.rmdl\" )\n}\n",
                         false});
    d.scripts.push_back({"other.nut", "SERVER", "void function Other()\n{\n\tPrecacheModel( $\"mdl/a/b.rmdl\" )\n}\n",
                         false});
    check(scene_models(d) == std::set<std::string>{original, "mdl/a/c.rmdl"}, "the models of a scene are not read");
    check(plain_script_models(d) == std::set<std::string>{original}, "the models of a script that is no scene are not read");
    auto &keys = d.entities.front();
    check(store_packed_models(keys, {{original, packed}}) && !store_packed_models(keys, {{original, packed}}),
          "packed models are not kept once");
    const auto named = with_packed_models(d);
    check(named && !with_packed_models(*named), "the keys of packed models stay in the document");
    const auto &scene = named->scripts[named->scripts.size() - 2].text;
    check(count(scene, packed) == 1 && !count(scene, original) && count(scene, "mdl/a/c.rmdl") == 1,
          "a scene does not name the packed model");
    check(count(named->scripts.back().text, original) == 1, "a script that is no scene is changed");
}
