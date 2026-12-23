// World RUI script code for map_scripts.inl (keys: formats/map_scripts.hpp). Included inside rsr::map::scripts.
// Shipped callers followed: client/cl_utility.gnut (planes, UpdatePos), cl_mapspawn.gnut and sh_dev_utility.nut
// (CreateSphere, UpdateSphereArcs, RuiCreateNested), cl_survival_loot.nut (SetParent), cl_data_knife.gnut (WaitFrame loop).
namespace
{
struct RuiValue
{
    std::string type, value; // Squirrel expression
};
RuiValue rui_value(const std::string &name, const std::string &text, const std::string &label)
{
    if (!identifier(name))
        fail(label + " world RUI argument \"" + name + "\" is not an identifier");
    const auto colon = text.find(':');
    if (colon == text.npos)
        fail(label + " world RUI argument \"" + name + "\" needs <type>:<value>");
    const auto type = text.substr(0, colon), v = text.substr(colon + 1);
    if (type == "string")
        return {type, squirrel_string(v)};
    if (type == "float")
        return {type, number(numbers(v, 1, name)[0])};
    if (type == "int")
        return {type, std::to_string(std::llround(numbers(v, 1, name)[0]))};
    if (type == "bool")
        return {type, v == "1" || v == "true" ? "true" : "false"};
    if (type == "float3")
        return {type, vector_literal(numbers(v, 3, name))};
    if (type == "float2")
    {
        auto pair = numbers(v, 2, name);
        pair.push_back(0);
        return {type, vector_literal(pair)};
    }
    if (type == "gametime")
        return {type, "Time() + " + number(numbers(v, 1, name)[0])};
    if (type == "color")
    {
        const auto c = numbers(v, 4, name);
        return {type, vector_literal(c) + ", " + number(c[3])};
    }
    if (type == "image")
    {
        if (v.find('"') != v.npos || v.find('\\') != v.npos)
            fail(label + " world RUI image \"" + v + "\" is not an asset path");
        return {type, "$" + squirrel_string(v)};
    }
    fail(label + " world RUI argument \"" + name + "\" has unsupported type \"" + type + "\"");
}
std::string rui_argument(const std::string &rui, const std::string &name, const std::string &text, const std::string &label)
{
    static const std::map<std::string, std::string> setters{
        {"string", "RuiSetString"}, {"float", "RuiSetFloat"},   {"int", "RuiSetInt"},
        {"bool", "RuiSetBool"},     {"float3", "RuiSetFloat3"}, {"float2", "RuiSetFloat2"},
        {"image", "RuiSetImage"},   {"color", "RuiSetColorAlpha"}, {"gametime", "RuiSetGameTime"}};
    const auto v = rui_value(name, text, label);
    return setters.at(v.type) + "( " + rui + ", " + squirrel_string(name) + ", " + v.value + " )";
}
std::map<std::string, std::string> prefixed(const Entity &e, std::string_view prefix)
{
    std::map<std::string, std::string> out;
    for (const auto &[key, value] : e.properties)
        if (key.starts_with(prefix))
            out[key.substr(prefix.size())] = value;
    return out;
}
std::string asset_literal(const std::string &asset, const std::string &label)
{
    if (asset.empty() || asset.find('"') != asset.npos || asset.find('\\') != asset.npos)
        fail(label + " world RUI asset \"" + asset + "\" is not an asset path");
    return "$" + squirrel_string(asset);
}
// Panels that only use the size and argument keys keep the plain plane block.
bool extended_world_rui(const Entity &e)
{
    for (const auto &[key, value] : e.properties)
        if (!value.empty() && key.starts_with(world_rui_key) && key != world_rui_key && key != world_rui_size_key &&
            !key.starts_with(world_rui_arg_prefix))
            return true;
    return false;
}
constexpr std::string_view world_rui_helpers = R"(
// A vector in the axes of ang (forward, left, up), the space of a parented topology.
vector function ResourceMap_ToLocal( vector v, vector ang )
{
    return < DotProduct( v, AnglesToForward( ang ) ), -1.0 * DotProduct( v, AnglesToRight( ang ) ), DotProduct( v, AnglesToUp( ang ) ) >
}

vector function ResourceMap_ToWorld( vector v, vector ang )
{
    return AnglesToForward( ang ) * v.x - AnglesToRight( ang ) * v.y + AnglesToUp( ang ) * v.z
}

// The player's view line crosses the panel (corner, right edge, down edge).
bool function ResourceMap_LooksAt( entity player, vector corner, vector right, vector down )
{
    vector normal = CrossProduct( right, down )
    vector eye = player.EyePosition()
    float facing = DotProduct( player.GetViewVector(), normal )
    if ( facing == 0.0 )
        return false
    float along = DotProduct( corner - eye, normal ) / facing
    if ( along < 0.0 )
        return false
    vector hit = eye + player.GetViewVector() * along - corner
    float area = DotProduct( normal, normal )
    float u = DotProduct( CrossProduct( hit, down ), normal ) / area
    float v = DotProduct( CrossProduct( right, hit ), normal ) / area
    return u >= 0.0 && u <= 1.0 && v >= 0.0 && v <= 1.0
}
)";
struct WorldRuiCode
{
    std::string start, functions;
    bool use{};
};
WorldRuiCode world_rui_code(const Document &document, const Entity &e, std::size_t index, const std::string &label)
{
    const auto text = [&](std::string_view key) { return e.property(key); };
    const auto list = [&](std::string_view key, std::size_t count) {
        return numbers(e.property(key), count, label + " " + std::string(key));
    };
    const auto positive = [&](std::string_view key) {
        const auto v = list(key, 1)[0];
        if (!(v > 0))
            fail(label + " " + std::string(key) + " must be above 0");
        return v;
    };
    const auto placed = [&](const Entity &at, std::string_view key) {
        return numbers(at.property(key).empty() ? "0 0 0" : at.property(key), 3, label + " " + std::string(key));
    };
    const auto asset = asset_literal(text(world_rui_key), label);
    const auto topology = text(world_rui_topology_key);
    const bool sphere = topology == "sphere", vectors = topology == "vectors";
    if (!sphere && !vectors && !topology.empty() && topology != "plane")
        fail(label + " world RUI topology \"" + topology + "\" is not plane, vectors or sphere");

    // Corner, right edge and down edge in the entity's own axes: forward, right, up.
    std::vector<double> corner{0, 0, 0}, right{0, 1, 0}, down{0, 0, -1}, arcs, arcs_to;
    if (vectors)
    {
        right = list(world_rui_right_key, 3), down = list(world_rui_down_key, 3);
        const double x = right[1] * down[2] - right[2] * down[1], y = right[2] * down[0] - right[0] * down[2],
                     z = right[0] * down[1] - right[1] * down[0];
        if (x == 0 && y == 0 && z == 0)
            fail(label + " world RUI right and down edges must span a surface");
    }
    else if (sphere)
    {
        arcs = list(world_rui_sphere_key, 4);
        if (std::any_of(arcs.begin(), arcs.end(), [](double v) { return !(v > 0); }))
            fail(label + " world RUI sphere needs radius, 2 arcs and subdivision above 0");
        if (!text(world_rui_sphere_to_key).empty())
        {
            arcs_to = list(world_rui_sphere_to_key, 2);
            if (!(arcs_to[0] > 0 && arcs_to[1] > 0))
                fail(label + " world RUI sphere end arcs must be above 0");
        }
    }
    else
    {
        const auto size = list(world_rui_size_key, 2);
        if (size[0] <= 0 || size[1] <= 0)
            fail(label + " world RUI size must be positive");
        corner = {0, size[0] * -0.5, size[1] * 0.5}, right = {0, size[0], 0}, down = {0, 0, -size[1]};
    }
    if (!sphere && !text(world_rui_sphere_to_key).empty())
        fail(label + " world RUI end arcs need the sphere topology");
    const auto clip_text = text(world_rui_clip_key);
    const bool clip = clip_text.empty() || clip_text == "1" || clip_text == "true";
    const auto sort = text(world_rui_sort_key).empty() ? 0 : std::llround(list(world_rui_sort_key, 1)[0]);

    const auto parent = text(world_rui_parent_key), attachment = text(world_rui_attachment_key);
    const Entity *holder{};
    if (!parent.empty())
    {
        for (const auto &other : document.entities)
            if (other.property("script_name") == parent)
            {
                if (holder)
                    fail(label + " world RUI parent \"" + parent + "\" is the script_name of more than 1 entity");
                holder = &other;
            }
        if (!holder)
            fail(label + " world RUI parent \"" + parent + "\" is not the script_name of an entity");
        if (holder == &e)
            fail(label + " world RUI cannot be its own parent");
    }
    else if (!attachment.empty())
        fail(label + " world RUI attachment needs a parent");

    const bool move = !text(world_rui_move_key).empty(), spin = !text(world_rui_spin_key).empty(),
               repeat = !text(world_rui_repeat_key).empty();
    const auto on = text(world_rui_on_key);
    if (!on.empty() && on != "near" && on != "use")
        fail(label + " world RUI interaction \"" + on + "\" is not near or use");
    const auto args = prefixed(e, world_rui_arg_prefix), changed = prefixed(e, world_rui_on_arg_prefix);
    if (on.empty() != changed.empty())
        fail(label + " world RUI interaction needs both a trigger and values to change");
    for (const auto &[name, value] : changed)
        if (!args.contains(name) || args.at(name).substr(0, args.at(name).find(':')) != value.substr(0, value.find(':')))
            fail(label + " world RUI argument \"" + name + "\" changes on interaction, so it needs a normal value of the same type");

    const auto name = "ResourceMap_WorldRui" + std::to_string(index);
    const auto axes = [](const std::vector<double> &v, const std::string &a) {
        return "AnglesToForward( " + a + " ) * " + number(v[0]) + " + AnglesToRight( " + a + " ) * " + number(v[1]) +
               " + AnglesToUp( " + a + " ) * " + number(v[2]);
    };
    WorldRuiCode out;
    out.use = on == "use";
    std::string g;
    if (holder)
    {
        out.start = "    thread " + name + "_Follow()\n";
        // The client gets the parent when it enters view and loses it again, so the panel is made each time.
        g += "\nvoid function " + name + "_Follow()\n{\n    while ( true )\n    {\n"
             "        array<entity> parents = GetEntArrayByScriptName( " + squirrel_string(parent) + " )\n"
             "        if ( parents.len() > 0 && IsValid( parents[0] ) )\n            waitthread " + name +
             "( parents[0] )\n        WaitFrame()\n    }\n}\n\nvoid function " + name +
             "( entity parentEnt )\n{\n    parentEnt.EndSignal( \"OnDestroy\" )\n";
    }
    else
    {
        out.start = "    thread " + name + "()\n";
        g += "\nvoid function " + name + "()\n{\n";
    }
    g += "    vector ang = " + vector_literal(placed(e, "angles")) + "\n    vector base = " +
         vector_literal(placed(e, "origin")) + "\n";
    if (holder && attachment.empty())
        g += "    vector parentOrg = " + vector_literal(placed(*holder, "origin")) + "\n    vector parentAng = " +
             vector_literal(placed(*holder, "angles")) + "\n";
    else if (holder)
        g += "    int attachId = parentEnt.LookupAttachment( " + squirrel_string(attachment) +
             " )\n    if ( attachId <= 0 )\n    {\n        Warning( " +
             squirrel_string(label + ": the parent model has no attachment " + attachment + "\n") +
             " )\n        WaitForever()\n    }\n"
             "    vector parentOrg = parentEnt.GetAttachmentOrigin( attachId )\n"
             "    vector parentAng = parentEnt.GetAttachmentAngles( attachId )\n";
    const auto pose = [&](const std::string &indent, bool declare) {
        const std::string v = declare ? "vector " : "";
        std::string code = indent + v + "right = " + axes(right, "ang") + "\n" + indent + v + "down = " + axes(down, "ang") +
                           "\n" + indent + v + "org = base + " + axes(corner, "ang") + "\n";
        if (holder)
            code += indent + "right = ResourceMap_ToLocal( right, parentAng )\n" + indent +
                    "down = ResourceMap_ToLocal( down, parentAng )\n" + indent +
                    "org = ResourceMap_ToLocal( org - parentOrg, parentAng )\n";
        return code;
    };
    g += pose("    ", true);
    if (sphere)
        g += "    var topo = RuiTopology_CreateSphere( org, right, down, " + number(arcs[0]) + ", " + number(arcs[1]) + ", " +
             number(arcs[2]) + ", " + number(arcs[3]) + " )\n";
    else
        g += std::string("    var topo = RuiTopology_CreatePlane( org, right, down, ") + (clip ? "true" : "false") + " )\n";
    if (holder)
        g += "    RuiTopology_SetParent( topo, parentEnt" + (attachment.empty() ? "" : ", " + squirrel_string(attachment)) +
             " )\n";
    g += "    var rui = RuiCreate( " + asset + ", topo, RUI_DRAW_WORLD, " + std::to_string(sort) + " )\n";
    if (!text(world_rui_resolution_key).empty())
    {
        const auto resolution = list(world_rui_resolution_key, 2);
        if (!(resolution[0] > 0 && resolution[1] > 0))
            fail(label + " world RUI resolution must be positive");
        g += "    RuiSetResolution( rui, " + number(resolution[0]) + ", " + number(resolution[1]) + " )\n";
    }
    const auto nested = prefixed(e, world_rui_nest_prefix);
    g += "    OnThreadEnd( function() : ( topo, rui ) {\n";
    for (const auto &[slot, child] : nested)
        g += "        RuiDestroyNestedIfAlive( rui, " + squirrel_string(slot) + " )\n";
    g += "        RuiDestroyIfAlive( rui )\n        RuiTopology_Destroy( topo )\n    } )\n";
    std::vector<std::string> repeated;
    const auto set = [&](const std::string &rui, const std::string &arg, const std::string &value) {
        const auto call = rui_argument(rui, arg, value, label);
        if (value.starts_with("gametime:"))
            repeated.push_back(call);
        return "    " + call + "\n";
    };
    for (const auto &[arg, value] : args)
        g += set("rui", arg, value);
    auto child_args = prefixed(e, world_rui_nest_arg_prefix);
    std::size_t child_index = 0;
    for (const auto &[slot, child] : nested)
    {
        if (!identifier(slot))
            fail(label + " world RUI nested slot \"" + slot + "\" is not an identifier");
        const auto var = "nested" + std::to_string(child_index++);
        g += "    var " + var + " = RuiCreateNested( rui, " + squirrel_string(slot) + ", " + asset_literal(child, label) + " )\n";
        for (auto i = child_args.begin(); i != child_args.end();)
            if (i->first.starts_with(slot + "."))
            {
                g += set(var, i->first.substr(slot.size() + 1), i->second);
                i = child_args.erase(i);
            }
            else
                ++i;
    }
    if (!child_args.empty())
        fail(label + " world RUI nested argument \"" + child_args.begin()->first + "\" names no nested RUI (<slot>.<name>)");
    if (repeat && repeated.empty())
        fail(label + " world RUI repeat needs a gametime argument");

    if (!move && !spin && arcs_to.empty() && !repeat && on.empty())
        g += "    WaitForever()\n}\n";
    else
    {
        g += "    float start = Time()\n";
        if (repeat)
            g += "    float repeatTime = Time()\n";
        if (move || spin)
            g += "    vector restBase = base\n    vector restAng = ang\n";
        if (!on.empty())
            g += "    bool active = false\n";
        if (out.use)
            g += "    int usesSeen = file.worldRuiUses\n";
        g += "    while ( true )\n    {\n        WaitFrame()\n";
        if (move || spin)
        {
            if (move)
                g += "        base = restBase + " + vector_literal(list(world_rui_move_key, 3)) +
                     " * ( 0.5 - 0.5 * deg_cos( 360.0 * ( Time() - start ) / " + number(positive(world_rui_move_time_key)) +
                     " ) )\n";
            if (spin)
                g += "        ang = restAng + " + vector_literal(list(world_rui_spin_key, 3)) + " * ( Time() - start )\n";
            g += pose("        ", false) + "        RuiTopology_UpdatePos( topo, org, right, down )\n";
        }
        if (!arcs_to.empty())
            g += "        float blend = 0.5 - 0.5 * deg_cos( 360.0 * ( Time() - start ) / " +
                 number(positive(world_rui_sphere_time_key)) + " )\n        RuiTopology_UpdateSphereArcs( topo, " +
                 number(arcs[1]) + " + " + number(arcs_to[0] - arcs[1]) + " * blend, " + number(arcs[2]) + " + " +
                 number(arcs_to[1] - arcs[2]) + " * blend, " + number(arcs[3]) + " )\n";
        if (repeat)
        {
            g += "        if ( Time() - repeatTime >= " + number(positive(world_rui_repeat_key)) +
                 " )\n        {\n            repeatTime = Time()\n";
            for (const auto &call : repeated)
                g += "            " + call + "\n";
            g += "        }\n";
        }
        if (!on.empty())
        {
            const auto radius = number(positive(world_rui_on_radius_key));
            if (out.use)
                g += "        if ( usesSeen == file.worldRuiUses )\n            continue\n"
                     "        usesSeen = file.worldRuiUses\n";
            g += "        entity player = GetLocalViewPlayer()\n        if ( !IsValid( player ) )\n            continue\n"
                 "        vector worldOrg = org\n        vector worldRight = right\n        vector worldDown = down\n";
            if (holder)
            {
                g += attachment.empty() ? "        vector nowAng = parentEnt.GetAngles()\n        vector nowOrg = parentEnt.GetOrigin()\n"
                                        : "        vector nowAng = parentEnt.GetAttachmentAngles( attachId )\n"
                                          "        vector nowOrg = parentEnt.GetAttachmentOrigin( attachId )\n";
                g += "        worldOrg = nowOrg + ResourceMap_ToWorld( org, nowAng )\n"
                     "        worldRight = ResourceMap_ToWorld( right, nowAng )\n"
                     "        worldDown = ResourceMap_ToWorld( down, nowAng )\n";
            }
            // The patch lies along right x down at the radius (cl_mapspawn.gnut cockpits: center behind the viewer).
            g += "        vector center = worldOrg + " +
                 (sphere ? "Normalize( CrossProduct( worldRight, worldDown ) ) * " + number(arcs[0])
                         : std::string("( worldRight + worldDown ) * 0.5")) +
                 "\n        bool reached = Distance( player.EyePosition(), center ) <= " + radius + "\n";
            if (out.use)
                g += std::string("        if ( !reached") +
                     (sphere ? "" : " || !ResourceMap_LooksAt( player, worldOrg, worldRight, worldDown )") +
                     " )\n            continue\n        active = !active\n";
            else
                g += "        if ( reached == active )\n            continue\n        active = reached\n";
            g += "        if ( active )\n        {\n";
            for (const auto &[arg, value] : changed)
                g += "            " + rui_argument("rui", arg, value, label) + "\n";
            g += "        }\n        else\n        {\n";
            for (const auto &[arg, value] : changed)
                g += "            " + rui_argument("rui", arg, args.at(arg), label) + "\n";
            g += "        }\n";
        }
        g += "    }\n}\n";
    }
    out.functions = std::move(g);
    return out;
}
constexpr std::string_view world_rui_label_runtime = R"SQ(
// Of labels closer together than their width, only the one nearest to the player shows, so none cover each other.
bool function ResourceMap_LabelInReach( vector eye, vector center, float reach, array<vector> crowd )
{
    float dist = Distance( eye, center )
    if ( dist > reach )
        return false
    foreach ( vector other in crowd )
    {
        if ( Distance( eye, other ) < dist )
            return false
    }
    return true
}
void function ResourceMap_ShowLabel( asset ruiAsset, vector center, float width, float height, float reach, array<vector> crowd, void functionref( var ) setup )
{
    const float STEP = 0.2
    wait RandomFloatRange( 0.0, STEP )
    while ( true )
    {
        entity player = GetLocalViewPlayer()
        if ( !IsValid( player ) || !ResourceMap_LabelInReach( player.EyePosition(), center, reach, crowd ) )
        {
            wait STEP
            continue
        }
        var topo = RuiTopology_CreatePlane( center, < width, 0, 0 >, < 0, 0, -height >, true )
        var rui = RuiCreate( ruiAsset, topo, RUI_DRAW_WORLD, 0 )
        setup( rui )
        while ( IsValid( player ) && ResourceMap_LabelInReach( player.EyePosition(), center, reach, crowd ) )
        {
            vector look = center - player.EyePosition()
            vector ang = < 0, VectorToAngles( < look.x, look.y, 0 > ).y, 0 >
            vector right = AnglesToRight( ang ) * width
            vector down = < 0, 0, -height >
            RuiTopology_UpdatePos( topo, center - ( right + down ) * 0.5, right, down )
            WaitFrame()
            player = GetLocalViewPlayer()
        }
        RuiDestroyIfAlive( rui )
        RuiTopology_Destroy( topo )
    }
}
)SQ";
// Start call of a label, up to its size: its asset and place.
std::string label_start(const Entity &e, const std::string &label)
{
    const auto center = e.origin();
    return "    thread ResourceMap_ShowLabel( " + asset_literal(e.property(world_rui_key), label) + ", " +
           vector_literal({center.x, center.y, center.z}) + ", ";
}
// world_rui_face_key: 1 setup function per label and a start call; the shared runtime does the rest.
WorldRuiCode world_rui_label_code(const Document &document, const Entity &e, std::size_t index, const std::string &label)
{
    const auto size = numbers(e.property(world_rui_size_key), 2, label + " world RUI size");
    const auto reach = numbers(e.property(world_rui_on_radius_key), 1, label + " label radius");
    if (size[0] <= 0 || size[1] <= 0 || reach[0] <= 0)
        fail(label + " label size and radius must be positive");
    for (const auto &[key, value] : e.properties)
        if (!value.empty() && key.starts_with(world_rui_key) && key != world_rui_key && key != world_rui_size_key &&
            key != world_rui_face_key && key != world_rui_on_radius_key && !key.starts_with(world_rui_arg_prefix))
            fail(label + " is a label, which does not use " + key);
    const auto name = "ResourceMap_Label" + std::to_string(index);
    WorldRuiCode out;
    out.functions = "\nvoid function " + name + "( var rui )\n{\n";
    for (const auto &[arg, value] : prefixed(e, world_rui_arg_prefix))
        out.functions += "    " + rui_argument("rui", arg, value, label) + "\n";
    out.functions += "}\n";
    const auto center = e.origin();
    std::string crowd;
    for (const auto &other : document.entities)
        if (other.id != e.id && !other.property(world_rui_face_key).empty() && !other.property(world_rui_key).empty())
            if (const auto p = other.origin(); std::hypot(p.x - center.x, p.y - center.y) < size[0])
                crowd += (crowd.empty() ? " " : ", ") + vector_literal({p.x, p.y, p.z});
    out.start = label_start(e, label) + number(size[0]) + ", " + number(size[1]) + ", " +
                number(reach[0]) + ", [" + crowd + (crowd.empty() ? "" : " ") + "], " + name + " )\n";
    return out;
}
// A horizontal Apex Screen shows nothing unless its script_name has an override (sh_apex_screens.nut
// SetupForHorizontalTVScreen). The game keeps pages for left, center and right only, so its
// standard arguments must be skipped here (index 3 of a 3 entry array). ClApexScreens_AddScreenOverride only
// stores the entry, so no init is run again.
std::map<std::string, std::string> screen_overrides(const Document &document)
{
    static const std::map<std::string, std::string> tables{
        {"string", "strings"}, {"float", "floats"},     {"int", "ints"},          {"bool", "bools"},
        {"image", "images"},   {"float3", "float3s"}, {"gametime", "gametimes"}};
    std::map<std::string, std::string> out; // script_name -> code
    for (const auto &e : document.entities)
    {
        const auto asset = e.property(prop_rui_override_key), name = e.property("script_name");
        if (asset.empty())
            continue;
        const auto label = "Entity " + std::to_string(e.id);
        if (name.empty())
            fail(label + " screen override needs a script_name");
        std::string code = "        info.scriptNameRequired = " + squirrel_string(name) +
                           "\n        info.skipStandardVars = true\n        info.ruiAsset = " + asset_literal(asset, label) + "\n";
        for (const auto &[arg, text] : prefixed(e, prop_rui_override_arg_prefix))
        {
            const auto v = rui_value(arg, text, label);
            const auto table = tables.find(v.type);
            if (table == tables.end())
                fail(label + " screen override argument \"" + arg + "\" has type " + v.type +
                     ", which the game's screen script does not apply");
            code += "        info.vars." + table->second + "[ " + squirrel_string(arg) + " ] <- " + v.value + "\n";
        }
        if (const auto [it, added] = out.emplace(name, code); !added && it->second != code)
            fail(label + " screen override differs from another prop with script_name \"" + name + "\"");
    }
    return out;
}
// The engine lays a RUI out in the canvas of its asset, and a nested RUI keeps the canvas of its own asset
// (S3 passes header +18/+1c). RuiSetResolution changes neither, so an inner canvas
// larger than its host's reaches outside the panel.
using RuiCanvas = std::array<float, 2>;
bool nested_canvas_fits(const RuiCanvas &host, const RuiCanvas &inner)
{
    return inner[0] <= host[0] && inner[1] <= host[1];
}
// Warns for each nested RUI whose canvas is larger than its host's, read from the installed RUI assets.
void check_nested_rui_sizes(const Document &document, std::vector<std::pair<ObjectId, std::string>> &warnings)
{
    std::shared_ptr<const AssetLocator> index;
    std::string why;
    std::map<std::filesystem::path, Package> packages;
    std::map<std::uint64_t, std::optional<RuiCanvas>> known;
    const auto canvas = [&](const std::string &path) {
        const auto guid = string_to_guid(path);
        const auto [entry, added] = known.try_emplace(guid);
        if (!added)
            return entry->second;
        for (const auto &candidate : index->find_guid(guid).candidates)
        {
            if (candidate.type != "ui")
                continue;
            try
            {
                auto package = packages.find(candidate.source.package);
                if (package == packages.end())
                    package = packages.emplace(candidate.source.package,
                                               open_rpak_metadata(candidate.source.package)).first;
                for (const auto &asset : package->second.assets)
                    if (asset.guid == guid && asset.type == "ui")
                        if (const auto ui = preview_ui(package->second, asset); ui.width > 0 && ui.height > 0)
                            return entry->second = RuiCanvas{ui.width, ui.height};
            }
            catch (const std::exception &)
            {
                // Another package may hold a readable copy; without one the caller reports the size as unknown.
            }
        }
        return entry->second;
    };
    for (const auto &e : document.entities)
    {
        const auto host = e.property(world_rui_key);
        const auto nested = prefixed(e, world_rui_nest_prefix);
        if (host.empty() || nested.empty())
            continue;
        while (!index && why.empty())
            if (index = installed_asset_index(&why); !index && why.empty())
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
        for (const auto &[slot, child] : nested)
        {
            const auto what = "Entity " + std::to_string(e.id) + " nested RUI \"" + child + "\" in slot \"" + slot + "\"";
            if (!index)
            {
                warnings.push_back({e.id, what + ": its size was not checked, " + why});
                continue;
            }
            const auto outer = canvas(std::string(host)), inner = canvas(child);
            if (!outer || !inner)
                warnings.push_back({e.id, what + ": its size was not checked, \"" + (outer ? child : std::string(host)) +
                                              "\" was not found as a readable RUI in the installed packages"});
            else if (!nested_canvas_fits(*outer, *inner))
                warnings.push_back({e.id, what + " is larger than its host and can draw outside the panel. Its canvas is " +
                                              number((*inner)[0]) + " by " + number((*inner)[1]) + ", the host has " +
                                              number((*outer)[0]) + " by " + number((*outer)[1]) +
                                              ". Pick an inner RUI that fits or a host with a larger canvas."});
        }
    }
}
} // namespace
