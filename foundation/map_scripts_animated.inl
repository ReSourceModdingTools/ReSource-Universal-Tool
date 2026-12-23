// Use option of any entity with a model (map_scripts.inl includes this in its namespace, before compile()).
//   rb_use_motion "<distance> <seconds>": a player can use it; it slides that far to its right, turns by a quarter, and
//   comes back, taking that long in total. The engine swings a model's jigglebones from the motion of its bones
//   (r5apex CJiggleBones::BuildJiggleTransformations, called by the client's bone setup), so this shows them at work.
// Entities are found by targetname, which the game keeps.
// Default animation of any entity whose class has one. Only the client's own parser reads DefaultAnim,
// for entities with ClientSide 1; the server spawns the others (CDynamicProp_Spawn) without playing it, so
// the map script plays it from the entity's own keys. One that a game script already animates is left to that script.
constexpr std::string_view kUseMotionKey = "rb_use_motion";
constexpr std::string_view default_animation_runtime = R"SQ(
void function ResourceAnimation_PlayDefaults( string className, string animationKey, string cycleKey )
{
    foreach ( entity ent in GetEntArrayByClass_Expensive( className ) )
    {
        if ( !ent.HasKey( animationKey ) || ent.Anim_IsActive() )
            continue
        string animation = ent.GetValueForKey( animationKey )
        if ( animation == "" )
            continue
        if ( ent.LookupSequence( animation ) < 0 )
        {
            printt( "ReBuild animation:", ent, "has no animation named", animation )
            continue
        }
        ent.Anim_PlayOnly( animation )
        if ( cycleKey == "" || !ent.HasKey( cycleKey ) || ent.GetValueForKey( cycleKey ) == "" )
            continue
        float cycle = float( ent.GetValueForKey( cycleKey ) )
        if ( cycle > 0.0 )
            ent.Anim_SetInitialTime( min( cycle, 1.0 ) * ent.GetSequenceDuration( animation ) )
    }
}
)SQ";
constexpr std::string_view animated_runtime = R"SQ(
void function ResourceMotion_Enable( entity ent, float distance, float seconds )
{
    ent.SetUsable()
    ent.SetUsableByGroup( "pilot" )
    ent.SetUsePrompts( "%use% Move", "%use% Move" )
    AddCallback_OnUseEntity( ent, void function( entity ent, entity player, int input ) : ( distance, seconds )
    {
        if ( ( input & USE_INPUT_DEFAULT ) == 0 )
            return
        thread ResourceMotion_Play( ent, distance, seconds )
    } )
}

void function ResourceMotion_Play( entity ent, float distance, float seconds )
{
    ent.EndSignal( "OnDestroy" )
    ent.UnsetUsable()
    vector origin = ent.GetOrigin()
    vector angles = ent.GetAngles()
    entity mover = CreateScriptMover( origin, angles )
    ent.SetParent( mover )
    OnThreadEnd(
        function() : ( ent, mover, origin, angles )
        {
            if ( IsValid( ent ) )
            {
                ent.ClearParent()
                ent.SetOrigin( origin )
                ent.SetAngles( angles )
                ent.SetUsable()
            }
            if ( IsValid( mover ) )
                mover.Destroy()
        }
    )
    float leg = seconds / 2.0
    float ease = leg / 4.0
    mover.NonPhysicsMoveTo( origin + ent.GetRightVector() * distance, leg, ease, ease )
    mover.NonPhysicsRotateTo( AnglesCompose( angles, < 0, 90, 0 > ), leg, ease, ease )
    wait leg
    mover.NonPhysicsMoveTo( origin, leg, ease, ease )
    mover.NonPhysicsRotateTo( angles, leg, ease, ease )
    wait leg
}
)SQ";
void animated_script_output(const Document &document, std::map<std::string, std::string> &shipped_code,
                            std::map<std::string, std::string> &shipped_start)
{
    std::string play;
    std::set<std::string> classes;
    for (const auto &e : document.entities)
    {
        const auto cls = e.property("classname");
        const auto key = rb_class_role_key_s3(cls, "default_animation");
        if (key.empty() || e.property(key).empty() || std::atoi(e.property("ClientSide").c_str()) != 0 ||
            !classes.insert(cls).second)
            continue;
        play += "    ResourceAnimation_PlayDefaults( " + squirrel_string(cls) + ", " +
                squirrel_string(std::string(key)) + ", " +
                squirrel_string(std::string(rb_class_role_key_s3(cls, "default_cycle"))) + " )\n";
    }
    if (!play.empty())
    {
        shipped_code["SERVER"] += std::string(default_animation_runtime) +
                                  "\nvoid function ResourceAnimation_EntitiesDidLoad()\n{\n" + play + "}\n\n";
        shipped_start["SERVER"] += "    AddCallback_EntitiesDidLoad( ResourceAnimation_EntitiesDidLoad )\n";
    }
    std::string enable;
    std::map<std::string, std::string> done; // the option is found by name, so equal names share it
    for (const auto &e : document.entities)
    {
        const auto text = e.property(kUseMotionKey);
        if (text.empty())
            continue;
        const auto name = e.property("targetname");
        const auto label = e.property("classname") + " " + std::to_string(e.id);
        if (name.empty())
            fail(label + " moves when it is used, so it needs a targetname");
        if (e.property("model").empty())
            fail(label + " moves when it is used, so it needs a model");
        const auto value = numbers(text, 2, label + " " + std::string(kUseMotionKey));
        if (const auto [it, added] = done.try_emplace(name, text); !added)
        {
            if (it->second != text)
                fail(label + " shares the targetname \"" + name + "\" with an object that moves differently");
            continue;
        }
        if (!(value[1] > 0))
            fail(label + " " + std::string(kUseMotionKey) + " needs a time above 0 seconds");
        enable += "    foreach ( entity ent in GetEntArrayByName_Expensive( " + squirrel_string(name) +
                  " ) )\n        ResourceMotion_Enable( ent, " + number(value[0]) + ", " + number(value[1]) + " )\n";
    }
    if (enable.empty())
        return;
    shipped_code["SERVER"] += std::string(animated_runtime) +
                              "\nvoid function ResourceMotion_EntitiesDidLoad()\n{\n" + enable + "}\n\n";
    shipped_start["SERVER"] += "    AddCallback_EntitiesDidLoad( ResourceMotion_EntitiesDidLoad )\n";
}
