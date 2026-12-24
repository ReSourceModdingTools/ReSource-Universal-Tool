#include "formats/map_entity_io.hpp"
#include "foundation/map_entity_io_descriptor.hpp"
#include "modules/ReBuild/map_entity_partition_header.hpp"
#include "formats/map_bsp_job.hpp"
#include "formats/map_trigger_compile.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <stdexcept>
namespace rsr::map
{
void test_audio_partition(Editor &editor)
{
    auto need = [](bool x, const std::string &why) {
        if (!x)
            throw std::runtime_error(why);
    };
    editor.add_box({-256, -256, -16}, {256, 256, 0}, "world/floor");
    std::string error;
    ObjectId ambient{}, volume{};
    for (const auto &spec : audio_entity_catalog())
    {
        auto d = default_audio_entity(spec.classname, {0, 0, 64});
        for (auto &kv : d.properties)
        {
            if (kv.first == "targetname")
                kv.second = "test_" + std::string(spec.classname);
            if (kv.first == "soundName" || kv.first == "play_event")
                kv.second = "resource_audio_compile_example";
            if (kv.first == "MainSoundscapeName" || kv.first == "soundscape_name")
                kv.second = "test_env_soundscape";
            if (kv.first == "soundscape")
                kv.second = "example_soundscape";
        }
        d.properties.emplace_back("OnUser1", "test_env_soundscape,Enable,,0,-1");
        d.properties.emplace_back("OnUser1", "test_env_soundscape,Disable,,1,-1");
        if (spec.classname == "soundscape_floor")
            d.linked_volume = volume;
        ObjectId id{};
        need(place_audio_entity(editor, d, id, error), error);
        if (spec.classname == "ambient_generic")
            ambient = id;
        if (spec.classname == "trigger_soundscape")
            volume = id;
    }
    need(audio_entity_catalog().size() == 8, "Audio class coverage differs");
    need(validate_audio_entities(editor.document(), error), error);
    AudioEntityDraft draft;
    need(inspect_audio_entity(editor.document(), ambient, draft, error), error);
    need(std::count_if(draft.properties.begin(), draft.properties.end(),
                       [](const auto &p) { return p.first == "OnUser1"; }) == 2,
         "Repeated audio output was lost");
    for (const auto &profile : audio_profiles())
    {
        auto spec = find_audio_entity(profile.classname);
        need(spec && spec->volume, "Audio profile needs native volume support");
        for (auto key : profile.focus)
            need(std::any_of(spec->fields.begin(), spec->fields.end(),
                             [&](const auto &field) { return field.key == key; }),
                 "Invalid profile field");
    }
    auto legacy = default_audio_entity("ambient_generic", {});
    legacy.properties.emplace_back("ssoundName", "legacy_event");
    for (const auto &field : find_audio_entity(legacy.classname)->fields)
        if (field.kind == AudioFieldKind::Event)
            need(audio_field_key(legacy, field) == "ssoundName", "Lost ambient alias");
    AudioEntityDraft zone;
    need(inspect_audio_entity(editor.document(), volume, zone, error), error);
    zone.maximum.x += 32;
    for (auto &[key, v] : zone.properties)
    {
        if (key == "link_guid")
            v = "a0d1000000000abc";
        if (key == "play_event")
            v = "music_enter";
        if (key == "environment")
            v = "room_test";
        if (key == "floor_occlusion_incremental")
            v = "0.375";
    }
    need(edit_audio_entity(editor, volume, zone, editor.revision(), error), error);
    need(inspect_audio_entity(editor.document(), volume, zone, error), error);
    need(zone.origin.x == 16 && zone.maximum.x == 96, "Edited zone bounds or center changed");
    need(edit_audio_entity(editor, volume, zone, editor.revision(), error), error);
    need(validate_audio_entities(editor.document(), error), error);
    {
        // Build path: a finding is a per-entity warning, never a fatal refusal.
        auto duplicated = editor.document();
        for (const auto &e : editor.document().entities)
            if (e.property("classname") == "soundscape_floor")
                duplicated.entities.push_back(e);
        std::vector<std::pair<ObjectId, std::string>> warned;
        need(!validate_audio_entities(duplicated, error), "Duplicate audio identity accepted by the strict check");
        need(validate_audio_entities(duplicated, error, &warned) && !warned.empty(),
             "Build-path audio check failed or hid a duplicate identity");
    }
    for (const auto &e : editor.document().entities)
        if (e.property("classname") == "soundscape_floor")
            need(e.property("link_to_guid_0") == "a0d1000000000abc", "Volume edit broke floor reference");
    bsp::TriggerCompileInput triggers;
    need(bsp::collect_trigger_volumes(editor.document(), triggers, error), error);
    Document compiled;
    need(bsp::append_trigger_entities(triggers, triggers.world_document, compiled, error), error);
    bsp::Container container;
    container.lumps[0x0e].bytes.resize(64);
    need(bsp::append_trigger_models(triggers, container, error), error);
    std::vector<bsp::EntitySidecar> partitions;
    need(bsp::emit_entities(compiled, container, partitions, error), error);
    auto sound = std::find_if(partitions.begin(), partitions.end(),
                              [](const auto &p) { return p.suffix.ends_with("_snd.ent"); });
    need(sound != partitions.end(), "Missing audio partition");
    std::string text(sound->bytes.begin(), sound->bytes.end());
    for (auto field :
         {R"("play_event" "music_enter")", R"("environment" "room_test")", R"("floor_occlusion_incremental" "0.375")"})
        need(text.find(field) != text.npos, "Zone edits missing from sound partition");
    for (const auto &spec : audio_entity_catalog())
        need(text.find("\"classname\" \"" + std::string(spec.classname) + "\"") != text.npos,
             "Audio class missing from sound partition: " + std::string(spec.classname));
    need(text.find("\"*coll0\"") != text.npos && text.find("\"model\" \"*1\"") != text.npos,
         "Soundscape collision did not compile");
}
#include "map_entity_io_tests.inl"
void test_rb_audio_zones(Editor &);
void test_map_audio_library();
void test_map_audio_compile()
{
    test_entity_io_partitions();
    Editor editor;
    test_audio_partition(editor);
    test_rb_audio_zones(editor);
    test_map_audio_library();
    auto need = [](bool x, const std::string &why) {
        if (!x)
            throw std::runtime_error(why);
    };
#include "map_audio_script_tests.inl"
    std::string error;
    const auto output =
        std::filesystem::temp_directory_path() /
        ("resource-map-audio-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    need(std::filesystem::create_directory(output), "Cannot reserve audio compile output");
    bsp::CandidateJobResult result;
    need(bsp::compile_candidate(editor.document(), output / "candidate", "mp_audio_test", result, error), error);
    need(result.published, "Audio map candidate was not published");
    const auto snd = read_file(output / "candidate/mp_audio_test_snd.ent");
    const std::string text(snd.begin(), snd.end());
    for (const auto &spec : audio_entity_catalog())
        need(text.find("\"classname\" \"" + std::string(spec.classname) + "\"") != text.npos,
             "Missing compiled audio entity");
    for (const auto &[path, body] : audio_zones::compile(editor.document(), "mp_audio_test"))
    {
        const auto data = read_file(output / "candidate/mod" / path);
        need(std::string(data.begin(), data.end()) == body, "Staged soundscape script mismatch");
    }
    const auto binary = read_file(output / "candidate/mp_audio_test.bsp");
    need(std::search(binary.begin(), binary.end(), audio_zones::prefix.begin(), audio_zones::prefix.end()) ==
             binary.end(),
         "Editor audio metadata leaked into BSP");
    bsp::Container image;
    need(bsp::parse_container(read_file(output / "candidate/mp_audio_test.bsp"), image, error), error);
    std::vector<bsp::EntitySidecar> sidecars;
    for (const auto &f : result.files)
        if (f.name.ends_with(".ent"))
            sidecars.push_back({f.name, read_file(output / "candidate" / f.name)});
    need(bsp::validate_trigger_sidecars(image, sidecars, error), error);
}
}
