# Sound

ReAudition edits sounds, mixes them and generates sound banks.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md).

## Jobs on this page

- [ReAudition: around the window](#reaudition-around-the-window)
- [Listen and compare](#listen-and-compare)
- [Edit 1 sound](#edit-1-sound)
- [Find sounds and events](#find-sounds-and-events)
- [Work with several clips](#work-with-several-clips)
- [Change many sounds at once](#change-many-sounds-at-once)
- [Save and generate a bank](#save-and-generate-a-bank)
- [Mix: volume, mute and solo](#mix-volume-mute-and-solo)
- [Build an effect chain](#build-an-effect-chain)
- [Every effect in the library](#every-effect-in-the-library)
- [Shape the tone with EQ](#shape-the-tone-with-eq)
- [Save and reuse a chain](#save-and-reuse-a-chain)
- [Follow the signal in Flow](#follow-the-signal-in-flow)
- [Link sound to the game](#link-sound-to-the-game)

## ReAudition: around the window

Sounds, events, banks and the parts of the page.

1. **What ReAudition is.** ReAudition is where you prepare sounds for a game. A sound, also called a sample, is 1 audio recording. Here you can trim it, change its volume and listen to the result.
2. **Sounds and events.** A game does not play an audio file directly. It asks for an event by name, such as Door_Open, and the event decides which sound plays and when.
3. **Banks, buses and projects.** A bank is 1 file that holds many sounds and events, ready for the game. A bus is a channel that several sounds pass through, so you can adjust them together. A project is the editable list of sounds and events that a bank is built from.
4. **Open the Project panel.** Click Project. This panel is where you open your work. It accepts a project, a bank or a WAV file. WAV is a common audio format, usually uncompressed.
5. **Choose the file to open.** This field takes the path of a file, which is its full location on your computer. Browse beside it lets you choose a file and opens it at once. You can also drag a file from Windows onto ReAudition. Filling in the field does not open the file yet.
6. **Open the sound.** Click Open. Open loads the file. It replaces what is loaded in ReAudition now, and any unsaved edits are lost. The file itself is not changed.
7. **The lists on the left.** The left side lists what is loaded. Audio shows sounds, Events shows events, Buses shows channels, and Library shows effects you can add to a bus.
8. **The work area.** Click Sound. The tabs in the middle change what you work on. Sound shows the waveform of 1 sound. Event, Flow, DSP chains and Batch are other views of the same work.
9. **Read the waveform.** Time runs from left to right. Tall parts are loud and flat parts are silent.
10. **Hear it.** Click Play. Play starts the selected sound on this computer, without a game. The first time can take a moment while the preview is prepared.
11. **The Inspector.** Click the Inspector button. The Inspector on the right holds the settings of whatever you selected. This button hides it when you need more room, and shows it again.
12. **Find a command.** Click the Find commands button. This button opens a bar with common actions such as Play, Batch and Project. Use it when you cannot remember where a command is.

## Listen and compare

Use the playback controls: play, pause, loop, range and preview volume.

1. **Play and Stop.** Click Play. The row at the bottom controls playback. Play starts the sound, and Stop ends it and returns to the beginning. The Space key does both.
2. **Loop.** Click Loop to turn it on. Loop repeats the sound until you stop it. It is useful when you want to keep hearing the sound while you change a setting.
3. **Pause.** Click Play, then click Pause. Pause holds the sound at its current position. Click the same button again to continue from there.
4. **Move through the sound.** Drag the bar. This bar shows the playback position in seconds. Drag it to start from another point.
5. **Play only part of a sound.** This button switches between Full and In to Out. Full plays everything, and In to Out plays only the range between 2 marks. You learn to set the marks in Work with several clips.
6. **Set the preview volume.** Drag the slider to about -12 dB. This slider changes only how loud the preview is, not the sound itself. Volume is measured in dB, short for decibels: 0 is normal and lower numbers are quieter.
7. **Normalize audition.** Click Normalize audition. Normalize audition evens out the volume of different sounds while you listen, which makes them easier to compare. It does not change the sounds.
8. **The time display.** The first number is the current time and the second is the full length, both in minutes and seconds.
9. **Stop.** Click Stop. Stop playback before you continue.

## Edit 1 sound

Trim, fade, move, split and reverse a clip, and change its volume.

1. **What a clip is.** The block on this tab is a clip. A clip is the part of a sound that is used, together with its own settings. Editing a clip never changes the WAV file.
2. **The playhead.** Click the middle of the ruler. The strip with numbers is the ruler, marked in seconds. The vertical line is the playhead. It marks the place where a clip is split.
3. **Zoom in.** Point at the ruler and turn the mouse wheel up. Zooming in shows a shorter stretch of time in more detail, which helps you make exact cuts. The view follows the playhead.
4. **Fit.** Click Fit. Fit shows the whole sound again.
5. **Wave, Spectrum and Both.** Click Wave. Wave shows loudness over time. Spectrum shows pitch, from low at the bottom to high at the top. Both shows the 2 together.
6. **Trim the start.** Drag the left edge of the clip to the right, below its name. Trimming hides part of a sound. Use it to remove silence at the start, so the sound is heard as soon as the game asks for it.
7. **Trim the end.** Drag the right edge of the clip to the left, below its name. The right edge works the same way. Silence at the end wastes space in the bank.
8. **Add a fade.** Drag the top right corner of the clip to the left. A fade changes the volume gradually. A short fade prevents a click where a sound starts or stops.
9. **Make it quieter.** Drag the top strip of the clip down. The top strip of the clip, where its name is, controls volume. Drag it down for quieter or up for louder. The Inspector shows the value as Volume dB.
10. **Move the clip.** Drag the middle of the clip to the right. Moving a clip to the right makes it start later. Hold Ctrl as you release the mouse button to leave a copy in the old place.
11. **Split the clip.** Click the ruler above the middle of the clip, then click Split. Split cuts the clip at the playhead into 2 clips that you can edit separately. The new one appears in the Audio list with split at the end of its name.
12. **Undo.** Click Undo. Undo takes back the last clip edit. ReAudition keeps only 1 step, so a second click brings the edit back. Settings changed in the Inspector are not covered.
13. **Reverse.** Click Reverse. Reverse plays the clip backwards. Undo does not cover it, so click Reverse again to turn it off.
14. **Exact values.** Drag Pitch st to about 3. The Inspector shows the same settings as numbers. Drag a number to change it, or hold Ctrl and click it to type a value. Pitch st is in semitones. 1 semitone is the distance between 2 neighbouring piano keys.
15. **Variation and repeats.** Pitch random changes the pitch slightly each time the sound plays, so a repeated sound is less monotonous. Repeat sets how many times the clip plays.
16. **Hear the result.** Click Play. Play uses all your edits. You can go back to any earlier step and try another value.

## Find sounds and events

Filter the lists, use takes, and see what an event contains.

1. **The Audio list.** Audio lists every sound in the open work, with its length on the right.
2. **Filter by name.** Type part of what you are looking for. A real bank can hold thousands of sounds. Type part of a name to show only the names that match.
3. **Select a sound.** Click a sound. Clicking a sound selects it and opens it on the Sound tab.
4. **Clear the filter.** Delete the text in the filter field. With an empty filter, the list shows everything again.
5. **Takes.** Click step to open or close the group. Names that end in a number, such as `step_1` and `step_2`, are shown as 1 group. They are takes, which are versions of the same sound. Playing a different take each time sounds more natural.
6. **How a take is chosen.** Click Sequence. Random picks any take. Sequence plays them in order. Switch lets the game choose, for example by the type of ground.
7. **Include a sound.** Click the mark in front of a sound to turn it off, then on again. The mark in front of a name includes that sound in lanes and batch work. Those views show or change only the included sounds.
8. **Add your own audio.** Click the Add button. The Add button opens the Project panel, where you choose a file. ReAudition opens 1 file at a time, and the new file replaces what is loaded.
9. **The Events list.** This project has 3 events. An event is the name the game asks for. The number on the right is how many actions it has.
10. **Look inside an event.** An event is a list of actions. The most common action is Play, which starts 1 sound. This event plays a step, then a second step 500 ms later. 1000 ms is 1 second.
11. **Hearing events.** Events are played by Miles, the audio system that uses these banks. This needs the files of a game that uses Miles. While Preview on click is on, clicking an event also plays it.
12. **The Buses list.** Buses lists the channels that sounds pass through. Every sound ends up in Master, the last channel before your speakers.
13. **Banks from your games.** Click Banks. Banks lists the Miles banks found on this computer. Click one to open it. A bank that belongs to a game opens as Read only, so you can look and listen without changing it. The list is empty when no such game is installed.

## Work with several clips

Cut a recording into sounds, line clips up in time and add actions.

1. **Clips side by side.** Click Lanes. Single shows 1 clip. Lanes gives every included clip its own row, so you can line the clips up in time.
2. **Play 1 lane.** Click Play in the row of a sound. The Play button in a row plays that clip. The preview plays only the selected clip, not all rows together.
3. **The editing tools.** Click Edit. In Lanes, the Edit button shows the editing tools. They are the same tools you see in Single.
4. **Grid.** Click Grid to turn it on. With Grid on, the playhead and marks snap to steps of 0.05 seconds. Use it to place cuts at even distances.
5. **Zero crossings.** Click Zero crossings to turn it on. A cut in the middle of a loud wave can make a click. Zero crossings moves each cut to the nearest point where the wave crosses the zero line.
6. **Ripple.** Click Ripple to turn it on. With Ripple on, moving a clip also moves every clip that starts later, so the gaps between them stay the same.
7. **Mark a range with Razor.** Click Razor, then drag along the ruler. With Razor on, dragging on the ruler marks a range instead of moving the playhead. In is the start of the range and Out is the end.
8. **Play the range.** Click the button until it says In to Out. In to Out plays only the marked range. Full plays everything.
9. **Open a long recording.** Many sounds are often recorded in 1 file. The next steps cut such a recording into separate clips. Opening it replaces the clips you see now.
10. **Dynamic split.** Click Dynamic split to turn it on. Dynamic split finds the separate sounds in a recording. At first it only shows where it would cut.
11. **Choose where to cut.** Click Remove silence to turn it on. Transients cuts where a sound starts suddenly. Remove silence also cuts where a sound ends, and drops the silent pieces.
12. **Fine tuning.** Silence sets how quiet a part must be to count as silent. Min ms is the shortest piece allowed. Pad ms leaves a little room around each cut. Drag a dial up or down to change its value.
13. **Make the cuts.** Click Apply splits. Apply splits makes the cuts in ReAudition. The WAV file is not changed, and Undo takes the cuts back. The new clips appear in the Audio list.
14. **The Event view.** The Event tab with Lanes shows the clips as parts of 1 event. Here you decide when each sound starts after the game asks for the event.
15. **M and S.** M mutes and S solos. Solo silences the other buses. Both act on the bus the row plays through, so rows on the same bus change together.
16. **Add an action.** Click the Add Play action button. This button adds a Play action for the selected clip to the event, at the playhead. The Inspector then shows its settings.
17. **Kinds of action.** Click Set RTPC. Play starts a sound. Switch and Set RTPC change values that sounds can react to, and Break ends a repeating sound. RTPC is short for real-time parameter control, a number the game sends while it runs.
18. **Time an action.** Actions other than Play get their own row below the clips. To change how long the action waits, drag the row sideways or use Pre-delay ms in the Inspector.

## Change many sounds at once

Use Batch to trim, level, fade and rename every included sound.

1. **What Batch does.** Click Batch. Batch applies the same list of changes to every sound you include. It saves time and keeps the sounds consistent.
2. **Include every sound.** Click the button that counts the selected sounds. This button shows how many sounds are included. Click it to include all of them. To include or leave out 1 sound, click its waveform in the table.
3. **Read the table.** Peak is the loudest moment of a sound. Loudness is how loud it seems on average, measured in LUFS. For both, lower numbers are quieter. Red in the waveform marks silence that will be trimmed.
4. **The list of steps.** Each line in the Inspector is a step. The steps that are on run from top to bottom. Trim silence cuts quiet ends, Normalize sets the peak and Loudness match sets the average loudness.
5. **Leave a step out.** Click Pitch random. Click a step to turn it on or off. Pitch random gives each play a slightly different pitch, which may not suit every sound.
6. **Add a step.** Click the long button to see the next kind. The long button shows which kind of step will be added. Click it to go through the kinds. Add step then puts that step at the end of the list.
7. **Apply the steps.** Click Apply. Apply changes the settings of every included sound in ReAudition. No audio file is changed. The Undo button beside it reverts the changes.
8. **Before and after.** Click Preview before and after to turn it on. With Preview before and after on, the table measures the selected sound with its changes. With it off, the table shows the original.
9. **Undo the batch.** Click the Undo button. Undo returns all sounds to how they were before the last Apply.

## Save and generate a bank

Save your settings, copy a project and learn what each output button writes.

1. **Your edits are separate from the WAV.** ReAudition never writes to the WAV file you opened. Your edits stay in memory until you save them.
2. **Save preview settings.** Click Save preview settings. This writes 1 small file beside the open file, with the same name and .reverberate.json at the end. It replaces an older one. ReAudition reads it the next time you open the sound. Ctrl+S does the same.
3. **The Banks panel.** Click Banks. A bank is built from a project. The buttons in the Banks panel check a project, copy it and build the bank.
4. **Where the result goes.** This field names the result. For Save copy, it is a new JSON file beside the project. For Compile bank, it is a new folder.
5. **Save copy.** Click Save copy. Save copy writes the project to the new file and refuses a name that is already in use. It saves the project as you opened it, without the clip edits you made in ReAudition.
6. **Validate.** Validate builds the bank in a temporary folder and then removes it. Use it to find mistakes before you build the real one. It needs the files of a game that uses Miles and reports an error without them.
7. **Compile bank.** Compile bank creates the folder named in the field and writes the bank there. It refuses a folder that already exists. It also needs the files of a game that uses Miles. Nothing is put into the game folder unless you name a folder inside it.
8. **Generate bank.** Generate bank opens the Banks panel. If the field already holds a name, it also starts building the bank at once, just like Compile bank. Ctrl+B does the same, so check the field first.
9. **What you can do now.** You can now open, listen to, edit, batch and save sounds, and you know how a bank is built.

## Mix: volume, mute and solo

Balance the buses.

1. **What mixing is.** Mixing means deciding how loud each sound is and shaping its tone. It never changes the sound file. Your changes stay in memory until you click Save.
2. **Open the Mix page.** Click Mix. Ctrl+Tab also switches between the 2 pages. ReAudition has 2 pages. Studio is where you edit sounds, and Mix is where you balance them.
3. **A bus is a shared channel.** A bus is a channel that sounds pass through. Every sound on a bus gets the same volume and effects, so 1 control can turn down all footsteps. Everything you hear passes through the bus called Master. A single WAV has only Master, while a Miles project from a game adds its own buses.
4. **Read a channel strip.** Each bus has a vertical strip with its name at the top. The tall slider is the fader, which sets the volume. The bars beside it are the meter, which shows how loud the bus is right now.
5. **Volume is measured in dB.** dB is short for decibel, the unit for sound level. 0 dB means unchanged, negative is quieter and positive is louder. About 6 dB down halves the height of the sound wave. At -96 dB you hear almost nothing.
6. **Listen first.** Click Play or pause. Always listen before you change something, so that you can judge what the change did. The meters move while the sound plays.
7. **Move the fader.** As you drag, the number under the fader changes and the sound gets quieter or louder. The preview is recalculated after each change, so it can take a moment. Master stops at 0 dB, and other buses go up to +12 dB.
8. **Mute a bus.** Mute, the M on a strip, silences a bus without moving its fader, so you can bring it back exactly as it was. A muted bus shows a red M. A forgotten mute is a common reason for silence.
9. **Solo a bus.** S means solo. It silences every bus that is not soloed, so you hear 1 bus alone. It only makes a difference when there are several buses. Remember to turn it off again.
10. **See the sound.** The spectrogram is a picture of the sound. Time runs from left to right, low notes are at the bottom, and brighter means louder. Integrated is the average loudness and True peak is the highest point. Keep the peak below 0 dB, or the sound can distort.
11. **Route gain and pan.** Click the dB number to open more settings. Route gain is a second volume control at the output of the bus. Pan moves the sound to the left or right.
12. **What a send is.** A send passes a copy of a bus to another bus, for example so that several buses share 1 reverb. Send sets how much is passed on. On buses other than Master, Send bus names the receiver. This preview stores the Send level but does not play it.
13. **More mixer tools.** Click Mixer console to shrink the mixer, and again to bring it back. Move the mouse to the right end of this bar to show a menu button. In that menu, Browser shows the list of buses and Inspector shows the settings of the selected one.

## Build an effect chain

Add, order, bypass and remove effects.

1. **Effects and chains.** An effect changes the sound, for example by adding an echo. It is also called DSP, short for digital signal processing. Effects run in order from left to right, and that row is the signal chain. The order matters, because each effect works on the result of the one before it.
2. **Open DSP chains.** Open the DSP chains tab. This page shows the effect chain of the selected bus.
3. **Open the effect library.** Click Add effect, the plus button. The library has a card for every effect. Opening it does not change anything yet.
4. **Add a compressor.** Click the title Compressor on its card. A compressor turns loud moments down, which makes the whole sound more even. Clicking the title adds the effect to your chain and closes the library.
5. **Read the card.** Each effect in the chain is a card. The small curve shows what it does, and the knobs are its main settings. Drag a knob up or down, and hold Shift for fine steps. Or double-click it, type a number and press Enter. Esc keeps the old value.
6. **Change the threshold.** Drag the Thresh knob on the Compress card down. The threshold is the level above which the compressor works. A lower threshold means more of the sound is turned down. Ratio sets how strongly. At a ratio of 4, a sound 4 dB over the threshold comes out only 1 dB over.
7. **Add a delay.** Click the title Delay on its card. Delay repeats the sound like an echo. New effects go to the end of the chain, so this one comes after the compressor.
8. **Hear the chain.** Click Play or pause. The sound now passes through the compressor first and then through the delay.
9. **Compare with bypass.** Click the small coloured box at the left of the Delay title. Bypass keeps an effect in the chain but stops it from changing the sound. Switch it on and off to check that the effect really helps.
10. **Change the order.** Drag the Compress title onto the row of cards and release it. The effect you drop moves to the end of the row. Now the delay runs first, and the compressor evens out the echoes too. Hold Ctrl as you release the mouse button to make a copy instead.
11. **Compare 2 versions.** A/B gives the selected effect 2 sets of settings. Change something, click A/B, then change it differently. Click A/B to switch between them and stay on the better one.
12. **Parallel paths.** Click Add path. A path is a second chain beside the first. Both get the same input, and their results are added together. This lets you mix a clean sound with a heavily processed one. A bus has up to 8 paths with 8 effects each.
13. **See all paths as Lanes.** Click Lanes. Rack shows 1 path in detail. Lanes shows all paths, one below the other, each with its own Path gain.
14. **Remove an effect.** Remove effect, the bin button, takes the selected effect out of the chain. It stays available in the library. Effects have no undo, so use Bypass when you are not sure.
15. **Chain done.** You can now build a chain, change its order and compare versions. Next is Shape the tone with EQ, the effect you will use most.

## Every effect in the library

What each effect does to a sound.

1. **Open the library.** Click Add effect, the plus button. Every card is a working editor. You can drag the handles in its graph and type in its fields before you add it.
2. **Find an effect.** Type in Filter effects. Only matching cards stay on screen. This field only searches and does not change your sound.
3. **Level effects.** Compressor makes loud and quiet parts more even. Gate turns the sound down when it falls below its threshold, which hides noise in pauses. Gain only makes the sound louder or quieter. Waveshaper bends the wave itself, which adds distortion.
4. **Space effects.** Delay repeats the sound, and Feedback sets how long the repeats go on. Reverb adds the echo of a room, and Decay sets how long the room rings.
5. **Copy a real place.** Convolution gives your sound the acoustics of a real place, taken from a short recording called an impulse. It needs an impulse WAV with the same sample rate as your sound. The sample rate is how many times per second a sound was measured.
6. **Filter effects.** Low-pass keeps what is below its cutoff, and High-pass keeps what is above it. Band-pass keeps a slice around its centre. LFE low-pass is a steeper low-pass for deep bass. LFE means low-frequency effects, the bass channel.
7. **Movement effects.** Chorus adds a slowly wavering copy, so 1 sound seems like several. Flanger uses a much shorter delay and gives a sweeping, metallic tone. Rate sets the speed and Depth sets the strength.
8. **Undo your experiments.** Default on a card resets the settings of that card. Use it when an experiment sounds wrong.
9. **Close the library.** Press Esc. This returns you to the chain without adding anything.

## Shape the tone with EQ

Bands, filter types, analyser and inspector.

1. **What an EQ does.** EQ is short for equaliser. It makes chosen parts of a sound louder or quieter, from deep bass to bright treble. These parts are called frequencies and are measured in Hz. Low numbers are deep and high numbers are bright.
2. **Add an EQ.** Click the title EQ on its card. The EQ is an effect like any other, so you add it from the effect library.
3. **Read the graph.** Low frequencies are on the left and high ones on the right. The 0 dB line means no change. Where the curve is above it the sound gets louder, and where it is below it the sound gets quieter.
4. **Drag a band.** Drag a numbered dot. Each numbered dot is an EQ band, which adjusts 1 area of the sound. Drag left or right to choose the frequency, and up or down to set the gain, which is how much louder or quieter it gets.
5. **Make it wide or narrow.** Point at the dot and turn the mouse wheel, or drag the Q knob in the row below. Q sets how wide a band reaches. A high Q changes a narrow range, and a low Q changes a broad one.
6. **Bands that boost and cut.** Each band has a filter type, which decides how it changes the sound. ParametricEQ, called Peak in the rows, raises or lowers 1 area. Bandpass keeps only a slice in the middle, like a small radio. Width sets the size of that slice.
7. **Bands that remove.** Right-click a dot to switch to the next band type. Highpass removes what is below its frequency, which helps against rumble. Lowpass removes what is above it, which makes a sound muffled or distant.
8. **Band faders and rows.** Each band also has a fader and a row of knobs, so you do not have to drag the dot. The fader of a Peak band sets the gain. On the other types it sets the frequency, because they have no gain. To set a knob exactly, double-click it, type a number and press Enter.
9. **Add a second band.** Click Add band, the plus button. In a wide window, right-click the plus button above the graph. 1 EQ holds up to 12 bands. Use a separate band for each problem you want to fix.
10. **Calculated or measured.** Click Measured. Analytic draws the curve calculated from your settings. Measured analyses the real sound instead. Pre means before the EQ and Post means after it, so Measured with Post shows your result.
11. **Compare with bypass.** Bypass lets you hear the sound without the EQ. Click it again to switch the EQ back on. A louder sound often seems better, so keep both at a similar level when you compare.
12. **The Miles parameters.** Miles is the sound system inside the game. This panel lists the settings of the selected band under the names Miles uses, such as `center_hz` and `gain_db`, with the allowed range.
13. **EQ done.** A good habit is to turn down what disturbs you before you turn up what you like. Next is the Tour of the effect library.

## Save and reuse a chain

Presets in memory, on disk and as text.

1. **What a preset is.** A preset is a saved copy of all paths and effects on a bus. Use it to give another bus the same sound.
2. **Add something to save.** Click the title EQ, or any other effect. A preset is only useful when the chain has at least 1 effect.
3. **Name it.** Typing a name does not save anything yet.
4. **Keep it for this session.** Click Save as. Save as keeps the preset in memory while this sound is open. It does not write a file.
5. **Empty the chain.** Click Reset. Reset removes every effect and path from the chain. Your preset is kept.
6. **Load the preset.** Click Restore. Restore loads the preset named in the field, and the chain comes back. The arrows beside the name step through all your presets.
7. **Save it to disk yourself.** Click Save, the button after the pin, if you want this file. It holds your mix, chains and presets. The WAV is not changed.
8. **Share it as text.** Export JSON copies the chain to the clipboard as text, so you can paste it into a message. Import JSON reads it back from the clipboard. Export replaces whatever was on the clipboard.

## Follow the signal in Flow

Events, actions, sounds, buses and output.

1. **Turn on the mixer view.** Click Mixer. Flow draws the route a sound takes. The full picture is shown when Mixer is on.
2. **Open Flow.** Open the Flow tab. You stay in Studio, and nothing in your sound changes.
3. **Read it left to right.** The Event is what the game asks for by name. It runs 1 or more actions, and a Play action plays a Sound. The sound goes into a Bus, and the bus goes to Output, which is what you hear.
4. **Select a box.** Click the Sound node. Each box is called a node. The panel on the right shows the settings of the selected node.
5. **Add an action.** Click Action tools, the plus button, then Add action. After this, the event does 2 things. The new action plays the selected sound.
6. **Where the lines come from.** You do not draw the lines by hand, because they follow the settings. When you change the target of an action or the output bus of a sound, the line moves.
7. **Tidy the picture.** Drag an action node to move it. This changes only the picture, never the sound. Fit graph puts the nodes back.
8. **The same thing as a table.** Click Matrix. Matrix lists the actions as rows. Pre-delay is the wait before an action starts, in ms. 1000 ms is 1 second.
9. **Jump to the effects.** Double-click the Bus node or the Output node. This is a quick way from the picture to the effect chain of a bus.

## Link sound to the game

Game parameters and curves.

1. **What a game parameter is.** A game parameter is a number the game changes while you play, such as distance or speed. Linking it to a sound setting makes the sound react, for example by getting quieter with distance.
2. **What works today.** The curves here are for planning only. You do not hear them in this preview, and Save does not write them to a file. Write the values down if you want to keep them.
3. **Open the curves.** Click RTPC. RTPC stands for real-time parameter control. It links a game parameter to a sound setting.
4. **Name the parameter.** Type Distance in the Game parameter field. The curve appears as soon as the field contains a name.
5. **Choose what it changes.** Choose the setting that the parameter controls. Gain is volume, and Pitch is how high or low the sound is. Send, Route gain and Distance work the same way.
6. **Draw the curve.** Drag any of the 5 points up or down. The lowest input is on the left and the highest on the right. Higher points give a higher result. If you pull the right point down, the setting gets lower as the number grows.
7. **Choose the shape.** Click Smooth. Linear draws straight lines between the points. Smooth rounds them. Step holds each value and then jumps to the next.
8. **Test an input.** Hold Shift and drag across the graph. The vertical line marks the input value and shows which part of the curve it uses.
9. **All done.** Go back to the Sound tab to continue with your sound.
