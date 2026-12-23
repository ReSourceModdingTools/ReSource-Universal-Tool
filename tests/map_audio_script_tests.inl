// Included in test_map_audio_compile. No game installation required.
{
    sound_script::Results result;
    sound_script::Scanner scanner;
    scanner.scan(R"nut(
        // emitter.SetSoundName("comment")
        /* EmitSoundOnEntity( e, "comment" ) */
        const string PREFIX = "ambient_"
        void function Play( entity target, string alias ) {
            target.SetSoundName( alias )
        }
        void function Start() {
            Play( Find( "target", 2 ), PREFIX + "loop" )
            EmitSoundAtPosition( team, <1,2,3>, enabled ? "on" : "off" )
            string suffix = ""
            if (condition) {
                suffix = "_alt"
            }
            EmitSoundOnEntityOnlyToPlayerWithSeek( obj, listener, "cue" + suffix, seek )
            obj.SetSoundName( "partial" + GetRuntimeValue() )
            obj.SetSoundName( file.dynamic )
        }
    )nut",
                 "calls.nut", result);
    std::set<std::string> names;
    for (const auto &item : result.refs)
        names.insert(item.name);
    need(names == std::set<std::string>{"ambient_loop", "off", "on", "cue", "cue_alt"},
         "Script candidates lost a branch, helper argument or concatenation");
    need(result.unresolved.size() == 2, "Runtime expressions must remain unresolved");
    scanner.scan("e.SetSoundName(PREFIX)", "unrelated.gnut", result);
    need(result.unresolved.size() == 3, "A file-local constant leaked into another script");
}
