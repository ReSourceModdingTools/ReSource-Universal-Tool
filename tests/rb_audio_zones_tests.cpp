#include "formats/map_audio_entities.hpp"
#include "formats/map_project_io.hpp"
#include <stdexcept>
#include <cmath>

namespace rsr::map
{
void test_rb_audio_zones(Editor &editor)
{
    using namespace audio_zones;
    auto require = [](bool ok, const std::string &msg) {
        if (!ok)
            throw std::runtime_error(msg);
    };
    std::string error;
    require(compile(editor.document(), "mp_audio_test").empty(), "Unexpected script without definitions");
    auto mix =
        blend({{1, 40, 0, 0, "rain", "outdoor"}, {2, 30, 5, 10, "Wind", "cave"}, {2, 20, 8, 10, "wind", "hall"}});
    require(mix.environment == "outdoor" && mix.gains.size() == 2 &&
                std::abs(mix.gains[0].second - std::sqrt(.5f)) < 1e-6f &&
                std::abs(mix.gains[1].second - std::sqrt(.5f)) < 1e-6f,
            "Event fade or duplicate merge failed");
    mix = blend({{3, 40, 0, 0, "a", "large"}, {3, 20, 0, 0, "b", "small"}, {2, 10, 0, 0, "c", "low"}});
    require(mix.environment == "small" && mix.gains.size() == 2 &&
                std::abs(mix.gains[1].second - std::sqrt(.5f)) < 1e-6f,
            "Priority or equal share failed");
    require(blend({{1, 10, 0, 0, "", "a"}, {1, 10, 0, 0, "", "b"}}).tied, "Guessed an exact tie");
    require(blend({{1, 10, 5, 5, "far", "a"}}).gains.empty(), "Audible at fade boundary");
    require(blend({{1, 10, 0, 0, "inside", "a"}}).gains.at(0).second == 1.f, "Zero fade failed");
    const auto report = preview(editor.document(), {0, 0, 64}, {"room_test"});
    require(report.find("room_test") != report.npos && report.find("music_enter  1.000000") != report.npos,
            "Preview missed saved volume or play_event precedence");
    auto point = default_audio_entity("env_soundscape", {});
    for (auto &[key, value] : point.properties)
    {
        if (key == "soundscape")
            value = "automatic";
        if (key == "radius")
            value = "-1";
        if (key == "requireLOS")
            value = "1";
    }
    require(validate_audio_entity_draft(point, error), error);
    for (auto &[key, value] : point.properties)
        if (key == "radius")
            value = "-2";
    require(!validate_audio_entity_draft(point, error), "Unexpected negative radius accepted");
    Panel p;
    p.draft = {"example_soundscape", ".15", "room_loop"};
    require(update(editor, p, false, error), error);
    auto before = compile(editor.document(), "mp_audio_test");
    require(before.size() == 1 && before[0].first == "scripts/soundscapes_mp_audio_test.txt" &&
                before[0].second.find("\"dsp_volume\" \".15\"") != std::string::npos &&
                before[0].second.find("\"playlooping\" \"room_loop\"") != std::string::npos,
            "Incorrect map soundscape file");
    p.draft = {"silent", "", "", false};
    require(update(editor, p, false, error), error);
    const auto silent = compile(editor.document(), "mp_audio_test");
    require(silent.front().second.ends_with("\"silent\"\n{\n\t\"dsp\" \"0\"\n}\n"), "Unexpected DSP 0 fields");
    auto parsed = parse_stock("// S3 profile\n" + silent.front().second);
    require(parsed.size() == 2 && parsed[0].name == "example_soundscape" && parsed[0].mix == ".15" &&
                parsed[0].loop == "room_loop" && !parsed[1].automatic,
            "Stock reader lost fields");
    for (auto bad : {R"("x" { "dsp" "1" })", R"("x" { "dsp" "0" "dsp" "0" })", R"("x" { "dsp" "0" "extra" "1" })",
                     R"("x" { "dsp" "0")"})
    {
        bool rejected = false;
        try
        {
            (void)parse_stock(bad);
        }
        catch (const std::runtime_error &)
        {
            rejected = true;
        }
        require(rejected, "Silently accepted unsupported script");
    }
    require(editor.undo(), "Could not undo DSP 0 definition");
    p.draft = {"EXAMPLE_SOUNDSCAPE", "1", ""};
    require(!update(editor, p, false, error), "Accepted a duplicate soundscape");
    p.draft = {"invalid", "1.5", ""};
    require(!update(editor, p, false, error), "Accepted invalid DSP mix");
    p.draft = {"invalid", "1", "event\"}"};
    require(!update(editor, p, false, error), "Accepted script delimiter");
    p.original = "example_soundscape";
    p.revision = editor.revision();
    p.draft = {"room_dsp", "0.5", ""};
    require(!update(editor, p, true, error), "Removed a referenced definition");
    require(update(editor, p, false, error), error);
    for (const auto &e : editor.document().entities)
        if (e.property("classname") == "env_soundscape" || e.property("classname") == "env_soundscape_triggerable")
            require(e.property("soundscape") == "room_dsp", "Rename missed a soundscape point");
    require(compile(editor.document(), "mp_audio_test")[0].second.find("playlooping") == std::string::npos,
            "DSP-only definition wrote a loop");
    require(editor.undo() && compile(editor.document(), "mp_audio_test") == before, "Undo lost script");
    std::string project;
    Document loaded;
    require(serialize_project(editor.document(), project, error), error);
    require(parse_project(project, loaded, error), error);
    require(compile(loaded, "mp_audio_test") == before, "Project lost soundscape definitions");
}
}
