// ReAudition tutorials, part 2: mixer, effect chains, EQ, effect library, presets, Flow and game parameters.
// Part 1 (sounds, events, banks, export) is tut_reaudition.cpp. Contract: research/tutorials/API.md.
// The example sound comes from tut_reaudition_mix_makers.inl, which tut_reaudition.cpp registers.
#include "foundation/ui_tutorial.hpp"

namespace
{
constexpr const char *kNeed = "This step uses the example sound, so your own sounds stay as they are.";

RSR_TUTORIAL_LESSON("reaudition.mix.example_open", "Open the example sound")
{
    t.step("Open the example sound",
           "These tutorials use a short sound made for them. Opening it replaces what is loaded in ReAudition, so save "
           "your own work first. Your files are not changed.")
        .target("reaudition.mix.project")
        .action("Click Do it for me. Or click Project, paste the path below and click Open.")
        .path("reaudition/mix_loop.wav")
        .missing("Project is in the bar at the top of ReAudition.")
        .on_state("reaudition.mix.example_open")
        .request("reaudition.load_example", "reaudition/mix_loop.wav")
        .wait_state("reaudition.mix.example_open");
}

RSR_TUTORIAL("reaudition.mix.basics", "reaudition", "Mixer basics",
             "Buses, faders, meters, mute and solo.")
{
    t.examples("reaudition");
    t.unsaved("reaudition.unsaved");

    t.step("What mixing is",
           "Mixing means deciding how loud each sound is and shaping its tone. It never changes the sound file. Your "
           "changes stay in memory until you click Save.");

    t.step("Open the Mix page",
           "ReAudition has 2 pages. Studio is where you edit sounds, and Mix is where you balance them.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "studio")
        .target("kit.segmented.mode")
        .action("Click Mix. Ctrl+Tab also switches between the 2 pages.")
        .missing("Studio and Mix are in the bar at the top of ReAudition.")
        .on_state("reaudition.mix.mixer_open")
        .request("reaudition.mix.show", "mixer");

    t.step("A bus is a shared channel",
           "A bus is a channel that sounds pass through. Every sound on a bus gets the same volume and effects, so 1 "
           "control can turn down all footsteps. Everything you hear passes through the bus called Master. A single "
           "WAV has only Master, while a Miles project from a game adds its own buses.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "mixer")
        .target("reaudition.mix.strips")
        .missing("The bus strips are in the lower half of the Mix page.");

    t.step("Read a channel strip",
           "Each bus has a vertical strip with its name at the top. The tall slider is the fader, which sets the "
           "volume. The bars beside it are the meter, which shows how loud the bus is right now.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "mixer")
        .target("reaudition.mix.strips")
        .missing("The bus strips are in the lower half of the Mix page.");

    t.step("Volume is measured in dB",
           "dB is short for decibel, the unit for sound level. 0 dB means unchanged, negative is quieter and positive "
           "is louder. About 6 dB down halves the height of the sound wave. At -96 dB you hear almost nothing.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "mixer")
        .target("reaudition.mix.gain_number")
        .focus("reaudition.mix.strips")
        .missing("The dB number is under the fader of the Master strip.");

    t.step("Listen first",
           "Always listen before you change something, so that you can judge what the change did. The meters move "
           "while the sound plays.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "mixer")
        .target("reaudition.mix.play")
        .focus("reaudition.mix.strips")
        .action("Click Play or pause.")
        .missing("The play button is in the bar at the top. In a narrow window it is in the transport row.")
        .on_state("reaudition.mix.playing")
        .request("reaudition.mix.apply", "play");

    t.step("Move the fader",
           "As you drag, the number under the fader changes and the sound gets quieter. The preview is recalculated "
           "after each change, so it can take a moment. Master stops at 0 dB, and other buses go up to +12 dB.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "mixer")
        .target("reaudition.mix.master_gain")
        .focus("reaudition.mix.strips")
        .action("Drag the Master fader down a little.")
        .missing("The fader is the tall slider in the Master strip on the Mix page.")
        .on_state("reaudition.mix.master_lower")
        .set_float("reaudition.mix.master_gain", -6.f);

    t.step("Mute a bus",
           "Mute silences a bus without moving its fader, so you can bring it back exactly as it was.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "mixer")
        .target("reaudition.mix.mute")
        .focus("reaudition.mix.strips")
        .action("Click M on the Master strip.")
        .missing("M is at the bottom of the Master strip on the Mix page.")
        .on_state("reaudition.mix.muted")
        .request("reaudition.mix.apply", "mute");

    t.step("Unmute it",
           "A muted bus shows a red M. A forgotten mute is a common reason for silence.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "mixer")
        .target("reaudition.mix.mute")
        .focus("reaudition.mix.strips")
        .action("Click M again.")
        .missing("M is at the bottom of the Master strip on the Mix page.")
        .on_state("reaudition.mix.unmuted")
        .request("reaudition.mix.apply", "unmute");

    t.step("Solo a bus",
           "S means solo. It silences every bus that is not soloed, so you hear 1 bus alone. It only makes a "
           "difference when there are several buses. Remember to turn it off again.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "mixer")
        .target("reaudition.mix.solo")
        .focus("reaudition.mix.strips")
        .missing("S is beside M at the bottom of the strip on the Mix page.");

    t.step("See the sound",
           "The spectrogram is a picture of the sound. Time runs from left to right, low notes are at the bottom, and "
           "brighter means louder. Integrated is the average loudness and True peak is the highest point. Keep the "
           "peak below 0 dB, or the sound can distort.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "mixer")
        .target("reaudition.mix.deck")
        .missing("The spectrogram fills the upper half of the Mix page.");

    t.step("Route gain and pan",
           "Click the dB number to open more settings. Route gain is a second volume control at the output of the bus. "
           "Pan moves the sound to the left or right.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "mixer")
        .target("reaudition.mix.gain_number")
        .focus("reaudition.mix.strips")
        .missing("The dB number is under the fader of the Master strip.");

    t.step("What a send is",
           "A send passes a copy of a bus to another bus, for example so that several buses share 1 reverb. Send sets "
           "how much is passed on. On buses other than Master, Send bus names the receiver. This preview stores the "
           "Send level but does not play it.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "mixer")
        .target("reaudition.mix.gain_number")
        .focus("reaudition.mix.strips")
        .missing("Click the dB number under the fader to see Send.");

    t.step("More mixer tools",
           "Click Mixer console to shrink the mixer, and again to bring it back. Move the mouse to the right end of "
           "this bar to show a menu button. In that menu, Browser shows the list of buses and Inspector shows the "
           "settings of the selected one.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "mixer")
        .target("reaudition.mix.console")
        .missing("Mixer console is the bar in the middle of the Mix page.");

    t.step("Mixer done",
           "You can now find a bus, set its level, mute it and read its meters. The next tutorial is Build an effect "
           "chain.");
}

RSR_TUTORIAL("reaudition.mix.chain", "reaudition", "Build an effect chain",
             "Add, order, bypass and remove effects.")
{
    t.examples("reaudition");
    t.unsaved("reaudition.unsaved");

    t.step("Effects and chains",
           "An effect changes the sound, for example by adding an echo. It is also called DSP, short for digital "
           "signal processing. Effects run in order from left to right, and that row is the signal chain. The order "
           "matters, because each effect works on the result of the one before it.");

    t.step("Open DSP chains",
           "This page shows the effect chain of the selected bus. The example has only the Master bus.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "studio")
        .target("reaudition.mix.tab_dsp")
        .action("Open the DSP chains tab.")
        .missing("DSP chains is in the row of tabs above the work area on the Studio page.")
        .on_state("reaudition.mix.dsp_open")
        .press("reaudition.mix.tab_dsp");

    t.step("Open the effect library",
           "The library has a card for every effect. Opening it does not change anything yet.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "rack")
        .target("kit.icon_button.library")
        .action("Click Add effect, the plus button.")
        .missing("Add effect is in the row of tools on the DSP chains page.")
        .on_state("reaudition.mix.library_open")
        .request("reaudition.mix.show", "library");

    t.step("Add a compressor",
           "A compressor turns loud moments down, which makes the whole sound more even. Clicking the title adds the "
           "effect to your chain and closes the library.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "library")
        .target("reaudition.mix.library_compress")
        .focus("reaudition.mix.library")
        .action("Click the title Compressor on its card.")
        .missing("Compressor is the first card in the effect library.")
        .on_state("reaudition.mix.has_compress")
        .request("reaudition.mix.apply", "add_compress");

    t.step("Read the card",
           "Each effect in the chain is a card. The small curve shows what it does, and the knobs are its main "
           "settings. Drag a knob up or down, and hold Shift for fine steps. Or double-click it, type a number and "
           "press Enter. Esc keeps the old value.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "rack")
        .target("reaudition.mix.cards")
        .missing("The effect cards are on the DSP chains page.");

    t.step("Change the threshold",
           "The threshold is the level above which the compressor works. A lower threshold means more of the sound is "
           "turned down. Ratio sets how strongly. At a ratio of 4, a sound 4 dB over the threshold comes out only 1 dB "
           "over.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "rack")
        .target("reaudition.mix.cards")
        .action("Drag the Thresh knob on the Compress card down.")
        .missing("The Compress card is on the DSP chains page.")
        .on_state("reaudition.mix.threshold_lower")
        .request("reaudition.mix.apply", "lower_threshold");

    t.step("Add a delay",
           "Delay repeats the sound like an echo. New effects go to the end of the chain, so this one comes after the "
           "compressor.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "library")
        .target("reaudition.mix.library_delay")
        .focus("reaudition.mix.library")
        .action("Click the title Delay on its card.")
        .missing("The Delay card is in the effect library. Click Add effect to open it.")
        .on_state("reaudition.mix.has_delay")
        .request("reaudition.mix.apply", "add_delay");

    t.step("Hear the chain",
           "The sound now passes through the compressor first and then through the delay.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "rack")
        .target("reaudition.mix.play")
        .focus("reaudition.mix.cards")
        .action("Click Play or pause.")
        .missing("The play button is in the bar at the top. In a narrow window it is in the transport row.")
        .on_state("reaudition.mix.playing")
        .request("reaudition.mix.apply", "play");

    t.step("Compare with bypass",
           "Bypass keeps an effect in the chain but stops it from changing the sound. Switch it on and off to check "
           "that the effect really helps.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "rack")
        .target("reaudition.mix.cards")
        .action("Click the small coloured box at the left of the Delay title.")
        .missing("The Delay card is on the DSP chains page.")
        .on_state("reaudition.mix.delay_bypassed")
        .request("reaudition.mix.apply", "bypass_delay");

    t.step("Change the order",
           "The effect you drop moves to the end of the row. Now the delay runs first, and the compressor evens out "
           "the echoes too. Hold Ctrl as you release the mouse button to make a copy instead.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "rack")
        .target("reaudition.mix.cards")
        .action("Drag the Compress title onto the row of cards and release it.")
        .missing("The Compress card is on the DSP chains page.")
        .on_state("reaudition.mix.compress_last")
        .request("reaudition.mix.apply", "compress_last");

    t.step("Compare 2 versions",
           "A/B gives the selected effect 2 sets of settings. Change something, click A/B, then change it differently. "
           "Click A/B to switch between them and stay on the better one.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "rack")
        .target("reaudition.mix.ab")
        .missing("A/B is above the large curve on the DSP chains page. Select an effect to see it.");

    t.step("Parallel paths",
           "A path is a second chain beside the first. Both get the same input, and their results are added together. "
           "This lets you mix a clean sound with a heavily processed one. A bus has up to 8 paths with 8 effects each.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "rack")
        .target("kit.icon_button.newPath")
        .action("Click Add path.")
        .missing("Add path is in the row of tools on the DSP chains page.")
        .on_state("reaudition.mix.two_paths")
        .request("reaudition.mix.apply", "add_path");

    t.step("See all paths as Lanes",
           "Rack shows 1 path in detail. Lanes shows all paths, one below the other, each with its own Path gain.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "rack")
        .target("reaudition.mix.lanes")
        .action("Click Lanes.")
        .missing("Rack and Lanes are at the right end of the row of tabs on the Studio page.")
        .on_state("reaudition.mix.lanes_open")
        .request("reaudition.mix.show", "lanes");

    t.step("Remove an effect",
           "Remove effect, the bin button, takes the selected effect out of the chain. It stays available in the "
           "library. Effects have no undo, so use Bypass when you are not sure.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "rack_full")
        .target("kit.icon_button.delete")
        .missing("Remove effect is above the large curve on the DSP chains page. Select an effect to see it.");

    t.step("Chain done",
           "You can now build a chain, change its order and compare versions. Next is Shape the tone with EQ, the "
           "effect you will use most.");
}

RSR_TUTORIAL("reaudition.mix.eq", "reaudition", "Shape the tone with EQ",
             "Bands, filter types, analyser and inspector.")
{
    t.examples("reaudition");
    t.unsaved("reaudition.unsaved");

    t.step("What an EQ does",
           "EQ is short for equaliser. It makes chosen parts of a sound louder or quieter, from deep bass to bright "
           "treble. These parts are called frequencies and are measured in Hz. Low numbers are deep and high numbers "
           "are bright.");

    t.step("Add an EQ",
           "The EQ is an effect like any other, so you add it from the effect library.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "library")
        .target("reaudition.mix.library_eq")
        .focus("reaudition.mix.library")
        .action("Click the title EQ on its card.")
        .missing("EQ is the last card in the effect library. Scroll down to it.")
        .on_state("reaudition.mix.has_eq")
        .request("reaudition.mix.apply", "add_eq");

    t.step("Read the graph",
           "Low frequencies are on the left and high ones on the right. The 0 dB line means no change. Where the curve "
           "is above it the sound gets louder, and where it is below it the sound gets quieter.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "eq")
        .target("reaudition.mix.eq_graph")
        .missing("The graph is on DSP chains while the EQ effect is selected.");

    t.step("Drag a band",
           "Each numbered dot is an EQ band, which adjusts 1 area of the sound. Drag left or right to choose the "
           "frequency, and up or down to set the gain, which is how much louder or quieter it gets.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "eq")
        .target("reaudition.mix.eq_graph")
        .action("Drag a numbered dot.")
        .missing("The graph is on DSP chains while the EQ effect is selected.")
        .on_state("reaudition.mix.band_moved")
        .request("reaudition.mix.apply", "move_band");

    t.step("Make it wide or narrow",
           "Q sets how wide a band reaches. A high Q changes a narrow range, and a low Q changes a broad one.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "eq")
        .target("reaudition.mix.eq_graph")
        .focus("reaudition.mix.eq_rows")
        .action("Point at the dot and turn the mouse wheel, or drag the Q knob in the row below.")
        .missing("The graph is on DSP chains while the EQ effect is selected.")
        .on_state("reaudition.mix.q_changed")
        .request("reaudition.mix.apply", "change_q");

    t.step("Bands that boost and cut",
           "Each band has a filter type, which decides how it changes the sound. ParametricEQ, called Peak in the "
           "rows, raises or lowers 1 area. Bandpass keeps only a slice in the middle, like a small radio. Width sets "
           "the size of that slice.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "eq")
        .target("reaudition.mix.eq_graph")
        .focus("reaudition.mix.eq_rows")
        .missing("The graph is on DSP chains while the EQ effect is selected.");

    t.step("Bands that remove",
           "Highpass removes what is below its frequency, which helps against rumble. Lowpass removes what is above "
           "it, which makes a sound muffled or distant.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "eq")
        .target("reaudition.mix.eq_graph")
        .focus("reaudition.mix.eq_rows")
        .action("Right-click a dot to switch to the next band type.")
        .missing("The graph is on DSP chains while the EQ effect is selected.")
        .on_state("reaudition.mix.band_type_changed")
        .request("reaudition.mix.apply", "set_highpass");

    t.step("Band faders and rows",
           "Each band also has a fader and a row of knobs, so you do not have to drag the dot. The fader of a Peak "
           "band sets the gain. On the other types it sets the frequency, because they have no gain. To set a knob "
           "exactly, double-click it, type a number and press Enter.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "eq")
        .target("reaudition.mix.eq_rows")
        .focus("reaudition.mix.eq_graph")
        .missing("The rows are under the graph of the selected EQ effect.");

    t.step("Add a second band",
           "1 EQ holds up to 12 bands. Use a separate band for each problem you want to fix.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "eq_inspector")
        .target("reaudition.mix.eq_inspector")
        .focus("reaudition.mix.eq_graph")
        .action("Click Add band, the plus button. In a wide window, right-click the plus button above the graph.")
        .missing("The band controls are in the panel on the right of DSP chains. Turn on Inspector to see them.")
        .on_state("reaudition.mix.two_bands")
        .request("reaudition.mix.apply", "add_band");

    t.step("Calculated or measured",
           "Analytic draws the curve calculated from your settings. Measured analyses the real sound instead. Pre "
           "means before the EQ and Post means after it, so Measured with Post shows your result.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "eq")
        .target("reaudition.mix.eq_measured")
        .focus("reaudition.mix.eq_graph")
        .action("Click Measured.")
        .missing("Measured is above the EQ graph on DSP chains.")
        .on_state("reaudition.mix.measured")
        .request("reaudition.mix.apply", "measure");

    t.step("Compare with bypass",
           "Bypass lets you hear the sound without the EQ. Click it again to switch the EQ back on. A louder sound "
           "often seems better, so keep both at a similar level when you compare.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "eq")
        .target("reaudition.mix.bypass")
        .focus("reaudition.mix.eq_graph")
        .missing("Bypass is above the EQ graph on DSP chains.");

    t.step("The Miles parameters",
           "Miles is the sound system inside the game. This panel lists the settings of the selected band under the "
           "names Miles uses, such as center_hz and gain_db, with the allowed range.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "eq_inspector")
        .target("reaudition.mix.eq_inspector")
        .missing("The panel is on the right of DSP chains. Turn on Inspector to see it.");

    t.step("EQ done",
           "A good habit is to turn down what disturbs you before you turn up what you like. Next is the Tour of the "
           "effect library.");
}

RSR_TUTORIAL("reaudition.mix.effects", "reaudition", "Tour of the effect library",
             "What each effect does.")
{
    t.examples("reaudition");
    t.unsaved("reaudition.unsaved");

    t.step("Open the library",
           "Every card is a working editor. You can drag the handles in its graph and type in its fields before you "
           "add it.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "rack")
        .target("kit.icon_button.library")
        .action("Click Add effect, the plus button.")
        .missing("Add effect is in the row of tools on the DSP chains page.")
        .on_state("reaudition.mix.library_open")
        .request("reaudition.mix.show", "library");

    t.step("Find an effect",
           "Only matching cards stay on screen. This field only searches and does not change your sound.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "library_search")
        .target("reaudition.mix.library_filter")
        .focus("reaudition.mix.library")
        .action("Type delay in Filter effects.")
        .missing("Filter effects is at the top right of the effect library.")
        .on_state("reaudition.mix.filter_used")
        .type("reaudition.mix.library_filter", "delay");

    t.step("Show everything again",
           "When the field is empty, every card is shown.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "library_search")
        .target("reaudition.mix.library_filter")
        .focus("reaudition.mix.library")
        .action("Clear the field.")
        .missing("Filter effects is at the top right of the effect library.")
        .on_state("reaudition.mix.filter_empty")
        .request("reaudition.mix.apply", "clear_filter");

    t.step("Level effects",
           "Compressor makes loud and quiet parts more even. Gate turns the sound down when it falls below its "
           "threshold, which hides noise in pauses. Gain only makes the sound louder or quieter. Waveshaper bends the "
           "wave itself, which adds distortion.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "library")
        .target("reaudition.mix.library")
        .missing("Click Add effect on DSP chains to open the effect library.");

    t.step("Space effects",
           "Delay repeats the sound, and Feedback sets how long the repeats go on. Reverb adds the echo of a room, and "
           "Decay sets how long the room rings.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "library")
        .target("reaudition.mix.library")
        .missing("Click Add effect on DSP chains to open the effect library.");

    t.step("Copy a real place",
           "Convolution gives your sound the acoustics of a real place, taken from a short recording called an "
           "impulse. It needs an impulse WAV with the same sample rate as your sound. The sample rate is how many "
           "times per second a sound was measured.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "library")
        .target("reaudition.mix.library")
        .missing("Click Add effect on DSP chains to open the effect library.");

    t.step("Filter effects",
           "Low-pass keeps what is below its cutoff, and High-pass keeps what is above it. Band-pass keeps a slice "
           "around its centre. LFE low-pass is a steeper low-pass for deep bass. LFE means low-frequency effects, the "
           "bass channel.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "library")
        .target("reaudition.mix.library")
        .missing("Click Add effect on DSP chains to open the effect library.");

    t.step("Movement effects",
           "Chorus adds a slowly wavering copy, so 1 sound seems like several. Flanger uses a much shorter delay and "
           "gives a sweeping, metallic tone. Rate sets the speed and Depth sets the strength.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "library")
        .target("reaudition.mix.library")
        .missing("Click Add effect on DSP chains to open the effect library.");

    t.step("Undo your experiments",
           "Default on a card resets the settings of that card. Use it when an experiment sounds wrong.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "library")
        .target("reaudition.mix.library_default")
        .focus("reaudition.mix.library")
        .missing("Default is beside the title of each card in the effect library.");

    t.step("Close the library",
           "This returns you to the chain without adding anything.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "library")
        .target("reaudition.mix.library")
        .action("Press Esc.")
        .missing("The library is already closed.")
        .on_state("reaudition.mix.library_closed")
        .request("reaudition.mix.show", "rack");
}

RSR_TUTORIAL("reaudition.mix.presets", "reaudition", "Save and reuse a chain",
             "Presets in memory, on disk and as text.")
{
    t.examples("reaudition");
    t.unsaved("reaudition.unsaved");

    t.step("What a preset is",
           "A preset is a saved copy of all paths and effects on a bus. Use it to give another bus the same "
           "sound.");

    t.step("Add something to save",
           "A preset is only useful when the chain has at least 1 effect.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "library")
        .target("reaudition.mix.library_eq")
        .focus("reaudition.mix.library")
        .action("Click the title EQ, or any other effect.")
        .missing("The effect library opens with Add effect on DSP chains.")
        .on_state("reaudition.mix.has_effect")
        .request("reaudition.mix.apply", "add_eq");

    t.step("Name it",
           "Typing a name does not save anything yet.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "presets")
        .target("reaudition.mix.preset_name")
        .action("Type Tutorial tone in the Preset field.")
        .missing("The Preset field is in the row of tools on DSP chains.")
        .on_state("reaudition.mix.preset_named")
        .type("reaudition.mix.preset_name", "Tutorial tone");

    t.step("Keep it for this session",
           "Save as keeps the preset in memory while this sound is open. It does not write a file.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "presets")
        .target("reaudition.mix.preset_save_as")
        .focus("reaudition.mix.preset_name")
        .action("Click Save as.")
        .missing("Click Preset options, the button with 3 dots, to see Save as.")
        .on_state("reaudition.mix.preset_stored")
        .request("reaudition.mix.apply", "store_preset");

    t.step("Empty the chain",
           "Reset removes every effect and path from the chain. Your preset is kept.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "presets")
        .target("reaudition.mix.preset_reset")
        .action("Click Reset.")
        .missing("Click Preset options, the button with 3 dots, to see Reset.")
        .on_state("reaudition.mix.chain_empty")
        .request("reaudition.mix.apply", "reset_chain");

    t.step("Load the preset",
           "Restore loads the preset named in the field, and the chain comes back. The arrows beside the name "
           "step through all your presets.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "presets")
        .target("reaudition.mix.preset_restore")
        .focus("reaudition.mix.preset_name")
        .action("Click Restore.")
        .missing("Click Preset options, the button with 3 dots, to see Restore.")
        .on_state("reaudition.mix.has_effect")
        .request("reaudition.mix.apply", "restore_preset");

    t.step("Save it to disk yourself",
           "Save writes a settings file next to the example, in the tutorial folder. Its name ends in "
           ".reverberate.json, and it replaces any older settings file of the example. It holds your mix, chains and "
           "presets. The WAV is not changed.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "presets")
        .target("kit.icon_button.save")
        .action("Click Save, the button after the pin, if you want this file. Otherwise skip this step.")
        .missing("Save is in the row of tools on DSP chains. It needs a name in the Preset field.")
        .on_click();

    t.step("Share it as text",
           "Export JSON copies the chain to the clipboard as text, so you can paste it into a message. Import JSON "
           "reads it back from the clipboard. Export replaces whatever was on the clipboard.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "presets")
        .target("reaudition.mix.preset_export")
        .missing("Click Preset options, the button with 3 dots, to see Export JSON.");
}

RSR_TUTORIAL("reaudition.mix.flow", "reaudition", "Follow the signal in Flow",
             "Events, actions, sounds, buses and output.")
{
    t.examples("reaudition");
    t.unsaved("reaudition.unsaved");

    t.step("Turn on the mixer view",
           "Flow draws the route a sound takes. The full picture is shown when Mixer is on.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "studio")
        .target("reaudition.mix.mixer_toggle")
        .action("Click Mixer.")
        .missing("Mixer is beside the tabs on the Studio page. It is hidden in a narrow window.")
        .on_state("reaudition.mix.mixer_view")
        .request("reaudition.mix.show", "studio_mixer");

    t.step("Open Flow",
           "You stay in Studio, and nothing in your sound changes.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "studio_mixer")
        .target("reaudition.mix.tab_flow")
        .action("Open the Flow tab.")
        .missing("Flow is in the row of tabs above the work area on the Studio page.")
        .on_state("reaudition.mix.flow_open")
        .press("reaudition.mix.tab_flow");

    t.step("Read it left to right",
           "The Event is what the game asks for by name. It runs 1 or more actions, and a Play action plays a Sound. "
           "The sound goes into a Bus, and the bus goes to Output, which is what you hear.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "flow")
        .target("reaudition.mix.flow_graph")
        .missing("The picture fills the Flow tab on the Studio page.");

    t.step("Select a box",
           "Each box is called a node. The panel on the right shows the settings of the selected node.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "flow")
        .target("reaudition.mix.flow_sound")
        .focus("reaudition.mix.flow_graph")
        .action("Click the Sound node.")
        .missing("The Sound node is in the middle of the picture on the Flow tab.")
        .on_state("reaudition.mix.sound_node_selected")
        .request("reaudition.mix.apply", "select_sound");

    t.step("Add an action",
           "After this, the event does 2 things. The new action plays the selected sound.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "flow")
        .target("reaudition.mix.action_tools")
        .focus("reaudition.mix.flow_graph")
        .action("Click Action tools, the plus button, then Add action.")
        .missing("Action tools is at the top right of the Flow tab.")
        .on_state("reaudition.mix.two_actions")
        .request("reaudition.mix.apply", "add_action");

    t.step("Where the lines come from",
           "You do not draw the lines by hand, because they follow the settings. When you change the target of an "
           "action or the output bus of a sound, the line moves.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "flow")
        .target("reaudition.mix.flow_graph")
        .missing("The picture fills the Flow tab on the Studio page.");

    t.step("Tidy the picture",
           "Drag an action node to move it. This changes only the picture, never the sound. Fit graph puts the "
           "nodes back.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "flow")
        .target("reaudition.mix.fit_graph")
        .focus("reaudition.mix.flow_graph")
        .missing("Fit graph is at the top right of the picture on the Flow tab.");

    t.step("The same thing as a table",
           "Matrix lists the actions as rows. Pre-delay is the wait before an action starts, in ms. 1000 ms is 1 "
           "second.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "flow")
        .target("reaudition.mix.matrix")
        .focus("reaudition.mix.flow_graph")
        .action("Click Matrix.")
        .missing("Matrix is at the top right of the picture on the Flow tab.")
        .on_state("reaudition.mix.matrix_open")
        .request("reaudition.mix.show", "matrix");

    t.step("Jump to the effects",
           "This is a quick way from the picture to the effect chain of a bus.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "flow")
        .target("reaudition.mix.flow_graph")
        .action("Double-click the Bus node or the Output node.")
        .missing("The picture fills the Flow tab on the Studio page.")
        .on_state("reaudition.mix.dsp_open")
        .request("reaudition.mix.show", "rack");
}

RSR_TUTORIAL("reaudition.mix.params", "reaudition", "Link sound to the game",
             "Game parameters and curves.")
{
    t.examples("reaudition");
    t.unsaved("reaudition.unsaved");

    t.step("What a game parameter is",
           "A game parameter is a number the game changes while you play, such as distance or speed. Linking it to a "
           "sound setting makes the sound react, for example by getting quieter with distance.");

    t.step("What works today",
           "The curves here are for planning only. You do not hear them in this preview, and Save does not write them "
           "to a file. Write the values down if you want to keep them.");

    t.step("Open the curves",
           "RTPC stands for real-time parameter control. It links a game parameter to a sound setting.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "rack_tools")
        .target("reaudition.mix.rtpc")
        .action("Click RTPC.")
        .missing("RTPC is in the row of tools on DSP chains.")
        .on_state("reaudition.mix.curves_open")
        .request("reaudition.mix.show", "curves");

    t.step("Name the parameter",
           "The curve appears as soon as the field contains a name.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "curves")
        .target("reaudition.mix.parameter")
        .action("Type Distance in the Game parameter field.")
        .missing("The Game parameter field is on DSP chains while RTPC is on.")
        .on_state("reaudition.mix.parameter_named")
        .type("reaudition.mix.parameter", "Distance");

    t.step("Choose what it changes",
           "Choose the setting that the parameter controls. Gain is volume, and Pitch is how high or low the sound is. "
           "Send, Route gain and Distance work the same way.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "curves")
        .target("reaudition.mix.parameter_target")
        .focus("reaudition.mix.parameter")
        .missing("The settings are in a row above the graph. Type a parameter name first.");

    t.step("Draw the curve",
           "The lowest input is on the left and the highest on the right. Higher points give a higher result. If you "
           "pull the right point down, the setting gets lower as the number grows.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "curves")
        .target("reaudition.mix.parameter_curve")
        .action("Drag any of the 5 points up or down.")
        .missing("The graph appears after you type a name in Game parameter.")
        .on_state("reaudition.mix.curve_changed")
        .request("reaudition.mix.apply", "bend_curve");

    t.step("Choose the shape",
           "Linear draws straight lines between the points. Smooth rounds them. Step holds each value and then "
           "jumps to the next.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "curves")
        .target("reaudition.mix.parameter_smooth")
        .focus("reaudition.mix.parameter_curve")
        .action("Click Smooth.")
        .missing("Linear, Smooth and Step are above the graph. Type a parameter name first.")
        .on_state("reaudition.mix.curve_smooth")
        .request("reaudition.mix.apply", "smooth_curve");

    t.step("Test an input",
           "The vertical line marks the input value and shows which part of the curve it uses.")
        .need("reaudition.mix.example_open", kNeed)
        .open("reaudition.mix.show", "curves")
        .target("reaudition.mix.parameter_curve")
        .action("Hold Shift and drag across the graph.")
        .missing("The graph appears after you type a name in Game parameter.")
        .on_state("reaudition.mix.live_changed")
        .request("reaudition.mix.apply", "move_live");

    t.step("All done",
           "You now know the mixer, chains, EQ, presets, Flow and game parameters. Go back to the Sound tab to "
           "continue with your sound.");
}

} // namespace
