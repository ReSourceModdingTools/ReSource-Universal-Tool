// ReAudition tutorials, part 1: sounds, clips, events and banks. Contract: research/tutorials/API.md.
// Part 2 (mixing and effects) is tut_reaudition_mix.cpp. Example sources: app/tutorials/examples/reaudition.
#include "formats/audio.hpp"
#include "foundation/ui_tutorial.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <vector>

#define RS(name) "reaudition.sound." name
#define TONE "reaudition/tone.wav"
#define RECORDING "reaudition/recording.wav"
#define CLIPS "reaudition/clips.wav"
#define PROJECT "reaudition/footsteps.json"

#include "tut_reaudition_mix_makers.inl"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

// ---- example sounds, computed here from sine waves and noise
constexpr std::uint32_t example_rate = 48000;
using Samples = std::vector<float>;

Samples silence(float seconds)
{
    return Samples(std::size_t(seconds * example_rate), 0.f);
}
// A soft footstep: a low thump and a short burst of filtered noise.
void add_step(Samples &out, float at, float pitch, std::uint32_t seed)
{
    float low = 0;
    const auto first = std::size_t(at * example_rate);
    for (std::size_t i = 0; first + i < out.size() && i < std::size_t(example_rate * .4f); ++i)
    {
        const float t = float(i) / example_rate;
        seed = seed * 1664525u + 1013904223u;
        const float noise = float(seed >> 16) / 32768.f - 1.f;
        low += (noise - low) * .18f;
        const float attack = std::min(1.f, t * 500);
        out[first + i] +=
            attack * (.55f * std::sin(6.2831853f * pitch * t) * std::exp(-t * 26) + .8f * low * std::exp(-t * 34));
    }
}
// A bell: a few partials that fade at different speeds.
void add_bell(Samples &out, float at, float seconds)
{
    const auto first = std::size_t(at * example_rate);
    const auto count = std::size_t(seconds * example_rate);
    // Pitch against the lowest partial, level, and how fast it fades.
    constexpr float partials[][3]{{1.f, .32f, 3.f}, {2.01f, .2f, 4.5f}, {2.76f, .14f, 6.f}, {5.4f, .06f, 11.f}};
    for (std::size_t i = 0; first + i < out.size() && i < count; ++i)
    {
        const float t = float(i) / example_rate;
        const float end = std::min(1.f, (seconds - t) * 20);
        float v = 0;
        for (const auto &[ratio, level, decay] : partials)
            v += level * std::sin(6.2831853f * 523.25f * ratio * t) * std::exp(-t * decay);
        out[first + i] += v * std::min(1.f, t * 400) * end;
    }
}
bool write_wav(const std::filesystem::path &out, const Samples &samples, std::string &error)
{
    rsr::AudioClip clip;
    clip.sample_rate = example_rate;
    clip.channels = 1;
    clip.samples.reserve(samples.size());
    for (float v : samples)
        clip.samples.push_back(std::int16_t(std::lround(std::clamp(v, -1.f, 1.f) * 32767)));
    const auto bytes = rsr::encode_wav(clip);
    std::ofstream file(out, std::ios::binary);
    file.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
    file.close();
    if (!file)
        error = "The example sound could not be written.";
    return bool(file);
}
bool make_bell(const std::filesystem::path &out, std::string &error)
{
    auto s = silence(1.2f);
    add_bell(s, 0, 1.2f);
    return write_wav(out, s, error);
}
// Quiet at both ends, so there is something to trim.
bool make_tone(const std::filesystem::path &out, std::string &error)
{
    auto s = silence(2);
    add_bell(s, .3f, 1.3f);
    return write_wav(out, s, error);
}
bool make_step_1(const std::filesystem::path &out, std::string &error)
{
    auto s = silence(.4f);
    add_step(s, 0, 82, 11);
    return write_wav(out, s, error);
}
bool make_step_2(const std::filesystem::path &out, std::string &error)
{
    auto s = silence(.4f);
    add_step(s, 0, 74, 29);
    return write_wav(out, s, error);
}
// 3 steps and a bell with silence between them. clips.wav.reverberate.json marks the same 4 sounds as clips.
bool make_recording(const std::filesystem::path &out, std::string &error)
{
    auto s = silence(3.2f);
    add_step(s, .1f, 82, 11);
    add_step(s, .7f, 74, 29);
    add_step(s, 1.3f, 88, 47);
    add_bell(s, 2, 1.2f);
    return write_wav(out, s, error);
}

RSR_TUTORIAL_EXAMPLE(TONE, make_tone);
RSR_TUTORIAL_EXAMPLE(RECORDING, make_recording);
RSR_TUTORIAL_EXAMPLE(CLIPS, make_recording);
RSR_TUTORIAL_EXAMPLE("reaudition/step_1.wav", make_step_1);
RSR_TUTORIAL_EXAMPLE("reaudition/step_2.wav", make_step_2);
RSR_TUTORIAL_EXAMPLE("reaudition/bell.wav", make_bell);
RSR_TUTORIAL_EXAMPLE("reaudition/mix_loop.wav", make_mix_loop); // from tut_reaudition_mix_makers.inl

// ---- shared starts
void begin(Tutorial &t)
{
    t.examples("reaudition");
    t.unsaved("reaudition.unsaved");
}
// A step that works on 1 open example sound.
Step sound_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .need(RS("has_wave"), "This step needs the example sound to be open.")
        .open(RS("show_view"), "sound");
}
// A step that works on several clips.
Step clips_step(Tutorial &t, const char *title, const char *body, const char *view)
{
    return t.step(title, body)
        .need(RS("has_several"), "This step needs the example with 4 clips.")
        .open(RS("show_view"), view);
}
// A step that works on the example project with events.
Step event_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need(RS("has_events"), "This step needs the example project.");
}

// ---- lessons: how to make a state true
RSR_TUTORIAL_LESSON("reaudition.has_project", "Open an example first")
{
    t.step("Open the example sound",
           "This part uses a sound made for the tutorial. Opening it replaces what is loaded in ReAudition now. Your "
           "files on disk are not changed.")
        .open(RS("show_drawer"), "project")
        .target(RS("drawer.open"))
        .focus(RS("drawer.path"))
        .action("Paste the path below into the field and click Open, or click Do it for me.")
        .path(CLIPS)
        .missing("Click Project at the top of ReAudition. Open is beside the file field.")
        .on_state("reaudition.has_project")
        .request("reaudition.load_example", CLIPS);
}
RSR_TUTORIAL_LESSON("reaudition.sound.has_wave", "Open a sound first")
{
    t.step("Open the example sound",
           "This part uses 1 short bell sound made for the tutorial. Opening it replaces what is loaded in ReAudition "
           "now. Your files on disk are not changed.")
        .open(RS("show_drawer"), "project")
        .target(RS("drawer.open"))
        .focus(RS("drawer.path"))
        .action("Paste the path below into the field and click Open, or click Do it for me.")
        .path(TONE)
        .missing("Click Project at the top of ReAudition. Open is beside the file field.")
        .on_state(RS("has_wave"))
        .request("reaudition.load_example", TONE);
}
RSR_TUTORIAL_LESSON("reaudition.sound.has_several", "Open several clips first")
{
    t.step("Open the example with 4 clips",
           "This part uses 3 footsteps and a bell made for the tutorial. Opening them replaces what is loaded in "
           "ReAudition now. Your files on disk are not changed.")
        .open(RS("show_drawer"), "project")
        .target(RS("drawer.open"))
        .focus(RS("drawer.path"))
        .action("Paste the path below into the field and click Open, or click Do it for me.")
        .path(CLIPS)
        .missing("Click Project at the top of ReAudition. Open is beside the file field.")
        .on_state(RS("has_several"))
        .request("reaudition.load_example", CLIPS);
}
RSR_TUTORIAL_LESSON("reaudition.sound.has_events", "Open a project first")
{
    t.step("Open the example project",
           "This part uses a small project with 3 events made for the tutorial. Opening it replaces what is loaded in "
           "ReAudition now. Your files on disk are not changed.")
        .open(RS("show_drawer"), "project")
        .target(RS("drawer.open"))
        .focus(RS("drawer.path"))
        .action("Paste the path below into the field and click Open, or click Do it for me.")
        .path(PROJECT)
        .missing("Click Project at the top of ReAudition. Open is beside the file field.")
        .on_state(RS("has_events"))
        .request("reaudition.load_example", PROJECT);
}

// ==================================================================================================================
RSR_TUTORIAL("reaudition.sound.start", "reaudition", "Start here: sounds, events and banks",
             "Learn the basic terms, open a sound and find your way around the page.")
{
    begin(t);
    t.step("What ReAudition is",
           "ReAudition is where you prepare sounds for a game. A sound, also called a sample, is 1 audio recording. "
           "Here you can trim it, change its volume and listen to the result.");
    t.step("Sounds and events",
           "A game does not play an audio file directly. It asks for an event by name, such as Door_Open, and the "
           "event decides which sound plays and when.");
    t.step("Banks, buses and projects",
           "A bank is 1 file that holds many sounds and events, ready for the game. A bus is a channel that several "
           "sounds pass through, so you can adjust them together. A project is the editable list of sounds and events "
           "that a bank is built from.");
    t.step("Open the Project panel",
           "This panel is where you open your work. It accepts a project, a bank or a WAV file. WAV is a common audio "
           "format, usually uncompressed.")
        .target(RS("top.project"))
        .action("Click Project.")
        .missing("Project is in the bar at the top of ReAudition.")
        .on_state(RS("drawer_project"))
        .press(RS("top.project"));
    t.step("Choose the file to open",
           "This field takes the path of a file, which is its full location on your computer. Browse beside it lets you "
           "choose a file and opens it at once. You can also drag a file from Windows onto ReAudition. Filling in the "
           "field does not open the file yet.")
        .open(RS("show_drawer"), "project")
        .target(RS("drawer.path"))
        .action("Copy the path below and paste it into the field.")
        .path(TONE)
        .missing("The field is at the top of the Project panel.")
        .on_state(RS("path_filled"))
        .request(RS("fill_path"), TONE);
    t.step("Open the sound",
           "Open loads the file. It replaces what is loaded in ReAudition now, and any unsaved edits are lost. The "
           "file itself is not changed.")
        .open(RS("show_drawer"), "project")
        .target(RS("drawer.open"))
        .action("Click Open.")
        .path(TONE)
        .missing("Open is beside the file field in the Project panel.")
        .on_state(RS("has_wave"))
        .request("reaudition.load_example", TONE);
    sound_step(t, "The lists on the left",
               "The left side lists what is loaded. Audio shows sounds, Events shows events, Buses shows channels, and "
               "Library shows effects you can add to a bus.")
        .target("kit.segmented.browser tabs")
        .missing("The tabs are at the top of the list on the left.");
    sound_step(t, "The work area",
               "The tabs in the middle change what you work on. Sound shows the waveform of 1 sound. Event, Flow, DSP "
               "chains and Batch are other views of the same work.")
        .target(RS("centre.tab.Sound"))
        .action("Click Sound.")
        .missing("The tabs are above the large area in the middle.")
        .on_state(RS("tab_sound"))
        .press(RS("centre.tab.Sound"));
    sound_step(t, "Read the waveform",
               "Time runs from left to right. Tall parts are loud and flat parts are silent. This sound is a bell "
               "with silence before and after it.")
        .target(RS("timeline.clip"))
        .missing("The waveform is in the middle, on the Sound tab.");
    sound_step(t, "Hear it",
               "Play starts the selected sound on this computer, without a game. The first time can take a moment "
               "while the preview is prepared.")
        .open(RS("show_transport"))
        .target(RS("transport.play"))
        .action("Click Play.")
        .missing("Play is in the row at the bottom of the page.")
        .on_state(RS("playing"))
        .press(RS("transport.play"));
    sound_step(t, "The Inspector",
               "The Inspector on the right holds the settings of whatever you selected. This button hides it when you "
               "need more room, and shows it again.")
        .target(RS("top.inspector"))
        .action("Click the Inspector button.")
        .missing("The button is at the right end of the top bar.")
        .on_click()
        .press(RS("top.inspector"));
    sound_step(t, "Find a command",
               "This button opens a bar with common actions such as Play, Batch and Project. Use it when you cannot "
               "remember where a command is.")
        .target(RS("top.find"))
        .action("Click the Find commands button.")
        .missing("The magnifying glass is near the right end of the top bar.")
        .on_state(RS("commands_open"))
        .press(RS("top.find"));
    t.step("What comes next",
           "You now know the basic terms and the main parts of the page. Next, learn to listen, to edit 1 sound and to "
           "work with several. Mixing and effects have their own tutorials.");
}

// ==================================================================================================================
RSR_TUTORIAL("reaudition.sound.listen", "reaudition", "Listen and compare",
             "Use the playback controls: play, pause, loop, range and preview volume.")
{
    begin(t);
    sound_step(t, "Play and Stop",
               "The row at the bottom controls playback. Play starts the sound, and Stop ends it and returns to the "
               "beginning. The Space key does both.")
        .open(RS("show_transport"))
        .target(RS("transport.play"))
        .focus(RS("transport.stop"))
        .action("Click Play.")
        .missing("Play is in the row at the bottom of the page.")
        .on_state(RS("playing"))
        .press(RS("transport.play"));
    sound_step(t, "Loop",
               "Loop repeats the sound until you stop it. It is useful when you want to keep hearing the sound while "
               "you change a setting.")
        .open(RS("show_transport"))
        .target(RS("transport.loop"))
        .action("Click Loop to turn it on.")
        .missing("Loop is in the row at the bottom of the page.")
        .on_state(RS("loop_on"))
        .set_bool(RS("transport.loop"), true);
    sound_step(t, "Pause",
               "Pause holds the sound at its current position. Click the same button again to continue from there.")
        .open(RS("show_transport"))
        .target(RS("transport.pause"))
        .action("Click Play, then click Pause.")
        .missing("Pause is beside Play in the row at the bottom.")
        .on_state(RS("paused"))
        .press(RS("transport.play"))
        .wait_state(RS("playing"))
        .wait(.5f)
        .press(RS("transport.pause"));
    sound_step(t, "Move through the sound",
               "This bar shows the playback position in seconds. Drag it to start from another point.")
        .open(RS("show_transport"))
        .target(RS("transport.seek"))
        .action("Drag the bar.")
        .missing("The bar is in the middle of the bottom row.")
        .on_edit();
    sound_step(t, "Play only part of a sound",
               "This button switches between Full and In to Out. Full plays everything, and In to Out plays only the "
               "range between 2 marks. You learn to set the marks in Work with several clips.")
        .open(RS("show_transport"))
        .target(RS("transport.range"))
        .action("Click the button.")
        .missing("The button is beside Loop in the row at the bottom.")
        .on_click()
        .press(RS("transport.range"));
    sound_step(t, "Set the preview volume",
               "This slider changes only how loud the preview is, not the sound itself. Volume is measured in dB, "
               "short for decibels: 0 is normal and lower numbers are quieter.")
        .open(RS("show_transport"))
        .target(RS("transport.volume"))
        .action("Drag the slider to about -12 dB.")
        .missing("The slider with a dB value is near the right end of the bottom row.")
        .on_edit()
        .set_float(RS("transport.volume"), -12.f);
    sound_step(t, "Normalize audition",
               "Normalize audition evens out the volume of different sounds while you listen, which makes them easier "
               "to compare. It does not change the sounds.")
        .open(RS("show_transport"))
        .target(RS("transport.normalize"))
        .action("Click Normalize audition.")
        .missing("Normalize audition is in the row at the bottom, right of the bar.")
        .on_click()
        .press(RS("transport.normalize"));
    sound_step(t, "The time display",
               "The first number is the current time and the second is the full length, both in minutes and seconds.")
        .target(RS("top.time"))
        .missing("The time is in the top bar. It is hidden when the window is narrow.");
    sound_step(t, "Stop",
               "Stop playback before you continue. Loop and the preview volume return to their earlier settings when "
               "you leave this tutorial.")
        .open(RS("show_transport"))
        .target(RS("transport.stop"))
        .action("Click Stop.")
        .missing("Stop is the first button in the row at the bottom.")
        .on_click()
        .press(RS("transport.stop"));
}

// ==================================================================================================================
RSR_TUTORIAL("reaudition.sound.edit", "reaudition", "Edit 1 sound",
             "Trim, fade, move, split and reverse a clip, and change its volume.")
{
    begin(t);
    sound_step(t, "What a clip is",
               "The block on this tab is a clip. A clip is the part of a sound that is used, together with its own "
               "settings. Editing a clip never changes the WAV file.")
        .target(RS("timeline.clip"))
        .missing("The clip is in the middle, on the Sound tab.");
    sound_step(t, "The playhead",
               "The strip with numbers is the ruler, marked in seconds. The vertical line is the playhead. It marks "
               "the place where a clip is split.")
        .target(RS("timeline.ruler"))
        .focus(RS("timeline.clip"))
        .action("Click the middle of the ruler.")
        .missing("The ruler is the strip with numbers above the clip.")
        .on_state(RS("playhead_moved"))
        .request(RS("edit_clip"), "playhead");
    sound_step(t, "Zoom in",
               "Zooming in shows a shorter stretch of time in more detail, which helps you make exact cuts. The view "
               "follows the playhead.")
        .target(RS("timeline.ruler"))
        .focus(RS("timeline.clip"))
        .action("Point at the ruler and turn the mouse wheel up.")
        .missing("The ruler is the strip with numbers above the clip.")
        .on_state(RS("zoomed"))
        .request(RS("edit_clip"), "zoom");
    sound_step(t, "Fit", "Fit shows the whole sound again.")
        .target(RS("tool.fit"))
        .action("Click Fit.")
        .missing("Fit is in the row of tools above the ruler.")
        .on_click()
        .press(RS("tool.fit"));
    sound_step(t, "Wave, Spectrum and Both",
               "Wave shows loudness over time. Spectrum shows pitch, from low at the bottom to high at the top. Both "
               "shows the 2 together.")
        .target("kit.segmented.display")
        .focus(RS("timeline.clip"))
        .action("Click Wave.")
        .missing("Wave, Spectrum and Both are at the left end of the tools above the ruler.")
        .on_state(RS("view_wave"))
        .set_int("kit.segmented.display", 0);
    sound_step(t, "Trim the start",
               "Trimming hides part of a sound. Use it to remove silence at the start, so the sound is heard as soon "
               "as the game asks for it.")
        .target(RS("timeline.clip"))
        .action("Drag the left edge of the clip to the right, below its name.")
        .missing("The clip is in the middle, on the Sound tab.")
        .on_state(RS("trimmed_start"))
        .request(RS("edit_clip"), "trim_start");
    sound_step(t, "Trim the end",
               "The right edge works the same way. Silence at the end wastes space in the bank.")
        .target(RS("timeline.clip"))
        .action("Drag the right edge of the clip to the left, below its name.")
        .missing("The clip is in the middle, on the Sound tab.")
        .on_state(RS("trimmed_end"))
        .request(RS("edit_clip"), "trim_end");
    sound_step(t, "Add a fade",
               "A fade changes the volume gradually. A short fade prevents a click where a sound starts or stops.")
        .target(RS("timeline.clip"))
        .action("Drag the top right corner of the clip to the left.")
        .missing("The clip is in the middle, on the Sound tab.")
        .on_state(RS("faded"))
        .request(RS("edit_clip"), "fade");
    sound_step(t, "Make it quieter",
               "The top strip of the clip, where its name is, controls volume. Drag it down for quieter or up for "
               "louder. The Inspector shows the value as Volume dB.")
        .target(RS("timeline.clip"))
        .focus(RS("inspector.volume"))
        .action("Drag the top strip of the clip down.")
        .missing("The clip is in the middle, on the Sound tab.")
        .on_state(RS("quieter"))
        .request(RS("edit_clip"), "quieter");
    sound_step(t, "Move the clip",
               "Moving a clip to the right makes it start later. Hold Ctrl as you release the mouse button to leave a "
               "copy in the old place.")
        .target(RS("timeline.clip"))
        .action("Drag the middle of the clip to the right.")
        .missing("The clip is in the middle, on the Sound tab.")
        .on_state(RS("moved"))
        .request(RS("edit_clip"), "move");
    sound_step(t, "Split the clip",
               "Split cuts the clip at the playhead into 2 clips that you can edit separately. The new one appears in "
               "the Audio list with split at the end of its name.")
        .target(RS("tool.split"))
        .focus(RS("timeline.ruler"))
        .focus(RS("timeline.clip"))
        .action("Click the ruler above the middle of the clip, then click Split.")
        .missing("Split is in the row of tools above the ruler.")
        .on_state(RS("has_several"))
        .request(RS("edit_clip"), "playhead")
        .wait(.6f)
        .press(RS("tool.split"));
    sound_step(t, "Undo",
               "Undo takes back the last clip edit. ReAudition keeps only 1 step, so a second click brings the edit "
               "back. Settings changed in the Inspector are not covered.")
        .target(RS("tool.undo"))
        .action("Click Undo.")
        .missing("Undo is at the end of the tools above the ruler.")
        .on_click()
        .press(RS("tool.undo"));
    sound_step(t, "Reverse",
               "Reverse plays the clip backwards. Undo does not cover it, so click Reverse again to turn it off.")
        .target(RS("tool.reverse"))
        .focus(RS("timeline.clip"))
        .action("Click Reverse.")
        .missing("Reverse is beside Undo in the tools above the ruler.")
        .on_click()
        .press(RS("tool.reverse"));
    sound_step(t, "Exact values",
               "The Inspector shows the same settings as numbers. Drag a number to change it, or hold Ctrl and click "
               "it to type a value. Pitch st is in semitones. 1 semitone is the distance between 2 neighbouring piano "
               "keys.")
        .open(RS("show_inspector"))
        .target(RS("inspector.pitch"))
        .action("Drag Pitch st to about 3.")
        .missing("Pitch st is under Properties in the Inspector on the right.")
        .on_state(RS("pitched"))
        .request(RS("edit_clip"), "pitch");
    sound_step(t, "Variation and repeats",
               "Pitch random changes the pitch slightly each time the sound plays, so a repeated sound is less "
               "monotonous. Repeat sets how many times the clip plays.")
        .open(RS("show_inspector"))
        .target(RS("inspector.pitch_random"))
        .focus(RS("inspector.repeat"))
        .missing("Pitch random is under Pitch st in the Inspector. Repeat is further down.");
    sound_step(t, "Hear the result",
               "Play uses all your edits. You can go back to any earlier step and try another value.")
        .open(RS("show_transport"))
        .target(RS("transport.play"))
        .action("Click Play.")
        .missing("Play is in the row at the bottom of the page.")
        .on_state(RS("playing"))
        .press(RS("transport.play"));
}

// ==================================================================================================================
RSR_TUTORIAL("reaudition.sound.browse", "reaudition", "Find sounds and events",
             "Filter the lists, use takes, and see what an event contains.")
{
    begin(t);
    clips_step(t, "The Audio list",
               "Audio lists every sound in the open work, with its length on the right. This example has 3 footsteps "
               "and a bell.",
               "sound")
        .open(RS("show_left"), "audio")
        .target("kit.segmented.browser tabs")
        .missing("The Audio tab is at the top of the list on the left.");
    clips_step(t, "Filter by name",
               "A real bank can hold thousands of sounds. Type part of a name to show only the names that match.", "sound")
        .open(RS("show_left"), "audio")
        .target(RS("left.filter"))
        .action("Type bell.")
        .missing("The filter field is under the tabs on the left.")
        .on_state(RS("filtered"))
        .type(RS("left.filter"), "bell");
    clips_step(t, "Select a sound", "Clicking a sound selects it and opens it on the Sound tab.", "sound")
        .open(RS("show_left"), "audio")
        .target(RS("left.row.bell"))
        .action("Click bell.")
        .missing("bell is in the Audio list. Clear the filter if it hides the name.")
        .on_click()
        .press(RS("left.row.bell"));
    clips_step(t, "Clear the filter", "With an empty filter, the list shows everything again.", "sound")
        .open(RS("show_left"), "audio")
        .target(RS("left.filter"))
        .action("Delete the text in the filter field.")
        .missing("The filter field is under the tabs on the left.")
        .on_state(RS("unfiltered"))
        .type(RS("left.filter"), "");
    clips_step(t, "Takes",
               "Names that end in a number, such as step_1 and step_2, are shown as 1 group. They are takes, which are "
               "versions of the same sound. Playing a different take each time sounds more natural.",
               "sound")
        .open(RS("show_left"), "audio")
        .target(RS("left.group.step"))
        .action("Click step to open or close the group.")
        .missing("The step group is in the Audio list. Clear the filter to see groups.")
        .on_click()
        .press(RS("left.group.step"));
    clips_step(t, "How a take is chosen",
               "Random picks any take. Sequence plays them in order. Switch lets the game choose, for example by the "
               "type of ground.",
               "sound")
        .open(RS("show_inspector"))
        .target(RS("inspector.takes.Sequence"))
        .focus(RS("inspector.takes.Random"))
        .focus(RS("inspector.takes.Switch"))
        .action("Click Sequence.")
        .missing("Random, Sequence and Switch are under Takes in the Inspector. Scroll down to see them.")
        .on_state(RS("takes_sequence"))
        .press(RS("inspector.takes.Sequence"));
    clips_step(t, "Include a sound",
               "The mark in front of a name includes that sound in lanes and batch work. Those views show or change "
               "only the included sounds. Later tutorials use both.",
               "sound")
        .open(RS("show_left"), "audio")
        .target(RS("left.check.bell"))
        .action("Click the mark in front of bell to turn it off, then on again.")
        .missing("The mark is left of each name in the Audio list.")
        .on_click()
        .press(RS("left.check.bell"))
        .wait(.8f)
        .press(RS("left.check.bell"));
    clips_step(t, "Add your own audio",
               "The Add button opens the Project panel, where you choose a file. ReAudition opens 1 file at a time, "
               "and the new file replaces what is loaded.",
               "sound")
        .open(RS("show_left"), "audio")
        .target(RS("left.add"))
        .action("Click the Add button.")
        .missing("Add is the plus button beside the filter field.")
        .on_state(RS("drawer_project"))
        .press(RS("left.add"));
    event_step(t, "The Events list",
               "This project has 3 events. An event is the name the game asks for. The number on the right is how many "
               "actions it has.")
        .open(RS("show_left"), "events")
        .target("kit.segmented.browser tabs")
        .missing("The Events tab is at the top of the list on the left.");
    event_step(t, "Look inside an event",
               "An event is a list of actions. The most common action is Play, which starts 1 sound. This event plays "
               "a step, then a second step 500 ms later. 1000 ms is 1 second.")
        .open(RS("show_left"), "events")
        .target(RS("left.row.Tutorial_Two_Steps"))
        .action("Click Tutorial_Two_Steps.")
        .missing("Tutorial_Two_Steps is in the Events list on the left.")
        .on_click()
        .press(RS("left.row.Tutorial_Two_Steps"));
    event_step(t, "Hearing events",
               "Events are played by Miles, the audio system that uses these banks. This needs the files of a game "
               "that uses Miles. While Preview on click is on, clicking an event also plays it.")
        .open(RS("show_left"), "events")
        .target(RS("left.preview_click"))
        .missing("Preview on click is under the filter field on the Events tab.");
    event_step(t, "The Buses list",
               "Buses lists the channels that sounds pass through. Every sound ends up in Master, the last channel "
               "before your speakers. The mixing tutorials explain buses in detail.")
        .open(RS("show_left"), "buses")
        .target("kit.segmented.browser tabs")
        .missing("The Buses tab is at the top of the list on the left.");
    t.step("Banks from your games",
           "Banks lists the Miles banks found on this computer. Click one to open it. A bank that belongs to a game "
           "opens as Read only, so you can look and listen without changing it. The list is empty when no such game "
           "is installed.")
        .target(RS("top.banks"))
        .action("Click Banks.")
        .missing("Banks is beside Project in the top bar.")
        .on_state(RS("drawer_banks"))
        .press(RS("top.banks"));
}

// ==================================================================================================================
RSR_TUTORIAL("reaudition.sound.lanes", "reaudition", "Work with several clips",
             "Cut a recording into sounds, line clips up in time and add actions.")
{
    begin(t);
    clips_step(t, "Clips side by side",
               "Single shows 1 clip. Lanes gives every included clip its own row, so you can line the clips up in time.",
               "sound")
        .target(RS("centre.lanes"))
        .action("Click Lanes.")
        .missing("Lanes is at the right end of the tabs above the work area.")
        .on_state(RS("lanes_on"))
        .press(RS("centre.lanes"));
    clips_step(t, "Play 1 lane",
               "The Play button in a row plays that clip. The preview plays only the selected clip, not all rows "
               "together.",
               "lanes")
        .target(RS("lane.play.bell"))
        .action("Click Play in the row of the bell.")
        .missing("Play is at the left of each row. The bell is the last row.")
        .on_state(RS("playing"))
        .press(RS("lane.play.bell"));
    clips_step(t, "The editing tools",
               "In Lanes, the Edit button shows the editing tools. They are the same tools you see in Single.",
               "lanes")
        .target(RS("centre.edit"))
        .action("Click Edit.")
        .missing("Edit is in the row of tabs above the lanes.")
        .on_click()
        .press(RS("centre.edit"));
    clips_step(t, "Grid",
               "With Grid on, the playhead and marks snap to steps of 0.05 seconds. Use it to place cuts at even "
               "distances.",
               "sound")
        .target(RS("tool.grid"))
        .action("Click Grid to turn it on.")
        .missing("Grid is in the row of tools above the ruler.")
        .on_state(RS("grid_on"))
        .set_bool(RS("tool.grid"), true);
    clips_step(t, "Zero crossings",
               "A cut in the middle of a loud wave can make a click. Zero crossings moves each cut to the nearest "
               "point where the wave crosses the zero line.",
               "sound")
        .target(RS("tool.zero"))
        .action("Click Zero crossings to turn it on.")
        .missing("Zero crossings is in the row of tools above the ruler.")
        .on_state(RS("zero_on"))
        .set_bool(RS("tool.zero"), true);
    clips_step(t, "Ripple",
               "With Ripple on, moving a clip also moves every clip that starts later, so the gaps between them stay "
               "the same.",
               "sound")
        .target(RS("tool.ripple"))
        .action("Click Ripple to turn it on.")
        .missing("Ripple is in the row of tools above the ruler.")
        .on_state(RS("ripple_on"))
        .set_bool(RS("tool.ripple"), true);
    clips_step(t, "Mark a range with Razor",
               "With Razor on, dragging on the ruler marks a range instead of moving the playhead. In is the start of "
               "the range and Out is the end.",
               "sound")
        .target(RS("tool.razor"))
        .focus(RS("timeline.ruler"))
        .action("Click Razor, then drag along the ruler.")
        .missing("Razor is in the row of tools above the ruler.")
        .on_state(RS("range_marked"))
        .set_bool(RS("tool.razor"), true)
        .wait(.4f)
        .request(RS("edit_clip"), "range");
    clips_step(t, "Play the range",
               "In to Out plays only the marked range. Full plays everything.", "sound")
        .open(RS("show_transport"))
        .target(RS("transport.range"))
        .action("Click the button until it says In to Out.")
        .missing("The button is beside Loop in the row at the bottom.")
        .on_state(RS("range_on"))
        .request(RS("play_range"));
    clips_step(t, "Open a long recording",
               "Many sounds are often recorded in 1 file. The next steps cut such a recording into separate clips. "
               "Opening it replaces the clips you see now.",
               "sound")
        .open(RS("show_drawer"), "project")
        .target(RS("drawer.open"))
        .focus(RS("drawer.path"))
        .action("Paste the path below into the field and click Open, or click Do it for me.")
        .path(RECORDING)
        .missing("Click Project at the top of ReAudition. Open is beside the file field.")
        .on_state(RS("single_wave"))
        .request("reaudition.load_example", RECORDING);
    sound_step(t, "Dynamic split",
               "Dynamic split finds the separate sounds in a recording. At first it only shows where it would cut.")
        .target(RS("tool.dynamic"))
        .action("Click Dynamic split to turn it on.")
        .missing("Dynamic split is in the row of tools above the ruler.")
        .on_state(RS("dynamic_on"))
        .set_bool(RS("tool.dynamic"), true);
    sound_step(t, "Choose where to cut",
               "Transients cuts where a sound starts suddenly. Remove silence also cuts where a sound ends, and drops "
               "the silent pieces.")
        .open(RS("show_split"))
        .target(RS("split.remove_silence"))
        .focus(RS("split.transients"))
        .action("Click Remove silence to turn it on.")
        .missing("Remove silence is below the clip while Dynamic split is on.")
        .on_state(RS("remove_silence_on"))
        .set_bool(RS("split.remove_silence"), true);
    sound_step(t, "Fine tuning",
               "Silence sets how quiet a part must be to count as silent. Min ms is the shortest piece allowed. Pad ms "
               "leaves a little room around each cut. Drag a dial up or down to change its value.")
        .open(RS("show_split"))
        .target(RS("split.silence"))
        .focus(RS("split.minimum"))
        .focus(RS("split.pad"))
        .missing("The 3 dials are below the clip while Dynamic split is on.");
    sound_step(t, "Make the cuts",
               "Apply splits makes the cuts in ReAudition. The WAV file is not changed, and Undo takes the cuts back. "
               "The new clips appear in the Audio list.")
        .open(RS("show_split"))
        .target(RS("split.apply"))
        .action("Click Apply splits.")
        .missing("Apply splits is below the clip while Dynamic split is on.")
        .on_state(RS("has_several"))
        .press(RS("split.apply"));
    clips_step(t, "The Event view",
               "The Event tab with Lanes shows the clips as parts of 1 event. Here you decide when each sound starts "
               "after the game asks for the event.",
               "event_lanes")
        .target(RS("centre.tab.Event"))
        .missing("Event is the first tab above the work area.");
    clips_step(t, "M and S",
               "M mutes and S solos. Solo silences the other buses. Both act on the bus the row plays through, so rows "
               "on the same bus change together.",
               "event_lanes")
        .target(RS("lane.mute"))
        .focus(RS("lane.solo"))
        .missing("M and S are under the name at the left of each row.");
    clips_step(t, "Add an action",
               "This button adds a Play action for the selected clip to the event, at the playhead. The Inspector then "
               "shows its settings.",
               "event_actions")
        .target(RS("lane.add_action"))
        .action("Click the Add Play action button.")
        .missing("The plus button is at the right end of the tabs above the lanes.")
        .on_state(RS("has_action"))
        .press(RS("lane.add_action"));
    clips_step(t, "Kinds of action",
               "Play starts a sound. Switch and Set RTPC change values that sounds can react to, and Break ends a "
               "repeating sound. RTPC is short for real-time parameter control, a number the game sends while it runs.",
               "event_actions")
        .need(RS("has_action"), "This step needs an action. Go back 1 step and add it.")
        .open(RS("show_inspector"))
        .target(RS("inspector.action.Set RTPC"))
        .focus(RS("inspector.action.Play"))
        .focus(RS("inspector.action.Switch"))
        .focus(RS("inspector.action.Break"))
        .action("Click Set RTPC.")
        .missing("The 4 kinds are under Action at the top of the Inspector.")
        .on_state(RS("action_rtpc"))
        .press(RS("inspector.action.Set RTPC"));
    clips_step(t, "Time an action",
               "Actions other than Play get their own row below the clips. To change how long the action waits, drag "
               "the row sideways or use Pre-delay ms in the Inspector.",
               "event_actions")
        .need(RS("has_action"), "This step needs an action. Go back 2 steps and add it.")
        .open(RS("show_inspector"))
        .target(RS("lane.action_row"))
        .focus(RS("inspector.pre_delay"))
        .missing("The row is below the clips, and Pre-delay ms is under Action in the Inspector.");
}

// ==================================================================================================================
RSR_TUTORIAL("reaudition.sound.batch", "reaudition", "Change many sounds at once",
             "Use Batch to trim, level, fade and rename every included sound.")
{
    begin(t);
    clips_step(t, "What Batch does",
               "Batch applies the same list of changes to every sound you include. It saves time and keeps the sounds "
               "consistent.",
               "sound")
        .target(RS("centre.tab.Batch"))
        .action("Click Batch.")
        .missing("Batch is the last tab above the work area.")
        .on_state(RS("tab_batch"))
        .press(RS("centre.tab.Batch"));
    clips_step(t, "Include every sound",
               "This button shows how many sounds are included. Click it to include all of them. To include or leave "
               "out 1 sound, click its waveform in the table.",
               "batch")
        .target(RS("batch.count"))
        .action("Click the button that counts the selected sounds.")
        .missing("The button is above the table.")
        .on_click()
        .press(RS("batch.count"));
    clips_step(t, "Read the table",
               "Peak is the loudest moment of a sound. Loudness is how loud it seems on average, measured in LUFS. For "
               "both, lower numbers are quieter. Red in the waveform marks silence that will be trimmed.",
               "batch")
        .target(RS("batch.table"))
        .missing("The table fills the middle of the page on the Batch tab.");
    clips_step(t, "The list of steps",
               "Each line in the Inspector is a step. The steps that are on run from top to bottom. Trim silence cuts "
               "quiet ends, Normalize sets the peak and Loudness match sets the average loudness.",
               "batch")
        .open(RS("show_inspector"))
        .target(RS("inspector"))
        .missing("The Inspector is on the right. The slider button in the top bar shows it.");
    clips_step(t, "Leave a step out",
               "Click a step to turn it on or off. Pitch random gives each play a slightly different pitch, which may "
               "not suit every sound.",
               "batch")
        .open(RS("show_inspector"))
        .target(RS("batch.step.Pitch random"))
        .action("Click Pitch random.")
        .missing("Pitch random is in the list of steps in the Inspector. Scroll down to see it.")
        .on_click()
        .press(RS("batch.step.Pitch random"));
    clips_step(t, "Add a step",
               "The long button shows which kind of step will be added. Click it to go through the kinds. Add step then "
               "puts that step at the end of the list.",
               "batch")
        .open(RS("show_inspector"))
        .target(RS("batch.kind"))
        .focus(RS("batch.add_step"))
        .action("Click the long button to see the next kind.")
        .missing("The button is under Batch operations at the top of the Inspector.")
        .on_click()
        .press(RS("batch.kind"));
    clips_step(t, "Apply the steps",
               "Apply changes the settings of every included sound in ReAudition. No audio file is changed. The Undo "
               "button beside it reverts the changes.",
               "batch")
        .open(RS("show_inspector"))
        .target(RS("batch.apply"))
        .focus(RS("batch.table"))
        .action("Click Apply.")
        .missing("Apply is at the top of the Inspector on the Batch tab.")
        .on_state(RS("batch_applied"))
        .press(RS("batch.apply"));
    clips_step(t, "Before and after",
               "With Preview before and after on, the table measures the selected sound with its changes. With it off, "
               "the table shows the original.",
               "batch")
        .target(RS("batch.after"))
        .action("Click Preview before and after to turn it on.")
        .missing("The button is above the table, beside the count.")
        .on_state(RS("after_on"))
        .set_bool(RS("batch.after"), true);
    clips_step(t, "Undo the batch",
               "Undo returns all sounds to how they were before the last Apply.", "batch")
        .open(RS("show_inspector"))
        .target(RS("batch.undo"))
        .action("Click the Undo button.")
        .missing("Undo is beside Apply at the top of the Inspector.")
        .on_click()
        .press(RS("batch.undo"));
}

// ==================================================================================================================
RSR_TUTORIAL("reaudition.sound.export", "reaudition", "Save and generate a bank",
             "Save your settings, copy a project and learn what each output button writes.")
{
    begin(t);
    clips_step(t, "Your edits are separate from the WAV",
               "ReAudition never writes to the WAV file you opened. Your edits stay in memory until you save them.",
               "sound");
    clips_step(t, "Save preview settings",
               "This writes 1 small file beside the open file, with the same name and .reverberate.json at the end. It "
               "replaces an older one. ReAudition reads it the next time you open the sound. Ctrl+S does the same.",
               "sound")
        .open(RS("show_drawer"), "project")
        .target(RS("drawer.save_settings"))
        .action("Click Save preview settings. Here it writes into the tutorial folder.")
        .missing("The button is under the file field in the Project panel.")
        .on_click();
    event_step(t, "The Banks panel",
               "A bank is built from a project. The buttons in the Banks panel check a project, copy it and build the "
               "bank.")
        .target(RS("top.banks"))
        .action("Click Banks.")
        .missing("Banks is beside Project in the top bar.")
        .on_state(RS("drawer_banks"))
        .press(RS("top.banks"));
    event_step(t, "Where the result goes",
               "This field names the result. For Save copy, it is a new JSON file beside the project. For Compile "
               "bank, it is a new folder. Leave it empty and ReAudition picks a free name beside the project. The tutorial "
               "has filled in a file name inside its own folder.")
        .open(RS("show_drawer"), "banks")
        .open(RS("example_output"), "copy")
        .target(RS("drawer.destination"))
        .missing("The field is in the Banks panel.");
    event_step(t, "Save copy",
               "Save copy writes the project to the new file. If the name is already in use, it picks the next free one. It "
               "saves the project as you opened it, without the clip edits you made in ReAudition.")
        .open(RS("show_drawer"), "banks")
        .open(RS("example_output"), "copy")
        .target(RS("drawer.save_copy"))
        .focus(RS("drawer.destination"))
        .action("Click Save copy. It writes into the tutorial folder.")
        .missing("Save copy is beside the field in the Banks panel.")
        .on_state(RS("copy_saved"));
    event_step(t, "Validate",
               "Validate builds the bank in a temporary folder and then removes it. Use it to find mistakes before you "
               "build the real one. It needs the files of a game that uses Miles and reports an error without them.")
        .open(RS("show_drawer"), "banks")
        .target(RS("drawer.validate"))
        .missing("Validate is beside the field in the Banks panel.");
    event_step(t, "Compile bank",
               "Compile bank creates the folder named in the field and writes the bank there. If the folder "
               "already exists, it picks the next free name. It also needs the files of a game that uses Miles. Nothing is put into the game "
               "folder unless you name a folder inside it.")
        .open(RS("show_drawer"), "banks")
        .open(RS("example_output"), "bank")
        .target(RS("drawer.compile"))
        .focus(RS("drawer.destination"))
        .missing("Compile bank is the last button beside the field in the Banks panel.");
    event_step(t, "Generate bank",
               "Generate bank opens the Banks panel and starts building the bank at once, just like Compile bank. Ctrl+B "
               "does the same. The message at the top says where the bank is when it is done.")
        .open(RS("example_output"), "bank")
        .target(RS("top.generate"))
        .missing("Generate bank is the gold button at the right of the top bar.");
    t.step("What you can do now",
           "You can now open, listen to, edit, batch and save sounds, and you know how a bank is built. The mixing "
           "tutorials cover buses, effects and game parameters.");
}
} // namespace
