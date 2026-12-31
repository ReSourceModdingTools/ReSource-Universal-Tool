// ReDirect tutorials. Contract: research/tutorials/API.md. The module side is modules/ReDirect/universal_redirect_tutorial.inl.
// Practice scene: app/tutorials/examples/redirect/practice.rutseq.json (our own content, no game data).
#include "foundation/ui_tutorial.hpp"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;
constexpr const char *kPractice = "redirect/practice.rutseq.json";

void begin(Tutorial &t)
{
    t.examples("redirect");
    t.unsaved("redirect.unsaved");
}
// A step that works on the practice scene.
Step practice(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("redirect.practice_open", "This step needs the practice scene to be open.");
}

RSR_TUTORIAL_LESSON("redirect.practice_open", "Open the practice scene first")
{
    t.step("Open the practice scene",
           "This tutorial uses a small scene made for learning, so your own scenes are not touched. If ReDirect is "
           "still loading its lists, wait until it has finished.")
        .target("kit.header_menu.File")
        .focus("redirect.menu.file.open")
        .action("Open the File menu, choose Open and pick the file below.")
        .missing("File is at the top left of ReDirect.")
        .path(kPractice)
        .on_state("redirect.practice_open")
        .request("redirect.load_example", kPractice);
}

RSR_TUTORIAL("redirect.basics", "redirect", "ReDirect basics", "What a scripted scene is, and a tour of the window.")
{
    begin(t);
    t.step("What ReDirect makes",
           "A scripted scene is a short piece of action planned in advance: a crate slides, someone speaks, the camera "
           "moves. You plan it on a timeline, as in a video editor. RUT then turns it into a mod, which is a folder of "
           "files the game can load.")
        .open("redirect.load_example", kPractice);
    practice(t, "The practice scene",
             "This small scene has 2 objects, 1 node, 1 trigger volume and 1 marker. You can change anything you like. The "
             "scene you had open comes back when the tutorial ends.")
        .target("redirect.header.file")
        .missing("The name of the open scene is at the top, beside File.");
    practice(t, "The view",
             "This is the scene in 3D. An object without a model is shown as a box with its name and an arrow for the "
             "direction it faces. Selecting an object tells ReDirect which one you want to work on.")
        .target("redirect.view")
        .action("Click the Crate.")
        .missing("The 3D view is the large area on the left.")
        .on_state("redirect.object_selected")
        .request("redirect.show", "object");
    practice(t, "The timeline",
             "Time runs from left to right. Each row is a track, the list of things 1 object does. Each block on a row "
             "is a clip, which is 1 action with a start and a length.")
        .target("redirect.timeline")
        .missing("The timeline is below the 3D view.");
    practice(t, "The playhead",
             "The vertical line is the playhead. It marks the moment shown in the view. Move it to see any other "
             "moment of the scene.")
        .target("redirect.timeline.ruler")
        .focus("redirect.timeline")
        .focus("redirect.view")
        .action("Click somewhere else on the ruler.")
        .missing("The ruler is the strip of numbers at the top of the timeline.")
        .on_state("redirect.did.playhead")
        .request("redirect.do", "playhead_middle");
    practice(t, "Play the scene", "Play runs the scene from the playhead. Watch the Crate and the Lift move.")
        .target("redirect.timeline.play")
        .focus("redirect.view")
        .focus("redirect.timeline")
        .action("Click the play button.")
        .missing("The play button is above the timeline, on the left.")
        .on_state("redirect.playing")
        .request("redirect.do", "play");
    practice(t, "Pause", "The same button pauses the scene, and the playhead stays where it stopped.")
        .target("redirect.timeline.play")
        .focus("redirect.view")
        .focus("redirect.timeline")
        .action("Click the button again.")
        .missing("The play button is above the timeline, on the left.")
        .on_state("redirect.paused")
        .request("redirect.do", "pause");
    practice(t, "The side panel",
             "The panel on the right shows what is selected and its settings. It also shows Add, the list of problems and "
             "the mod settings when you open them.")
        .target("redirect.side")
        .missing("The side panel is on the right.");
    practice(t, "Scene settings",
             "With nothing selected, the panel shows the settings of the whole scene. Clicking empty space in the view "
             "also takes you there.")
        .target("kit.header_menu.File")
        .focus("redirect.menu.edit.settings")
        .action("Open the File menu and choose Scene settings.")
        .missing("File is at the top left of ReDirect.")
        .open("redirect.show", "object")
        .on_state("redirect.scene_selected")
        .press("kit.header_menu.File")
        .press("redirect.menu.edit.settings");
    practice(t, "Length and start",
             "Duration (seconds) is how long the scene lasts. Frames per second is how finely each second is divided. "
             "Starts decides what begins the scene: a mod script, the map loading, someone entering a trigger volume, or a "
             "player spawning.")
        .target("redirect.side")
        .missing("The side panel is on the right.");
    practice(t, "The status",
             "The status tells you whether anything is wrong with the scene. Ready means no errors were found.")
        .target("redirect.header.status")
        .focus("redirect.side")
        .action("Click the status to see the list of problems.")
        .missing("The status is at the bottom left of ReDirect.")
        .on_state("redirect.tab_problems")
        .request("redirect.show", "problems");
    practice(t, "Help while you work",
             "Rest the mouse on a button to read what it does. The File menu shows the keyboard shortcuts for "
             "many actions. Right-click a clip or a track name to see what you can do with it.")
        .target("redirect.timeline")
        .focus("kit.header_menu.File")
        .missing("The timeline is below the 3D view.");
    practice(t, "Start your own scene",
             "ReDirect opens with an empty scene. New scene in the File menu starts another one, New scene on a map "
             "shows a map behind it, so you can place things where they belong, and Open loads one you saved. Open a "
             "map adds a map to the scene you have open. Both map choices need a map file.")
        .target("kit.header_menu.File")
        .focus("redirect.menu.file.new")
        .focus("redirect.menu.file.new_map")
        .focus("redirect.menu.file.map")
        .missing("File is at the top left of ReDirect.");
}

RSR_TUTORIAL("redirect.place", "redirect", "Place things in the scene",
             "Add actors, props, nodes and trigger volumes, then move and turn them.")
{
    begin(t);
    t.step("What can be placed",
           "A scene is made of things placed in the 3D view. This tutorial adds a few to the practice scene and then "
           "moves them.")
        .open("redirect.load_example", kPractice);
    practice(t, "Open Add", "You add everything new from the Add button.")
        .target("kit.header.extra")
        .focus("redirect.side")
        .action("Click Add.")
        .missing("Add is at the top right of ReDirect.")
        .open("redirect.show", "properties")
        .on_state("redirect.tab_add")
        .request("redirect.show", "add");
    practice(t, "Nodes",
             "A node is a named spot that is not visible in the game. Use it to mark a place you will need again, "
             "such as where someone should stand.")
        .target("redirect.add.kind.node")
        .focus("redirect.side")
        .action("Click Node.")
        .missing("The cards are at the top of the Add panel.")
        .on_state("redirect.add_positions")
        .request("redirect.show", "add.positions");
    practice(t, "Choose a marker",
             "Clicking a tile does not add anything yet. It prepares the item, and a line of text tells you to click "
             "in the view. Place in viewport puts it in the middle of the view instead.")
        .target("redirect.add.tiles")
        .action("Click the Node tile.")
        .missing("The tiles are in the Add panel, below Search.")
        .open("redirect.show", "add.positions")
        .on_state("redirect.armed")
        .request("redirect.do", "arm");
    practice(t, "Place it", "The marker follows the mouse to show where it will land. Hold Shift to place more than "
                               "1, or press Esc to stop.")
        .target("redirect.view")
        .focus("redirect.add.tiles")
        .action("Click the ground in the view.")
        .missing("The 3D view is the large area on the left.")
        .on_state("redirect.did.position_added")
        .request("redirect.do", "place");
    practice(t, "Trigger volumes",
             "A trigger volume is an area that detects when someone walks in. It can also start a scene: choose When someone "
             "enters a trigger volume under Starts in the scene settings.")
        .target("redirect.add.kind.trigger")
        .focus("redirect.side")
        .action("Click Trigger volume.")
        .missing("The cards are at the top of the Add panel.")
        .open("redirect.show", "add")
        .on_state("redirect.add_zones")
        .request("redirect.show", "add.zones");
    practice(t, "Place a trigger volume",
             "A trigger volume is placed the same way as a node. You can change its size in the side panel afterwards.")
        .target("redirect.add.tiles")
        .focus("redirect.view")
        .action("Click a tile, then click the ground in the view.")
        .missing("The tiles are in the Add panel, below Search.")
        .open("redirect.show", "add.zones")
        .on_state("redirect.did.zone_added")
        .request("redirect.do", "place");
    practice(t, "Actors",
             "Actors are people and other things that can act. The full list is read from your own game files, so "
             "it needs the game folder in Settings. Without it, you can still search for plain objects.")
        .target("redirect.add.kind.actor")
        .focus("redirect.side")
        .action("Click Actor.")
        .missing("The cards are at the top of the Add panel.")
        .open("redirect.show", "add")
        .on_state("redirect.add_characters")
        .request("redirect.show", "add.characters");
    practice(t, "Search", "Search narrows the list to names that contain what you type.")
        .target("kit.search.##add-find")
        .focus("redirect.add.tiles")
        .action("Type door.")
        .missing("Search is in the Add panel, below the cards.")
        .open("redirect.show", "add.characters")
        .on_edit()
        .type("kit.search.##add-find", "door");
    practice(t, "Props",
             "Props are 3D models such as crates and furniture. They are listed from your game files, so this list "
             "stays empty until the game folder is set.")
        .target("redirect.add.kind.prop")
        .focus("redirect.side")
        .action("Click Prop.")
        .missing("The cards are at the top of the Add panel.")
        .open("redirect.show", "add")
        .on_state("redirect.add_props")
        .request("redirect.show", "add.props");
    practice(t, "Find your way back",
             "Drag in empty space to look around. If you get lost, this button moves the view so that the whole scene "
             "fits.")
        .target("redirect.view.frame")
        .focus("redirect.view")
        .action("Click Full view.")
        .missing("Full view is at the top right of the 3D view.")
        .on_click()
        .press("redirect.view.frame");
    practice(t, "Select and drag",
             "Click things to select them, or drag them along the ground. Hold Shift or Ctrl and click to select "
             "several.")
        .target("redirect.view")
        .action("Click the Crate.")
        .missing("The 3D view is the large area on the left.")
        .on_state("redirect.object_selected")
        .request("redirect.show", "object");
    practice(t, "The Move tool", "Move puts arrows on the selected thing. Each arrow moves it along 1 axis only. "
                               "Click Move again to put them away.")
        .target("redirect.tool.move")
        .focus("redirect.view")
        .action("Click Move.")
        .missing("Move is at the top left of the 3D view.")
        .open("redirect.show", "object")
        .on_state("redirect.tool_move")
        .press("redirect.tool.move");
    practice(t, "Move it", "Things snap to whole numbers while snap is on. Hold Alt to move freely.")
        .target("redirect.view")
        .action("Drag one of the arrows.")
        .missing("The 3D view is the large area on the left.")
        .open("redirect.show", "object")
        .on_state("redirect.did.moved")
        .request("redirect.do", "move_object");
    practice(t, "The Rotate tool", "Rotate puts rings on the selected thing. Drag a ring to turn it.")
        .target("redirect.tool.turn")
        .focus("redirect.view")
        .action("Click Rotate.")
        .missing("Rotate is at the top left of the 3D view.")
        .open("redirect.show", "object")
        .on_state("redirect.tool_turn")
        .press("redirect.tool.turn");
    practice(t, "Undo", "You can take back your changes 1 step at a time. Redo is in the File menu, under Edit.")
        .target("redirect.timeline.undo")
        .focus("redirect.view")
        .action("Click the undo button.")
        .missing("The undo button is above the timeline, on the right.")
        .on_state("redirect.did.undone")
        .request("redirect.do", "undo");
}

RSR_TUTORIAL("redirect.clips", "redirect", "Tracks and clips",
             "Make things act: add tracks and clips, then trim, move, copy and delete them.")
{
    begin(t);
    t.step("How things act",
           "An object does nothing until it has clips. A clip is 1 action, such as Move or Hide. Clips sit on a track, "
           "and each track belongs to 1 object or to the scene.")
        .target("redirect.timeline")
        .missing("The timeline is below the 3D view.")
        .open("redirect.load_example", kPractice);
    practice(t, "Add a track", "Actors you place get a track automatically. The Timeline menu adds more. Right-clicking the "
                               "ruler shows the same menu.")
        .target("kit.header_menu.File")
        .focus("redirect.menu.timeline")
        .focus("redirect.timeline.add_track")
        .action("Open the File menu, then Timeline, then Add track.")
        .missing("File is at the top left of ReDirect.")
        .on_click("redirect.timeline.add_track")
        .press("kit.header_menu.File")
        .press("redirect.menu.timeline")
        .press("redirect.timeline.add_track");
    practice(t, "The scene track",
             "A Scene track does not belong to an object. It holds actions for the whole scene, such as the camera. "
             "Your objects are listed under Actor track.")
        .target("redirect.timeline.add_track")
        .focus("redirect.timeline.add_track.scene")
        .focus("redirect.timeline")
        .action("Choose Scene track.")
        .missing("Open the File menu, then Timeline, then Add track.")
        .on_state("redirect.did.track_added")
        .request("redirect.do", "add_scene_track");
    practice(t, "Select a track", "Before you add a clip, select the track it should go on.")
        .target("redirect.timeline")
        .action("Click the name Crate on the left of the timeline.")
        .missing("The timeline is below the 3D view.")
        .on_state("redirect.object_track_selected")
        .request("redirect.show", "object_track");
    practice(t, "Choose the moment", "A new clip starts at the playhead, so put the playhead where the action should begin.")
        .target("redirect.timeline.ruler")
        .focus("redirect.timeline")
        .action("Click the ruler where the Crate track is empty, between its 2 clips.")
        .missing("The ruler is the strip of numbers at the top of the timeline.")
        .open("redirect.show", "object_track")
        .on_state("redirect.did.playhead")
        .request("redirect.do", "free_time");
    practice(t, "Add a clip",
             "The clip fills the free time up to the next clip. Add at the top lists clips "
             "too.")
        .target("redirect.props.add_clip")
        .focus("redirect.timeline")
        .action("Open Add a clip at the playhead, then choose Movement and Move.")
        .missing("Select the Crate track. The list is in the panel on the right.")
        .open("redirect.show", "object_track")
        .on_state("redirect.did.clip_added")
        .request("redirect.do", "add_move");
    practice(t, "Set the destination",
             "Destination is where the object ends up, as 3 numbers: 2 along the ground and 1 for height. The object "
             "slides there during the clip.")
        .target("redirect.side")
        .focus("redirect.view")
        .focus("redirect.timeline")
        .action("Change 1 of the Destination numbers.")
        .missing("Click the new Move clip. Its settings are in the panel on the right.")
        .open("redirect.show", "object_track")
        .on_state("redirect.did.setting_changed")
        .request("redirect.do", "set_destination");
    practice(t, "Trim it", "Trimming changes how long a clip lasts. A shorter Move covers the same distance faster.")
        .target("redirect.timeline")
        .action("Drag the right edge of the new clip to the left, to about a quarter of its length.")
        .missing("The timeline is below the 3D view.")
        .on_state("redirect.did.clip_trimmed")
        .request("redirect.do", "trim_clip");
    practice(t, "Move it",
             "Dragging the middle of a clip changes when it happens. Clips on 1 track never overlap. If you drag past "
             "half of a neighbour, the 2 swap places.")
        .target("redirect.timeline")
        .action("Drag the middle of the clip a little to the right.")
        .missing("The timeline is below the 3D view.")
        .on_state("redirect.did.clip_moved")
        .request("redirect.do", "move_clip");
    practice(t, "Duplicate", "Duplicate clip puts a copy right after the selected clip, if there is room.")
        .target("kit.header_menu.File")
        .focus("redirect.menu.edit")
        .focus("redirect.menu.edit.duplicate")
        .focus("redirect.timeline")
        .action("Open the File menu, then Edit, and choose Duplicate clip.")
        .missing("File is at the top left of ReDirect. Edit is in it.")
        .on_state("redirect.did.clip_added")
        .request("redirect.do", "duplicate");
    practice(t, "Copy", "Copy remembers what is selected. The scene does not change yet.")
        .target("kit.header_menu.File")
        .focus("redirect.menu.edit")
        .focus("redirect.menu.edit.copy")
        .focus("redirect.timeline")
        .action("Open the File menu, then Edit, and choose Copy.")
        .missing("File is at the top left of ReDirect. Edit is in it.")
        .on_state("redirect.did.copied")
        .request("redirect.do", "copy");
    practice(t, "Paste", "Paste puts the copy at the playhead, so move the playhead to a free moment first.")
        .target("kit.header_menu.File")
        .focus("redirect.menu.edit")
        .focus("redirect.menu.edit.paste")
        .focus("redirect.timeline")
        .action("Click the ruler where the track is empty, then choose Paste under File, Edit.")
        .missing("File is at the top left of ReDirect. Edit is in it.")
        .on_state("redirect.did.clip_added")
        .request("redirect.do", "paste");
    practice(t, "Delete", "Delete removes what is selected from the scene. You will bring it back in the next step.")
        .target("kit.header_menu.File")
        .focus("redirect.menu.edit")
        .focus("redirect.menu.edit.delete")
        .focus("redirect.timeline")
        .action("With the pasted clip selected, choose Delete under File, Edit.")
        .missing("File is at the top left of ReDirect. Edit is in it.")
        .on_state("redirect.did.clip_deleted")
        .request("redirect.do", "delete");
    practice(t, "Bring it back", "Undo works for deleting too, so it is safe to experiment.")
        .target("kit.header_menu.File")
        .focus("redirect.menu.edit")
        .focus("redirect.menu.edit.undo")
        .focus("redirect.timeline")
        .action("Choose Undo under File, Edit.")
        .missing("File is at the top left of ReDirect. Edit is in it.")
        .on_state("redirect.did.undone")
        .request("redirect.do", "undo");
    practice(t, "Leave a track out",
             "Rest the mouse on a track name to see its eye. It leaves that track out of the saved mod. The track stays in "
             "your scene, so you can turn it on again.")
        .target("redirect.timeline")
        .action("Click the eye beside Crate.")
        .missing("The timeline is below the 3D view.")
        .on_state("redirect.did.track_muted")
        .request("redirect.do", "leave_out_track");
}

RSR_TUTORIAL("redirect.timing", "redirect", "Timing and markers", "Move through time precisely and line things up.")
{
    begin(t);
    t.step("Good timing", "A scene feels right when each action happens at the right moment. These tools help you line "
                          "them up.")
        .target("redirect.timeline")
        .missing("The timeline is below the 3D view.")
        .open("redirect.load_example", kPractice);
    practice(t, "Go to the start", "This moves the playhead back to 0 seconds.")
        .target("kit.header_menu.File")
        .focus("redirect.menu.timeline")
        .focus("redirect.timeline.start")
        .action("Open the File menu, then Timeline, and choose Go to start.")
        .missing("File is at the top left of ReDirect.")
        .on_click("redirect.timeline.start")
        .press("kit.header_menu.File")
        .press("redirect.menu.timeline")
        .press("redirect.timeline.start");
    practice(t, "Zoom in", "Zooming in spreads out a short moment so that you can work precisely. Hold Shift and turn "
                           "the wheel to move sideways. The plus and minus above the timeline zoom too.")
        .target("redirect.timeline")
        .action("Hold Ctrl and turn the mouse wheel over the timeline.")
        .missing("The timeline is below the 3D view.")
        .on_state("redirect.did.zoomed")
        .request("redirect.do", "zoom");
    practice(t, "See it all", "This fits the whole scene in the timeline again.")
        .target("kit.header_menu.File")
        .focus("redirect.menu.timeline")
        .focus("redirect.timeline.fit")
        .focus("redirect.timeline")
        .action("Open the File menu, then Timeline, and choose Fit whole scene.")
        .missing("File is at the top left of ReDirect.")
        .on_click("redirect.timeline.fit")
        .press("kit.header_menu.File")
        .press("redirect.menu.timeline")
        .press("redirect.timeline.fit");
    practice(t, "Snap",
             "While Snap is on, whatever you drag snaps into line with nearby things, and things in the view move in "
             "whole numbers.")
        .target("kit.header_menu.File")
        .focus("redirect.menu.timeline")
        .focus("kit.icon_toggle.##snap")
        .action("Open the File menu, then Timeline, and choose Snap.")
        .missing("File is at the top left of ReDirect.")
        .on_state("redirect.did.snap_changed")
        .request("redirect.do", "switch_snap");
    practice(t, "Add a marker", "A marker is a named moment, such as the instant a door opens. It is added at the "
                                "playhead.")
        .target("redirect.timeline.ruler")
        .focus("redirect.timeline.add_marker")
        .focus("redirect.timeline")
        .action("Right-click the ruler and choose Add marker.")
        .missing("The ruler is the strip of numbers at the top of the timeline.")
        .on_state("redirect.did.marker_added")
        .request("redirect.do", "add_marker");
    practice(t, "Name it", "A name that says what happens makes a long scene easier to read.")
        .target("redirect.side")
        .focus("redirect.timeline")
        .action("Type a new name in the side panel.")
        .missing("Click the marker on the ruler. Its name is in the panel on the right.")
        .on_state("redirect.did.renamed")
        .request("redirect.do", "rename_marker");
    practice(t, "Move it", "Markers sit on the ruler. You can drag them to another time.")
        .target("redirect.timeline.ruler")
        .focus("redirect.timeline")
        .action("Drag your marker along the ruler.")
        .missing("The ruler is the strip of numbers at the top of the timeline.")
        .on_state("redirect.did.marker_moved")
        .request("redirect.do", "move_marker");
    practice(t, "Wait for marker",
             "This clip ties a track to a marker and must start exactly at it. If you move only 1 of them, ReDirect "
             "reports a problem, so you notice that they no longer match.")
        .target("redirect.timeline")
        .focus("redirect.side")
        .action("Click the clip called Wait for the marker on the Lift track.")
        .missing("The timeline is below the 3D view.")
        .on_state("redirect.clip_selected")
        .request("redirect.show", "marker_clip");
    practice(t, "Check the timing", "Playing the scene is the real test. You only hear sounds during playback, not "
                                    "while you drag the playhead.")
        .target("redirect.timeline.play")
        .focus("redirect.view")
        .focus("redirect.timeline")
        .action("Click the play button.")
        .missing("The play button is above the timeline, on the left.")
        .on_state("redirect.playing")
        .request("redirect.do", "play");
    practice(t, "Pause", "Pause at the moment you want to change.")
        .target("redirect.timeline.play")
        .focus("redirect.view")
        .focus("redirect.timeline")
        .action("Click the button again.")
        .missing("The play button is above the timeline, on the left.")
        .on_state("redirect.paused")
        .request("redirect.do", "pause");
}

RSR_TUTORIAL("redirect.properties", "redirect", "Properties and changing values",
             "Set names, exact numbers and extra properties, and change values during the scene.")
{
    begin(t);
    t.step("What properties are",
           "Properties are the settings of 1 thing: its name, where it is and how it behaves. The side panel shows them for "
           "whatever is selected.")
        .open("redirect.load_example", kPractice);
    practice(t, "Select an object", "Start by selecting what you want to change.")
        .target("redirect.view")
        .focus("redirect.side")
        .action("Click the Crate.")
        .missing("The 3D view is the large area on the left.")
        .on_state("redirect.object_selected")
        .request("redirect.show", "object");
    practice(t, "Give it a name", "Names help you find things again in the view, the timeline and the lists.")
        .target("redirect.side")
        .focus("redirect.view")
        .action("Type a new name in the side panel.")
        .missing("The side panel is on the right.")
        .open("redirect.show", "object")
        .on_state("redirect.did.renamed")
        .request("redirect.do", "rename_object");
    practice(t, "Exact position",
             "Type numbers here when dragging is not exact enough. This is where the object is before its first clip.")
        .target("redirect.side")
        .focus("redirect.view")
        .action("Change 1 number of Position or Rotation.")
        .missing("The side panel is on the right.")
        .open("redirect.show", "object")
        .on_state("redirect.did.moved")
        .request("redirect.do", "move_object");
    practice(t, "More settings",
             "This list holds the settings that are not in use yet. Attached to makes the object follow another one. "
             "Spawn time and Despawn time are the seconds at which it appears and disappears. Team decides which side "
             "it is on.")
        .target("redirect.props.more")
        .focus("redirect.side")
        .missing("More settings is near the bottom of the object's properties. Scroll the side panel down.")
        .open("redirect.show", "object");
    practice(t, "Add a property",
             "Extra properties are pairs of a key and a value given to the game when the object is created. The key "
             "names a setting, and the value is what it is set to. Use them only when you know which key you need, "
             "because ReDirect cannot explain every key.")
        .target("redirect.side")
        .action("Choose Extra properties under More settings, open Advanced and Extra properties, then click Add a "
                "property.")
        .missing("The side panel is on the right.")
        .open("redirect.show", "object")
        .on_state("redirect.did.property_added")
        .request("redirect.do", "add_property");
    practice(t, "Values that change",
             "A property is set once, before the scene runs. To change something during the scene, use a clip. Move "
             "and Turn change smoothly over their length. The clips under Changes, such as Hide or Set health, take "
             "effect at once.")
        .target("redirect.timeline")
        .missing("The timeline is below the 3D view.");
    practice(t, "Pick the moment", "The Crate will disappear at the playhead.")
        .target("redirect.timeline.ruler")
        .focus("redirect.timeline")
        .action("Click the ruler where the Crate track is empty, between its 2 clips.")
        .missing("The ruler is the strip of numbers at the top of the timeline.")
        .open("redirect.show", "object_track")
        .on_state("redirect.did.playhead")
        .request("redirect.do", "free_time");
    practice(t, "Add the change", "Hide makes the object invisible when the clip starts. A later Show clip would bring "
                                  "it back.")
        .target("redirect.props.add_clip")
        .focus("redirect.timeline")
        .action("Open Add a clip at the playhead, then choose Changes and Hide.")
        .missing("Select the Crate track. The list is in the panel on the right.")
        .open("redirect.show", "object_track")
        .on_state("redirect.did.clip_added")
        .request("redirect.do", "add_hide");
}

RSR_TUTORIAL("redirect.animation", "redirect", "Models and animations", "Give an object a model and animate it.")
{
    begin(t);
    t.step("What you need",
           "A model is the 3D shape of an object. An animation is movement made for a model. Both are read from your "
           "own game files, so set the game folder in Settings to try this part. Without it, you can still read along.")
        .open("redirect.load_example", kPractice);
    practice(t, "Select an object", "The model belongs to 1 object, so select that object first.")
        .target("redirect.view")
        .focus("redirect.side")
        .action("Click the Crate.")
        .missing("The 3D view is the large area on the left.")
        .on_state("redirect.object_selected")
        .request("redirect.show", "object");
    practice(t, "Pick a model",
             "This opens a list of the models in your game files. Type in Search models to narrow it, then click one. "
             "The box in the view becomes that model.")
        .target("redirect.props.pick_model")
        .focus("redirect.view")
        .action("Click Pick a model, then choose one if your game folder is set.")
        .missing("Pick a model is beside Model in the side panel. If Model is not there, add it from More settings.")
        .open("redirect.show", "object");
    practice(t, "The animation list",
             "Add animation lists the animations this actor's model can play. If it says it is waiting for the "
             "model, the model is still loading or none has been picked.")
        .target("redirect.anim.list")
        .focus("redirect.side")
        .missing("Add animation is at the bottom of the side panel. Scroll it down.")
        .open("redirect.show", "object");
    practice(t, "Search and preview",
             "Click a name in the list to see that animation on the actor. A preview does not change the scene.")
        .target("redirect.anim.search")
        .focus("redirect.anim.list")
        .focus("redirect.view")
        .missing("Search animations is below Add animation in the side panel.")
        .open("redirect.show", "object");
    practice(t, "Put it on the timeline",
             "Double-click a name or click the Add button to add the animation at the playhead. You can also drag it "
             "onto a track. With an animation clip selected, a click in the list replaces its animation.")
        .target("redirect.anim.add")
        .focus("redirect.anim.list")
        .focus("redirect.timeline")
        .missing("The Add button is below the animation list in the side panel.")
        .open("redirect.show", "object");
    practice(t, "Adjust timing",
             "An animation is a clip like any other. Drag its middle to change when it plays, or an edge to change how "
             "long it lasts. Turn on Loop to repeat the animation until the clip ends.")
        .target("redirect.timeline")
        .missing("The timeline is below the 3D view.");
}

RSR_TUTORIAL("redirect.camera", "redirect", "Camera, sound and effects", "Direct what players see and hear.")
{
    begin(t);
    t.step("Directing",
           "Camera clips take over what every player sees. They do not belong to an object, so they go on a scene track.")
        .open("redirect.load_example", kPractice);
    practice(t, "The scene track", "The practice scene already has a scene track, with a quiet opening and ending.")
        .target("redirect.timeline")
        .action("Click the name of the scene track, the last one in the list.")
        .missing("The timeline is below the 3D view.")
        .on_state("redirect.scene_track_selected")
        .request("redirect.show", "scene_track");
    practice(t, "Choose the moment", "The camera should take over right after the quiet opening.")
        .target("redirect.timeline.ruler")
        .focus("redirect.timeline")
        .action("Click the ruler just after the Quiet opening clip.")
        .missing("The ruler is the strip of numbers at the top of the timeline.")
        .open("redirect.show", "scene_track")
        .on_state("redirect.did.playhead")
        .request("redirect.do", "free_time");
    practice(t, "Camera cut",
             "A cut switches to a camera at once. Camera position is where the camera stands, and Camera rotation is "
             "the direction it looks in.")
        .target("redirect.props.add_clip")
        .focus("redirect.timeline")
        .focus("redirect.view")
        .action("Open Add a clip at the playhead, then choose Camera and Camera cut.")
        .missing("Select the scene track. The list is in the panel on the right.")
        .open("redirect.show", "scene_track")
        .on_state("redirect.did.clip_added")
        .request("redirect.do", "add_camera_cut");
    practice(t, "Camera move",
             "This clip moves the camera from where the last camera clip left it to a new place. The cut fills all the free "
             "time, so make room first. To keep the camera on an actor instead, add Camera follow and choose the actor, "
             "distance, height and angle.")
        .target("redirect.timeline")
        .focus("redirect.side")
        .action("Drag the right edge of the Camera cut to the left. Right-click the free time after it and choose Camera, "
                "then Camera move.")
        .missing("The timeline is below the 3D view.")
        .on_state("redirect.did.clip_added")
        .request("redirect.do", "add_camera_move");
    practice(t, "Return the view",
             "End with Return view to players. Without it, players keep looking through your camera.")
        .target("redirect.timeline")
        .focus("redirect.side")
        .action("Make room after the Camera move in the same way, then add Return view to players.")
        .missing("The timeline is below the 3D view.")
        .on_state("redirect.did.clip_added")
        .request("redirect.do", "add_camera_return");
    practice(t, "Sounds",
             "Play sound comes from an object, so it goes on that object's track. Sound at a place comes from a spot "
             "in the world. Dialogue can also show a subtitle. You choose the sound in the clip's settings, from "
             "the sounds in your game files.")
        .target("redirect.side")
        .focus("redirect.timeline")
        .missing("The side panel is on the right.");
    practice(t, "Effects",
             "An effect is something like smoke or sparks. Effect in world stays in 1 place, and Effect on actor "
             "follows an object. You choose effects from your game files too.")
        .target("redirect.side")
        .focus("redirect.timeline")
        .missing("The side panel is on the right.");
}

RSR_TUTORIAL("redirect.finish", "redirect", "Check, save and install", "Fix problems, save your work and try it in the "
                                                                       "game.")
{
    begin(t);
    t.step("From scene to game",
           "The last 3 tasks are to check the scene for mistakes, save it so that you can edit it later, and turn it "
           "into a mod.")
        .open("redirect.load_example", kPractice);
    practice(t, "Open Problems", "ReDirect checks the scene while you work and lists what it finds here.")
        .target("redirect.header.status")
        .focus("redirect.side")
        .action("Click the status.")
        .missing("The status is at the bottom left of ReDirect.")
        .open("redirect.show", "properties")
        .on_state("redirect.tab_problems")
        .request("redirect.show", "problems");
    practice(t, "Read the list",
             "Each line says what is wrong and, where possible, how to fix it. If a line is about something in the "
             "scene, click it to select that thing. Problems should be fixed, and warnings are worth reading.")
        .target("redirect.side")
        .missing("The side panel is on the right.")
        .open("redirect.show", "problems");
    practice(t, "Check game files",
             "This looks for the scene's models, sounds and effects in your game files. It only reads the files. It "
             "needs the game folder in Settings.")
        .target("kit.button.Check game files")
        .focus("redirect.side")
        .missing("The button is under Game files in Problems. Click Game files if it is closed.")
        .open("redirect.show", "problems");
    practice(t, "Save the scene",
             "Save writes a scene file, which is your working copy. The game cannot load it. Here, Save only writes "
             "over the practice file. Save as asks for a new place and leaves the old file unchanged.")
        .target("kit.header_menu.File")
        .focus("redirect.menu.file.save")
        .focus("redirect.menu.file.save_as")
        .action("Open the File menu and choose Save.")
        .missing("File is at the top left of ReDirect.")
        .on_click("redirect.menu.file.save");
    practice(t, "Mod settings", "These settings decide how the mod is made, and where it is saved.")
        .target("kit.header_menu.File")
        .focus("redirect.menu.export")
        .focus("redirect.side")
        .action("Open the File menu and choose Mod settings.")
        .missing("File is at the top left of ReDirect.")
        .open("redirect.show", "properties")
        .on_state("redirect.tab_export")
        .request("redirect.show", "export");
    practice(t, "Add objects to the map",
             "Some objects must be written into the map itself instead of being created by the script. When needed "
             "lets ReDirect decide, which suits most scenes.")
        .target("redirect.side")
        .missing("The side panel is on the right.")
        .open("redirect.show", "export");
    practice(t, "Save as mod",
             "This button saves the scene, then writes the mod files to a folder. For this tutorial, the folder is in "
             "the tutorial workspace and the game is not touched. With your own scene, ReDirect asks for a folder the "
             "first time.")
        .target("kit.header.primary")
        .focus("redirect.side")
        .action("Click Save as mod.")
        .missing("Save as mod is at the top right of ReDirect.")
        .open("redirect.practice_output")
        .on_state("redirect.mod_saved");
    practice(t, "What was written",
             "Files written lists every file of the mod, and Open folder shows them. If something could not be "
             "included, a line here says so.")
        .target("redirect.side")
        .missing("The side panel is on the right.")
        .open("redirect.show", "export");
    practice(t, "Install to game",
             "This button saves the scene, then writes the mod to the mods folder of the game set in Settings. Use it "
             "with a scene of your own. You do not need to install the practice scene, so just continue.")
        .target("kit.header.secondary")
        .missing("Install to game is at the top right of ReDirect.")
        .open("redirect.show", "export");
}
} // namespace
