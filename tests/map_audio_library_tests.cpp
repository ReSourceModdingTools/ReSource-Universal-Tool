#include "formats/map_audio_entities.hpp"
#include <stdexcept>

namespace rsr::map
{
// No game installation required.
void test_map_audio_library()
{
    const auto require = [](bool ok, const char *message) {
        if (!ok)
            throw std::runtime_error(message);
    };
    const auto rooms = audio_zones::parse_environments(R"(
// comment
{
    name: "default"
    allow_roof: true
    emitter_suffixes: [ "_a" "_b" ]
    emitter_controllers: { ReverbSmall: 0.0 1PTailVolume: 100.0 }
    listener_controllers: { Interiorness: 0.5 }
}
/* { name: "unused" } */
{ name: "Hall" emitter_controllers: { ReverbSmall: 40 } }
{
    allow_roof: false
    emitter_suffixes: []
    listener_play_event: "hall_tone"
    inherit: "hall"
    name: "Hall_Open"
}
)");
    require(rooms.size() == 3, "A commented environment was read or one was lost");
    const auto &hall = rooms[1], &open = rooms[2];
    require(hall.suffixes.size() == 2 && hall.allow_roof && hall.emitter.size() == 2 &&
                hall.emitter[0].second == 40 && hall.emitter[1].first == "1PTailVolume" &&
                hall.listener.size() == 1,
            "An environment did not start from default");
    require(open.suffixes.empty() && !open.allow_roof && open.listener_play_event == "hall_tone" &&
                open.emitter[0].second == 40,
            "An environment did not start from its parent");
    bool refused = false;
    try
    {
        audio_zones::parse_environments(R"({ name: "default" } { name: "x" inherit: "missing" })");
    }
    catch (const std::exception &)
    {
        refused = true;
    }
    require(refused, "A missing parent environment was accepted");

    Vec3 a, b;
    require(parse_audio_segment(" (0 0 0) (12.5 -3 1e2) ", a, b) && b == Vec3{12.5, -3, 100} &&
                !parse_audio_segment("0 0 0 1 2 3", a, b) && !parse_audio_segment("(0 0 0) (1 2)", a, b),
            "Sound path segments are read wrong");
    auto draft = default_audio_entity(audio_default_class(), {8, 16, 24});
    for (const auto key : audio_role_class(AudioRole::Emitter)->event_keys.first(1))
        for (auto &[k, v] : draft.properties)
            if (k == key)
                v = "resource_audio_path_example";
    const std::vector<Vec3> path{{0, 0, 0}, {128, 0, 0}, {128, 64.25, -8}};
    set_audio_path_points(draft.properties, path);
    Editor editor;
    ObjectId id{};
    std::string error;
    require(place_audio_entity(editor, draft, id, error), "An emitter with a sound path was refused");
    AudioEntityDraft read;
    require(inspect_audio_entity(editor.document(), id, read, error), "An emitter with a sound path was not read back");
    require(audio_path(read.properties).size() == 2 && audio_path_points(audio_path(read.properties)) == path,
            "The sound path changed in the map");
    set_audio_path_points(read.properties, {});
    require(audio_path(read.properties).empty(), "The sound path was not removed");
    read.properties.emplace_back("polyline_segment_0", "(0 0 0) (1 0 0)");
    read.properties.emplace_back("polyline_segment_1", "(5 0 0) (6 0 0)");
    read.properties.emplace_back("polyline_segment_2", "broken");
    std::vector<std::string> unreadable;
    require(audio_path_points(audio_path(read.properties, &unreadable)).empty() && unreadable.size() == 1,
            "A path with a gap was joined or broken text was accepted");

    // 3 literals, then a match of 4 bytes at distance 3, then nothing left over.
    const Bytes packed{0x03, 'a', 'b', 'c', 0x03, 0x00};
    const auto expanded = expand_miles_v40_event(View{packed}, 7);
    require(std::string(expanded.begin(), expanded.end()) == "abcabca", "A stored Miles event expands wrong");
    // 1 Play action with 1 group, then the end bit.
    Bytes play(0xd0);
    const auto put32 = [&](std::size_t at, std::uint32_t value) {
        for (int i = 0; i < 4; ++i)
            play[at + std::size_t(i)] = std::uint8_t(value >> (8 * i));
    };
    put32(0, 0x10);
    play[2] = std::uint8_t(play.size() / 4);
    play[0x61] = 1;
    play[0x72] = 0x80 / 4;
    play[0x7a] = 0xcc / 4;
    put32(0x3c, 0xc0c00000); // -6 dB
    put32(0x7c, 4);          // pitch comes from the game
    put32(0x80 + 0x44, 1);
    std::vector<std::string> nested;
    const auto name = [](std::uint32_t) { return std::string{}; };
    auto result = miles_v40_playback(View{play}, name, nested);
    require(result.plays && result.loops && result.gain_db.low == -6 && result.pitch_semitones.driven &&
                !result.pitch_semitones.set,
            "A looping Miles event was read wrong");
    put32(0x80 + 0x40, 2);
    result = miles_v40_playback(View{play}, name, nested);
    require(!result.loops && result.repeats == 2, "A one shot Miles event was read as a loop");
}
}
