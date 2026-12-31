# Interactions and scenes

The Prompts tab of ReInterface makes things players can use (it was the module ReConnect). ReDirect makes scripted scenes.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md).

## Jobs on this page

- [Prompts: around the window](#prompts-around-the-window)
- [Prompts: make your first prompt](#prompts-make-your-first-prompt)
- [Prompts: prompts, hold and actions](#prompts-prompts-hold-and-actions)
- [Prompts: try it in the preview](#prompts-try-it-in-the-preview)
- [Prompts: who can use it, and how often](#prompts-who-can-use-it-and-how-often)
- [Prompts: objects, copies and maps](#prompts-objects-copies-and-maps)
- [Prompts: find and fix problems](#prompts-find-and-fix-problems)
- [Prompts: save, make the mod and install](#prompts-save-make-the-mod-and-install)
- [Prompts: the Flow view](#prompts-the-flow-view)
- [ReDirect: around the window](#redirect-around-the-window)
- [ReDirect: place things in the scene](#redirect-place-things-in-the-scene)
- [ReDirect: tracks and clips](#redirect-tracks-and-clips)
- [ReDirect: timing and markers](#redirect-timing-and-markers)
- [ReDirect: properties and changing values](#redirect-properties-and-changing-values)
- [ReDirect: models and animations](#redirect-models-and-animations)
- [ReDirect: camera, sound and effects](#redirect-camera-sound-and-effects)
- [ReDirect: check, save and install](#redirect-check-save-and-install)

## Prompts: around the window

What the "Prompts" tab makes and what each part shows.

1. **What an interactable is.** An interactable is an object in a map that a player can use, such as a door, a switch or a console. When the player walks up to it, a short text shows a key and what it does. Pressing that key makes something happen. The text is called the prompt.
2. **What the Prompts tab makes.** Here you write the prompt, choose the key press and choose what happens. RUT then writes the script files for you. A script is a text file with instructions the game runs. The result is a mod for Apex Season 3, which is a folder of added files that the game loads. ReConnect is the old name of this tab.
3. **The list.** Every object with a prompt has a row here. The keys at the right end show how it is used, for example E for a press and Hold E for a hold. Click a row to load its settings and its picture.
4. **The picture.** The black area shows the prompt as the player would see it, drawn with the game's own screen layout. That layout is read from your game files. If no game folder is set in Settings, a message appears here instead.
5. **The controls under the picture.** Use these to try the prompt without starting the game: a use key, an alternate key and how far away the player stands. See [try it in the preview](#prompts-try-it-in-the-preview).
6. **The settings panel.** All settings of the selected prompt are here, on 3 tabs. Action sets what the player reads and what happens. Who can use it sets who, how close and how often. Placement sets which object it belongs to.
7. **The generated scripts.** Show scripts opens the text that RUT writes for you. It updates shortly after each change. You never have to edit it, but you can read it or copy a part.
8. **Checks and the Event log.** RUT tests your work after every change. The line at the bottom shows the first problem, and a click on it goes to the prompt that has it. More opens the Event log: every problem, then what you did and what happened in the picture, newest first.
9. **2 views of the same work.** Stage shows a large picture with the settings beside it. Flow shows each key press as a row of connected steps. Both edit the same document, so use the one you prefer.
10. **The top bar.** File holds everything about the document: new, open, save, validate and the mod's name. Widget and Game RUI are the other 2 tabs of ReInterface. Install to game and Save as mod are on the right.

## Prompts: make your first prompt

Start with an empty document and build a working switch.

1. **New prompts starts an empty document.** For your own mods, open the File menu and choose New prompts. If the open document has changes that are not saved, you are asked about them first.
2. **Open the empty document.** It has a mod name but no prompts yet.
3. **Add a prompt.** Click New above the list and choose Blank prompt. New above the list offers a blank prompt, a copy of the selected one and 3 finished samples to learn from.
4. **Turn on Press.** Tick the box beside Press. There are 3 ways to use an object. Press is a quick tap of the use key, E on a keyboard. Hold means keeping that key down for a while. Alternate is a second key, X on a keyboard. In a blank prompt, all 3 are off.
5. **Write the prompt.** Type `Press %use% to test the switch`. This is the text the player reads. Write %use% where the key should appear, and the game shows the player's own key there. The grey Sample Text is only a hint. An empty prompt is an error.
6. **Add an action.** Click Add action. An action is 1 thing that happens when the key is used. You can add several, and they run from top to bottom. Without an action, the prompt appears but using the object does nothing.
7. **Choose what it does.** Choose Show message. A new action starts as Play sound. Click its name to see all 9 kinds. Show message displays a text on the player's screen and is the easiest kind to test.
8. **Write the message.** Type `The switch works`. The line under the name holds its value. What to enter depends on the kind, and the grey hint in an empty field shows the format.
9. **Say which object it is.** Click Placement. The prompt must know which object it belongs to. Every object placed in a map is called an entity here. An entity can have a script name, a label that scripts use to find it. You set that name in the map editor.
10. **Enter the script name.** Type `example_switch`. The mod sets up every entity in the map that has exactly this script name. Spaces and quotes are not allowed.
11. **Give it a clear name.** Type `My switch`. Name is only for you. It is the title in the list and on the script tab. Script id, under More, names the generated file. It must start with a lowercase letter, use only a-z, 0-9 and _, and be different for every prompt.
12. **Try it.** Click the E button under the picture. This button acts like the use key. After a click, the Event log shows a Press line with your message. If your game files are available, the picture also shows the message itself.
13. **Read the checks.** A red dot means an error, which must be fixed before the mod can be made. An orange dot means a warning. When the dot is green, the scripts are ready.
14. **You made a prompt.** It has an object, a text and an action, which is all it needs.

## Prompts: prompts, hold and actions

Every field of Press, Hold and Alternate, and all 9 kinds of action.

1. **Turn on Hold.** Tick the box beside Hold. With Hold, the player keeps the key down while a bar fills. Use it for things that should take effort or should not happen by accident. Press and Hold can both be on and share the same key.
2. **Write the hold prompt.** Type `Hold %use_long% to reset`. In a hold prompt, write %use_long% where the key should appear.
3. **While holding.** Type `Resetting`. Text under While holding replaces the prompt while the bar fills.
4. **Hold for.** Enter 2. This sets how many seconds the key must be held. In a blank prompt it starts at 0, so always enter a time.
5. **Tap window.** Press and Hold share a key, so the game must tell them apart. Releasing the key within this many seconds counts as a Press. Releasing it later cancels the hold. The value must be shorter than the hold, and 0.3 is normal. It is under More.
6. **Lock movement.** Tick Lock movement. This stops the player from walking during the hold. Use it when waiting should put the player at risk.
7. **Holster weapon.** This puts the player's weapon away during the hold.
8. **1 player only.** This makes the hold exclusive. While 1 player holds, others cannot use the object.
9. **Hold sounds.** Loop sound plays during the hold, and Finish sound plays when it completes. Both take a sound alias, the name the game uses for a sound. Leave them empty for silence. The preview does not play sounds.
10. **Give the hold an action.** Click Add action under Hold. These actions run only when the hold completes.
11. **Choose Move object.** Choose Move object. Open the list and look through the kinds. The next 4 steps explain what each one does and what to write in the field beside it.
12. **Doors and messages.** Open or close door takes toggle, open, close, lock or unlock. Toggle opens a closed door and closes an open one. To control another door, add a colon and its script name, for example open:example_door. Show message takes the text to show.
13. **Sound, effect and animation.** Play sound takes a sound alias. Play effect takes a particle asset, the name of a visual effect such as smoke or sparks. Play animation takes a sequence, the name of an animation made for the object's model. None of these names may contain spaces.
14. **Move object and Deploy zipline.** Move object takes a distance as x,y,z in map units, then a semicolon and the time in seconds. For example, 0,0,64; 2 raises the object by 64 in 2 seconds, and each use adds the distance again. Deploy zipline takes a start point and an end point, separated by a semicolon. Add seconds to build it slowly.
15. **Spawn loot and Run function.** Spawn loot takes a loot ref, the game's name for an item players can pick up. The item appears on top of the object unless you add a semicolon and an x,y,z offset. Run function takes the name of a script function, a named set of instructions. The function receives the object and the player.
16. **Fill in the value.** Type `0,0,64; 2`. Now give your action a value. The cross at the right of an action removes it.
17. **Turn on Alternate.** Tick the box beside Alternate. Alternate uses a second key, X on a keyboard. Use it to offer an extra choice on the same object. It has its own prompt and actions, just like Press.
18. **Write the alternate prompt.** Type `Press %use_alt% to inspect`. In this prompt, write %use_alt% where the key should appear. When several key presses are on, the player sees their prompts one below the other.
19. **Texts that start with #.** A prompt that starts with # is a localization token, the name of a text the game already has. Your own texts do not need the #. RUT puts them in an English text file inside the mod.

## Prompts: try it in the preview

Press, hold, cancel and walk away without starting the game.

1. **Select Example console.** Click Example console. The picture always plays the selected prompt.
2. **A quick press.** Click the E button and let go at once. A short click counts as a Press. You can also use the E key on your keyboard while the Prompts tab is active and you are not typing in a field.
3. **A full hold.** Hold the E button down for 2 seconds. Keep the button down until the hold time has passed. The log then shows a Hold line with its actions. This prompt has a cooldown of 2 seconds and does not react right after a use, so wait a moment first.
4. **Cancel a hold.** Hold the E button for about 1 second, then let go. Releasing the button too late for a Press but too early for a Hold cancels the hold. No action runs, and the log says cancelled. Moving far away during a hold also cancels it.
5. **Walk away.** Drag Distance above the limit. Distance is how far the player stands from the object. Beyond the prompt's own use range, the prompt disappears and the key does nothing. For Example console, that limit is 96.
6. **Come back.** Drag Distance back below the limit. Move close again so that the object can be used.
7. **Controller.** Click Controller. This shows the buttons a controller player would see: X for use and Y for alternate. It changes only the picture, not your mod. The line at the bottom reminds you that press and hold on a controller also depend on a setting each player has.
8. **Keyboard.** Click Keyboard. Switch back to show the keyboard keys.
9. **Start over.** Click Start over. In the picture, a prompt marked Single use works only once, and a cooldown blocks it for a while. Start over clears both and empties the Event log. Your document is not changed.
10. **What the picture cannot tell you.** The picture shows prompts, timing and messages. Doors, sounds, effects, animations, moves, loot, ziplines and functions are only named in the log, so test those in the game.

## Prompts: who can use it, and how often

Limit a prompt by group, distance, angle and time.

1. **Open Who can use it.** Click Who can use it. These rules decide when the game lets a player use the object.
2. **Who.** This is the group of players allowed to use the object. Pilot is the game's word for a player character. Keep Pilots unless you want to limit the object to its owner, to friendlies or to enemies. The preview does not test this.
3. **Use range.** Enter 120. This is how close the player must be, in map units. 0 keeps the game's normal distance, which is shown under the field.
4. **View angle.** Enter 45. This is how directly the player must look at the object, in degrees. 0 keeps the game's normal angle. The preview does not test this.
5. **Priority.** This sets the game's use priority for the object: Low, Medium or High. It is meant for places where several usable objects are close together. Keep Low if you do not need it.
6. **Cooldown.** Enter 3. This is how many seconds the object cannot be used after each use. It stops players from triggering it repeatedly. 0 means no wait.
7. **Single use.** Tick Single use. The object stops working after its first use. When this is on, Cooldown has no effect.
8. **Use it once.** Click the E button. Now test the rule.
9. **Now it is used up.** Click the E button again to see, then click Start over. A second click does nothing, and the prompt is gone. Start over makes the object usable again in the preview.

## Prompts: objects, copies and maps

Connect to map objects, spawn your own and manage the list.

1. **Open Placement.** Click Placement. This tab sets which object the prompt belongs to.
2. **Map entity: Script name and Class.** With Source set to Map entity, the prompt uses an object that is already placed in the map. Script name is the label of that entity. Class, under More, is its type, and `prop_dynamic` is a model placed in the map. Both must match the map.
3. **Pick in ReBuild.** ReBuild is the map editor, and this button copies the entity selected there. When no entity is selected, it switches to ReBuild so that you can select one, then click the button again. You can always type the script name by hand.
4. **Change to Spawn model.** Open Source and choose Spawn model. With Spawn model, the mod creates the object itself when the map loads. Use it to add something to a map you cannot edit.
5. **Model.** Type `mdl/example/lever.rmdl`. The model is the object's 3D shape. Enter its path inside the game files, ending in .rmdl, the Season 3 model format. A real mod needs a model that exists in the game.
6. **Position and Rotation.** Position is where the object stands in the map, as x, y and z. Rotation is how it is turned, in degrees: pitch, yaw and roll. Yaw, the middle one, turns it left and right.
7. **Duplicate.** Right-click a row and choose Duplicate. A copy keeps every setting but gets a new name and script id. If it belongs to a map entity, give the copy another script name, because 2 prompts cannot set up the same object.
8. **Delete.** Click Delete prompt. This removes the selected prompt from the document at once. To get the last one back, choose New, then Bring back. The saved file changes only when you save. You can also right-click a row and choose Delete.
9. **From a map.** This reads a map file and adds a prompt for every entity that has both a script name and a model. It does not change the map. Fix red errors first, because nothing is added while the document has any.
10. **Import the map.** Click From a map and paste its path. You can import .bsp files, which are finished maps, and .ent files, which are plain text lists of entities.
11. **What was added.** Entities without a model are left out. Each new one has Press turned on with a general game prompt but no action yet, so add an action to each.

## Prompts: find and fix problems

Read every kind of message and repair a broken prompt.

1. **Open the broken document.** It has 1 prompt with 4 deliberate mistakes.
2. **Red and orange.** A red line is an error. Until it is fixed, no scripts are made and no mod can be saved. An orange line is a warning. The mod can still be made, but check the cause. The bottom line shows how many there are and the first one, and the Event log shows them all. Each one also stands under the field it is about.
3. **Validate finds the problems.** Open the File menu and choose Validate. Validate runs the same checks for every prompt at once and writes the results to the Event log. Lines about a prompt give its name and the field. Validate changes nothing in your document.
4. **Read a line.** Each line starts with Error or Warning, then the prompt's name, then the field. Here, Broken console with Press, text means the text of Press. Press, action 1 is the first action of Press. Click a line to go to that field.
5. **Fix: Write the prompt text.** Type `Press %use% to read the screen`. Every key press that is turned on needs a prompt. Write one, or turn that key press off.
6. **Fix: Enter a sound name.** Type `example_sound`. A message that starts with Enter means that the action's value has the wrong format. Here the sound name contains a space, which is not allowed.
7. **Fix: Tap window must be shorter.** Set Tap window to 0.3. The tap window is longer than the hold itself, so the game could never tell a Press from a Hold.
8. **Fix: Enter the script name.** Type `example_console`. The prompt does not know which object it belongs to. Enter the entity's script name, or set Source to Spawn model.
9. **No red lines left.** The checks run again shortly after each change. When the last error is fixed, the scripts come back. If a red line remains, read it and correct that field.
10. **Other errors you may see.** "Turn on at least 1 of Press, Hold or Alternate": tick a box on the Action tab. "already has the script id": change Script id. "already uses the script name": 2 prompts use the same object, so change or delete one. "Mod id": the mod name needs 4 or more characters, and only letters, dots and _ are allowed.
11. **Common warnings.** "The prompt does not show its key": add that key, such as %use%, to the text. "No actions yet": using the object will do nothing. "There are no prompts yet": the list is empty.
12. **Warnings about functions.** The mod uses functions that the game offers to scripts. With a game folder set in Settings, RUT checks that every function it uses exists in that game. Without one it cannot check everything, and an orange line says so.

## Prompts: save, make the mod and install

Name the mod, read its files, save your work and make the finished mod.

1. **Mod name.** Type `Practice.Interact`. This is the mod's id and the name of its folder. Use at least 4 characters, and only letters, dots and _, with no numbers or spaces. Choose a name that no other mod uses.
2. **Every map, or 1 map.** Leave Attach to empty to run the mod on every map, or enter a map's name to run it only there. If the field is empty when you add prompts from a .bsp, From a map fills it in.
3. **Look through the files.** Click another tab, for example mod.vdf. Each tab is 1 file of the mod: a script for every prompt, a start script named Mod init, a list of scripts, the mod description and the texts. Rest the pointer on a tab to see where its file goes.
4. **Copy.** This copies the shown file to the clipboard, so you can paste it into a text editor or a message.
5. **Save.** Open the File menu and choose Save. The word unsaved in the bar means that some changes are not in your file yet. Save writes the document. For a new document, it first asks where to save. Ctrl+S does the same.
6. **Save is not Save as mod.** The saved document is your work file. Keep it, because you open it again to make changes, and the mod is made from it. Do not edit the mod's script files by hand, since they are replaced the next time you make the mod.
7. **Save as mod.** Click Save as mod and choose the folder. This asks for a folder and writes the finished mod there, in a new folder with the mod's name. If RUT made a folder with that name there before, it is replaced. If something else made it, it is left alone and you get a message.
8. **Read the result.** The Event log lists every file that was written, with its full path. If something stopped it, the log shows the reasons as errors.
9. **Install to game.** For your own mod, this puts it straight into the mods folder of your game. If a game folder is set in Settings, it installs there at once without asking. If not, it asks for the folder.
10. **After installing.** Installing again replaces only a mod that the Prompts tab made. A mod name that another mod uses is refused. If the log says the mod is turned off, turn it on in the game's mod menu. Then start the map, walk to the object and use it.
11. **The whole process.** Make the prompt, fix the red lines, save, install, then test in the game.

## Prompts: the Flow view

See and edit each key press as a row of steps.

1. **Switch to Flow.** Click Flow. Use Flow when a prompt has many actions and you want to see their order.
2. **The rows.** Press, Hold and Alternate have 1 row each. Read a row from left to right: the key, then each action in the order it runs. Rows that are turned off look faded.
3. **Turn a row on.** Tick the box in the Hold row. The tick box at the start of a row turns that key press on or off.
4. **The hold step.** The Hold row starts with the hold itself. Click it, and the panel on the right shows its prompt, its time and everything under While holding. For Press and Alternate, click the name of the row to see the prompt.
5. **Add an action.** Click Add in the Press row. Add puts a new action at the end of the row and selects it.
6. **Change the action.** Choose Show message. The panel on the right always shows the selected step. Choose another kind of action there. Remove step, at the bottom, takes it out of the row.
7. **Fill in the value.** Type `Second message`. An empty message is an error, so enter a text.
8. **The other settings.** Who can use it is under the step, with the settings you need most. Placement and the rest are in the Stage view.
9. **Checks in Flow.** A step with a problem has a red or orange edge. The bottom line shows the first problem.
10. **Back to Stage.** Click Stage. You can switch views at any time without losing anything.

## ReDirect: around the window

The view, the timeline and the settings of a scene.

1. **What ReDirect makes.** A scripted scene is a short piece of action planned in advance: a crate slides, someone speaks, the camera moves. You plan it on a timeline, as in a video editor. RUT then turns it into a mod, which is a folder of files the game can load.
2. **The view.** This is the scene in 3D. An object without a model is shown as a box with its name and an arrow for the direction it faces. Click an object to select it.
3. **The timeline.** Time runs from left to right. Each row is a track, the list of things 1 object does. Each block on a row is a clip, which is 1 action with a start and a length.
4. **The playhead.** The vertical line is the playhead. It marks the moment shown in the view. Click on the ruler to see any other moment of the scene.
5. **Play the scene.** Click the play button. Play runs the scene from the playhead. The same button pauses it, and the playhead stays where it stopped.
6. **The side panel.** The panel on the right shows what is selected and its settings. It also shows Add, the list of problems and the mod settings when you open them.
7. **Scene settings.** Open the File menu and choose Scene settings. With nothing selected, the panel shows the settings of the whole scene. Clicking empty space in the view also takes you there.
8. **Length and start.** Duration (seconds) is how long the scene lasts. Frames per second is how finely each second is divided. Starts decides what begins the scene: a mod script, the map loading, someone entering a trigger volume, or a player spawning.
9. **The status.** Click the status to see the list of problems. The status tells you whether anything is wrong with the scene. Ready means no errors were found.
10. **Help while you work.** Rest the mouse on a button to read what it does. The File menu shows the keyboard shortcuts for many actions. Right-click a clip or a track name to see what you can do with it.
11. **Start your own scene.** ReDirect opens with an empty scene. New scene in the File menu starts another one, New scene on a map shows a map behind it, so you can place things where they belong, and Open loads one you saved. Open a map adds a map to the scene you have open. Both map choices need a map file.

## ReDirect: place things in the scene

Add actors, props, nodes and trigger volumes, then move and turn them.

1. **What can be placed.** A scene is made of things placed in the 3D view.
2. **Open Add.** Click Add. You add everything new from the Add button.
3. **Nodes.** Click Node. A node is a named spot that is not visible in the game. Use it to mark a place you will need again, such as where someone should stand.
4. **Choose a marker.** Click the Node tile. Clicking a tile does not add anything yet. It prepares the item, and a line of text tells you to click in the view. Place in viewport puts it in the middle of the view instead.
5. **Place it.** Click the ground in the view. The marker follows the mouse to show where it will land. Hold Shift to place more than 1, or press Esc to stop.
6. **Trigger volumes.** Click Trigger volume. A trigger volume is an area that detects when someone walks in. It can also start a scene: choose When someone enters a trigger volume under Starts in the scene settings.
7. **Place a trigger volume.** Click a tile, then click the ground in the view. A trigger volume is placed the same way as a node. You can change its size in the side panel afterwards.
8. **Actors.** Click Actor. Actors are people and other things that can act. The full list is read from your own game files, so it needs the game folder in Settings. Without it, you can still search for plain objects.
9. **Search.** Type part of a name. Search narrows the list to names that contain what you type.
10. **Props.** Click Prop. Props are 3D models such as crates and furniture. They are listed from your game files, so this list stays empty until the game folder is set.
11. **Find your way back.** Click Full view. Drag in empty space to look around. If you get lost, this button moves the view so that the whole scene fits.
12. **Select and drag.** Click the Crate. Click things to select them, or drag them along the ground. Hold Shift or Ctrl and click to select several.
13. **The Move tool.** Click Move. Move puts arrows on the selected thing. Each arrow moves it along 1 axis only. Click Move again to put them away.
14. **Move it.** Drag one of the arrows. Things snap to whole numbers while snap is on. Hold Alt to move freely.
15. **The Rotate tool.** Click Rotate. Rotate puts rings on the selected thing. Drag a ring to turn it.
16. **Undo.** Click the undo button. You can take back your changes 1 step at a time. Redo is in the File menu, under Edit.

## ReDirect: tracks and clips

Make things act: add tracks and clips, then trim, move, copy and delete them.

1. **How things act.** An object does nothing until it has clips. A clip is 1 action, such as Move or Hide. Clips sit on a track, and each track belongs to 1 object or to the scene.
2. **Add a track.** Open the File menu, then Timeline, then Add track. Actors you place get a track automatically. The Timeline menu adds more. Right-clicking the ruler shows the same menu.
3. **The scene track.** Choose Scene track. A Scene track does not belong to an object. It holds actions for the whole scene, such as the camera. Your objects are listed under Actor track.
4. **Select a track.** Click the name of the track on the left of the timeline. Before you add a clip, select the track it should go on.
5. **Choose the moment.** Click the ruler where the track is empty. A new clip starts at the playhead, so put the playhead where the action should begin.
6. **Add a clip.** Open Add a clip at the playhead, then choose Movement and Move. The clip fills the free time up to the next clip. Add at the top lists clips too.
7. **Set the destination.** Change 1 of the Destination numbers. Destination is where the object ends up, as 3 numbers: 2 along the ground and 1 for height. The object slides there during the clip.
8. **Trim it.** Drag the right edge of the new clip to the left, to about a quarter of its length. Trimming changes how long a clip lasts. A shorter Move covers the same distance faster.
9. **Move it.** Drag the middle of the clip a little to the right. Dragging the middle of a clip changes when it happens. Clips on 1 track never overlap. If you drag past half of a neighbour, the 2 swap places.
10. **Duplicate.** Open the File menu, then Edit, and choose Duplicate clip. Duplicate clip puts a copy right after the selected clip, if there is room.
11. **Copy.** Open the File menu, then Edit, and choose Copy. Copy remembers what is selected. The scene does not change yet.
12. **Paste.** Click the ruler where the track is empty, then choose Paste under File, Edit. Paste puts the copy at the playhead, so move the playhead to a free moment first.
13. **Delete.** With the pasted clip selected, choose Delete under File, Edit. Delete removes what is selected from the scene. You will bring it back in the next step.
14. **Bring it back.** Choose Undo under File, Edit. Undo works for deleting too, so it is safe to experiment.
15. **Leave a track out.** Click the eye beside Crate. Rest the mouse on a track name to see its eye. It leaves that track out of the saved mod. The track stays in your scene, so you can turn it on again.

## ReDirect: timing and markers

Move through time precisely and line things up.

1. **Good timing.** A scene feels right when each action happens at the right moment. These tools help you line them up.
2. **Go to the start.** Open the File menu, then Timeline, and choose Go to start. This moves the playhead back to 0 seconds.
3. **Zoom in.** Hold Ctrl and turn the mouse wheel over the timeline. Zooming in spreads out a short moment so that you can work precisely. Hold Shift and turn the wheel to move sideways. The plus and minus above the timeline zoom too.
4. **See it all.** Open the File menu, then Timeline, and choose Fit whole scene. This fits the whole scene in the timeline again.
5. **Snap.** Open the File menu, then Timeline, and choose Snap. While Snap is on, whatever you drag snaps into line with nearby things, and things in the view move in whole numbers.
6. **Add a marker.** Right-click the ruler and choose Add marker. A marker is a named moment, such as the instant a door opens. It is added at the playhead.
7. **Name it.** Type a new name in the side panel. A name that says what happens makes a long scene easier to read.
8. **Move it.** Drag your marker along the ruler. Markers sit on the ruler. You can drag them to another time.
9. **Wait for marker.** Click the clip called Wait for the marker on the Lift track. This clip ties a track to a marker and must start exactly at it. If you move only 1 of them, ReDirect reports a problem, so you notice that they no longer match.
10. **Check the timing.** Click the play button. Playing the scene is the real test. You only hear sounds during playback, not while you drag the playhead.
11. **Pause.** Click the button again. Pause at the moment you want to change.

## ReDirect: properties and changing values

Set names, exact numbers and extra properties, and change values during the scene.

1. **What properties are.** Properties are the settings of 1 thing: its name, where it is and how it behaves. The side panel shows them for whatever is selected.
2. **Select an object.** Click the object. Start by selecting what you want to change.
3. **Give it a name.** Type a new name in the side panel. Names help you find things again in the view, the timeline and the lists.
4. **Exact position.** Change 1 number of Position or Rotation. Type numbers here when dragging is not exact enough. This is where the object is before its first clip.
5. **More settings.** This list holds the settings that are not in use yet. Attached to makes the object follow another one. Spawn time and Despawn time are the seconds at which it appears and disappears. Team decides which side it is on.
6. **Add a property.** Choose Extra properties under More settings, open Advanced and Extra properties, then click Add a property. Extra properties are pairs of a key and a value given to the game when the object is created. The key names a setting, and the value is what it is set to. Use them only when you know which key you need, because ReDirect cannot explain every key.
7. **Values that change.** A property is set once, before the scene runs. To change something during the scene, use a clip. Move and Turn change smoothly over their length. The clips under Changes, such as Hide or Set health, take effect at once.
8. **Pick the moment.** Click the ruler where the track is empty. The object will disappear at the playhead.
9. **Add the change.** Open Add a clip at the playhead, then choose Changes and Hide. Hide makes the object invisible when the clip starts. A later Show clip would bring it back.

## ReDirect: models and animations

Give an object a model and animate it.

1. **What you need.** A model is the 3D shape of an object. An animation is movement made for a model. Without it, you can still read along.
2. **Select an object.** Click the object. The model belongs to 1 object, so select that object first.
3. **Pick a model.** Click Pick a model, then choose one if your game folder is set. This opens a list of the models in your game files. Type in Search models to narrow it, then click one. The box in the view becomes that model.
4. **The animation list.** Add animation lists the animations this actor's model can play. If it says it is waiting for the model, the model is still loading or none has been picked.
5. **Search and preview.** Click a name in the list to see that animation on the actor. A preview does not change the scene.
6. **Put it on the timeline.** Double-click a name or click the Add button to add the animation at the playhead. You can also drag it onto a track. With an animation clip selected, a click in the list replaces its animation.
7. **Adjust timing.** An animation is a clip like any other. Drag its middle to change when it plays, or an edge to change how long it lasts. Turn on Loop to repeat the animation until the clip ends.

## ReDirect: camera, sound and effects

Direct what players see and hear.

1. **Directing.** Camera clips take over what every player sees. They do not belong to an object, so they go on a scene track.
2. **The scene track.** Click the name of the scene track, the last one in the list.
3. **Choose the moment.** Click the ruler just after the Quiet opening clip. The camera should take over right after the quiet opening.
4. **Camera cut.** Open Add a clip at the playhead, then choose Camera and Camera cut. A cut switches to a camera at once. Camera position is where the camera stands, and Camera rotation is the direction it looks in.
5. **Camera move.** Drag the right edge of the Camera cut to the left. Right-click the free time after it and choose Camera, then Camera move. This clip moves the camera from where the last camera clip left it to a new place. The cut fills all the free time, so make room first. To keep the camera on an actor instead, add Camera follow and choose the actor, distance, height and angle.
6. **Return the view.** Make room after the camera move, then add Return view to players. End with Return view to players. Without it, players keep looking through your camera.
7. **Sounds.** Play sound comes from an object, so it goes on that object's track. Sound at a place comes from a spot in the world. Dialogue can also show a subtitle. You choose the sound in the clip's settings, from the sounds in your game files.
8. **Effects.** An effect is something like smoke or sparks. Effect in world stays in 1 place, and Effect on actor follows an object. You choose effects from your game files too.

## ReDirect: check, save and install

Fix problems, save your work and try it in the game.

1. **From scene to game.** The last 3 tasks are to check the scene for mistakes, save it so that you can edit it later, and turn it into a mod.
2. **Open Problems.** Click the status. ReDirect checks the scene while you work and lists what it finds here.
3. **Read the list.** Each line says what is wrong and, where possible, how to fix it. If a line is about something in the scene, click it to select that thing. Problems should be fixed, and warnings are worth reading.
4. **Check game files.** This looks for the scene's models, sounds and effects in your game files. It only reads the files. It needs the game folder in Settings.
5. **Save the scene.** Open the File menu and choose Save. Save writes a scene file, which is your working copy. The game cannot load it. Save as asks for a new place and leaves the old file unchanged.
6. **Mod settings.** Open the File menu and choose Mod settings. These settings decide how the mod is made, and where it is saved.
7. **Add objects to the map.** Some objects must be written into the map itself instead of being created by the script. When needed lets ReDirect decide, which suits most scenes.
8. **Save as mod.** Click Save as mod. This button saves the scene, then writes the mod files to a folder. With your own scene, ReDirect asks for a folder the first time.
9. **What was written.** Files written lists every file of the mod, and Open folder shows them. If something could not be included, a line here says so.
10. **Install to game.** This button saves the scene, then writes the mod to the mods folder of the game set in Settings. Use it with a scene of your own.
