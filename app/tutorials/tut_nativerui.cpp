// Native RUI tutorials. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/nativerui.
// The page shares its top bar, menus and status line with ReInterface, so those parts use the reinterface.* ids.
#include "foundation/ui_tutorial.hpp"

#define PRACTICE "nativerui/practice_control/control.json"
#define PICTURE "nativerui/practice_icon.png"
#define REFERENCE "nativerui/practice_reference.png"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

// A step that works on the practice project.
Step practice_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("nativerui.practice_open", "This step uses the practice project.");
}
// A practice step in 1 part of the parts list.
Step part_step(Tutorial &t, const char *part, const char *title, const char *body)
{
    return practice_step(t, title, body).open("nativerui.section", part);
}
// A practice step in the placement part.
Step placement_step(Tutorial &t, const char *title, const char *body)
{
    return part_step(t, "Canvas and placement", title, body);
}
// A step about the curve that the user added, with it opened.
Step curve_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .need("nativerui.has_curve", "This step uses a curve you added.")
        .open("nativerui.open_row", "new curve");
}
// A step inside the rule list, which needs at least 2 rules.
Step group_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .need("nativerui.transform_has_group", "This step uses a list with 2 rules.")
        .open("nativerui.section", "Transforms");
}
// A step about the picture that the image layer tutorial adds.
Step image_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .need("nativerui.has_image", "This step uses the practice picture.")
        .open("nativerui.section", "Image layers");
}
// The first step of a tutorial that goes straight to work: a fresh copy of the project is loaded as it appears.
Step fresh_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).open("nativerui.load_example", PRACTICE);
}
// A step whose task is to open a fresh copy of the practice project.
Step load_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .target("reinterface.file")
        .focus("nativerui.outline")
        .action("Click Do it for me, or open the File menu, choose Open... and pick the file below.")
        .missing("The File button is at the top left of the page.")
        .path(PRACTICE)
        .on_state("nativerui.practice_open")
        .wait_state("nativerui.idle")
        .request("nativerui.load_example", PRACTICE)
        .wait_state("nativerui.practice_open");
}
// Live plays widgets from a game. Without one, the step says how to get it.
Step live_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .need("nativerui.widget_on_stage",
              "This step needs a widget from a game on the stage. Open one with Decompile RPAK... in the File menu, "
              "or press Skip step to read on.");
}

RSR_TUTORIAL_LESSON("nativerui.practice_open", "Open the practice project")
{
    load_step(t, "Open the practice project",
              "This part works on a small project made for the tutorial. It is a copy, so your own files are not "
              "changed.");
}
RSR_TUTORIAL_LESSON("nativerui.has_image", "Add the practice picture")
{
    part_step(t, "Image layers", "Add the practice picture",
              "This part works on a picture placed on top of the widget. Do it for me adds one made for the tutorial.")
        .target("nativerui.image.add")
        .action("Click Add image layer... and pick the file below.")
        .missing("Click Image layers in the parts list on the left. The button is on the right.")
        .path(PICTURE)
        .on_state("nativerui.has_image")
        .wait_state("nativerui.idle")
        .request("nativerui.add_image", PICTURE)
        .wait_state("nativerui.has_image");
}
RSR_TUTORIAL_LESSON("nativerui.has_curve", "Add a curve")
{
    part_step(t, "Mappings", "Add a curve",
              "This part works on a curve of your own. A curve turns 1 number into another.")
        .target("nativerui.mapping.linear")
        .action("Click Add linear curve.")
        .missing("Click Mappings in the parts list on the left. The button is on the right.")
        .on_state("nativerui.has_curve")
        .press("nativerui.mapping.linear");
}

RSR_TUTORIAL_LESSON("nativerui.transform_has_group", "Add 2 rules")
{
    part_step(t, "Transforms", "Add 2 rules",
                 "This part works on a short list of rules made for the tutorial. Do it for me adds it to the practice "
                 "project.")
        .target("nativerui.transform.add")
        .focus("nativerui.part_panel")
        .action("Click Do it for me, or start editing and press Add group.")
        .missing("Click Transforms in the parts list on the left. Press Edit transform program structure on the "
                 "right first.")
        .on_state("nativerui.transform_has_group")
        .wait_state("nativerui.idle")
        .request("nativerui.transform_example")
        .wait_state("nativerui.transform_has_group");
}

RSR_TUTORIAL_LESSON("nativerui.has_hermite", "Add a smooth curve")
{
    part_step(t, "Mappings", "Add a smooth curve",
                 "This part works on a smooth curve of your own.")
        .target("nativerui.mapping.hermite")
        .action("Click Add Hermite curve.")
        .missing("Click Mappings in the parts list on the left. The button is on the right.")
        .on_state("nativerui.has_hermite")
        .press("nativerui.mapping.hermite");
}

RSR_TUTORIAL("nativerui.basics", "nativerui", "Start here",
             "Open a practice project and learn every part of the page.")
{
    t.examples("nativerui");
    t.unsaved("nativerui.unsaved");
    t.step("Welcome to game widgets",
           "RUI is the format Respawn's games use for interface pieces such as health bars, prompts and counters. Each "
           "piece is called a widget. The \"Game RUI\" tab of ReInterface opens a widget taken from a game, shows how "
           "it is built and lets you change it. Your changes stay in this tool until you save or build.")
        .sharp();
    load_step(t, "Where widgets come from",
              "Games store widgets in RPAK files. An RPAK is a package that holds many game files. Taking a widget out "
              "of it is called decompiling, and gives you a folder with a file named control.json, which is what you "
              "edit here. This tour uses a practice project, so you do not need a game.");
    t.step("The Game RUI tab",
           "ReInterface has 2 tabs. \"Game RUI\" is for widgets from a game. \"Widget\" is for building your own "
           "from nothing.")
        .target("reinterface.mode.Game RUI")
        .focus("reinterface.mode.Widget")
        .action("Click Game RUI.")
        .missing("Open ReInterface. The Game RUI tab is in the bar at the top of the page.")
        .on_click()
        .press("reinterface.mode.Game RUI");
    practice_step(t, "Edit and Live",
                  "\"Edit\" shows the parts of the widget and lets you change them. \"Live\" plays the widget over "
                  "time. Stay on \"Edit\" for now.")
        .target("kit.segment.native-view.Edit")
        .focus("kit.segment.native-view.Live")
        .action("Click Edit.")
        .missing("Open ReInterface, then click the Game RUI tab at the top. Edit and Live are beside it.")
        .on_click()
        .set_int("kit.segmented.native-view", 0);
    part_step(t, "Canvas and placement", "The open widget",
              "This box describes the widget: its name, GUID, file, size, and the number of styles and jobs it has. A "
              "GUID is a long number that identifies a game file. A job is 1 drawing step.")
        .target("nativerui.outline")
        .missing("The box is on the left side of the page.");
    practice_step(t, "The parts list",
                  "The widget is divided into parts, and each name in this list opens 1 of them. \"Arguments\" holds "
                  "the values the game sends to the widget.")
        .target("nativerui.part.Arguments")
        .focus("nativerui.outline")
        .focus("nativerui.part_panel")
        .action("Click Arguments.")
        .missing("The parts list is on the left side of the page.")
        .on_click()
        .press("nativerui.part.Arguments");
    practice_step(t, "The selected part",
                  "This panel shows the selected part and the values you can change. The numbers follow the game's own "
                  "format, so change 1 thing at a time and look at the result.")
        .target("nativerui.part_panel")
        .focus("nativerui.outline")
        .missing("The panel is on the right side of the page.");
    practice_step(t, "The preview",
                  "This area shows the widget. The practice project has no game pictures or fonts, so it is normal if "
                  "you only see a message here.")
        .target("nativerui.preview")
        .missing("The preview is in the middle of the page.");
    practice_step(t, "Preview options",
                  "\"Render draft\" redraws the preview with your unsaved changes. Other options appear in this box "
                  "when the widget needs them.")
        .target("nativerui.render_draft")
        .focus("nativerui.options")
        .focus("nativerui.preview")
        .action("Click Render draft.")
        .missing("Render draft is in the box below the parts list on the left.")
        .on_click();
    practice_step(t, "Make more room",
                  "Drag the lines beside the preview to change the width of the panels. A wider right panel helps with "
                  "long names.")
        .target("nativerui.preview")
        .focus("nativerui.outline")
        .focus("nativerui.part_panel")
        .missing("The preview is in the middle of the page.");
    t.step("The status line",
           "The line at the bottom shows what is happening. Red means a problem and gives the reason. You are ready "
           "for the other tutorials.")
        .target("reinterface.status")
        .missing("The status line is at the bottom of the page.");
}

RSR_TUTORIAL("nativerui.decompile", "nativerui", "Take a widget out of a game file",
             "Browse a package, open a widget and keep a copy. Needs a game file of your own.")
{
    t.examples("nativerui");
    t.unsaved("nativerui.unsaved");
    t.step("Browse a package",
           "\"Browse RPAK widgets...\" in the \"File\" menu lists the widgets in 1 RPAK. Use it when you do not "
           "know the name of the widget. It changes nothing.")
        .target("reinterface.file")
        .focus("nativerui.file.browse")
        .action("Open File and choose Browse RPAK widgets...")
        .missing("The File button is at the top left of the page.")
        .on_state("nativerui.operation_open")
        .wait_state("nativerui.idle")
        .request("nativerui.operation", "list");
    t.step("Choose the package",
           "This window asks for what the job needs. A * marks a box you must fill in. \"Path *\" is the RPAK file. "
           "This step needs a game file of your own, so press Skip step if you have none.")
        .open("nativerui.operation", "list")
        .target("nativerui.operation.field.path")
        .focus("nativerui.operation_window")
        .action("Pick an RPAK file in Path *.")
        .missing("Open File and choose Browse RPAK widgets... to see this window.")
        .on_state("nativerui.list_path_set");
    t.step("Run it",
           "\"Run operation\" starts the job. The list opens when the tool has read the file. \"Cancel\" closes the "
           "window.")
        .open("nativerui.operation", "list")
        .target("nativerui.operation.run")
        .focus("nativerui.operation_window")
        .action("Click Run operation, or press Skip step.")
        .missing("Open File and choose Browse RPAK widgets... to see this window.")
        .on_state("nativerui.widgets_listed");
    t.step("Find and open a widget",
           "Type part of a name to shorten the list. Click a widget to decompile it and open it.")
        .target("nativerui.widgets")
        .action("Click a widget, or press Skip step.")
        .missing("The list opens after a package has been read.")
        .on_state("nativerui.game_widget_open");
    t.step("When you know the name",
           "\"Decompile RPAK...\" opens 1 widget directly. Enter the package in \"Path *\" and the widget's name or "
           "GUID in \"Asset\". You can also drop an RPAK on the ReInterface page.")
        .target("reinterface.file")
        .focus("nativerui.file.decompile")
        .focus("nativerui.operation_window")
        .action("Open File and choose Decompile RPAK...")
        .missing("The File button is at the top left of the page.")
        .on_state("nativerui.decompile_open")
        .wait_state("nativerui.idle")
        .request("nativerui.operation", "decompile");
    practice_step(t, "Keep a copy",
                  "A decompiled widget is kept in a temporary folder at first. \"Save project...\" asks for a folder "
                  "and writes the project there with your changes. You can try it with the practice project.")
        .open("reinterface.open_file_menu")
        .target("nativerui.file.save_project")
        .focus("reinterface.file")
        .focus("reinterface.status")
        .action("Choose Save project... and pick a folder, or press Skip step.")
        .missing("Click File at the top left. Save project... is in the menu.")
        .path("nativerui")
        .on_state("nativerui.project_saved");
    load_step(t, "Open it next time",
              "To continue later, choose \"Open...\" and pick the control.json file in the saved folder. Keep the "
              "files beside it, because the project needs them.");
}

RSR_TUTORIAL("nativerui.placement", "nativerui", "Place a widget on screen or in the world",
             "Choose where a script shows the widget.")
{
    t.examples("nativerui");
    t.unsaved("nativerui.unsaved");
    fresh_step(t, "Set the resolution",
               "\"Resolution\" is the width and height of the widget's own drawing area. Every position inside the "
               "widget is measured on this area, so change it only when you need a different shape.")
        .target("nativerui.resolution")
        .focus("nativerui.part_panel")
        .missing("Click Canvas and placement in the parts list on the left. Resolution is on the right.");
    placement_step(t, "Choose a placement",
                   "\"Placement\" sets how a script shows this widget. \"Screen / viewmodel\" puts it on the screen. "
                   "\"World plane\" puts it on a flat surface in the game world, like a sign, and \"World sphere\" "
                   "wraps it around part of a sphere. \"Nested widget\" puts it inside another widget.")
        .target("nativerui.placement.Placement")
        .focus("nativerui.part_panel")
        .action("Choose World plane in Placement.")
        .missing("Click Canvas and placement in the parts list on the left. Placement is on the right.")
        .on_state("nativerui.placed_plane")
        .wait_state("nativerui.idle")
        .request("nativerui.set_placement", "plane");
    placement_step(t, "Place a world plane",
                   "\"Corner / sphere origin\" is where the surface starts. Its 3 numbers are a position in the world. "
                   "\"Right vector\" and \"Down vector\" set the direction and length of the width and the height. "
                   "\"Parent attachment\" is the name of a point to attach the widget to.")
        .target("nativerui.place.origin")
        .focus("nativerui.place.right")
        .focus("nativerui.place.down")
        .focus("nativerui.place.attachment")
        .focus("nativerui.preview")
        .action("Change a number and look at the preview, then press Next.")
        .missing("Choose World plane in Placement first.")
        .wait_state("nativerui.idle")
        .request("nativerui.set_placement", "plane");
    placement_step(t, "Clip at the plane",
                      "\"Plane clip flag\" controls clipping for a plane in the world. When it is on, anything that "
                      "goes past the edges of the plane is cut off.")
        .target("nativerui.place.clip")
        .focus("nativerui.preview")
        .action("Tick Plane clip flag and look at the preview, then press Next.")
        .missing("Choose World plane in Placement first.")
        .wait_state("nativerui.idle")
        .request("nativerui.set_placement", "plane");
    placement_step(t, "Things in front of the widget",
                      "In the world, a wall can stand in front of your widget. \"Preview depth cut\" simulates this. "
                      "\"Depth from surface origin\" then appears and sets how far away the cut is. Both affect only "
                      "the preview and do not change the widget.")
        .target("nativerui.place.preview_depth")
        .focus("nativerui.place.preview_depth_cut")
        .focus("nativerui.preview")
        .action("Tick Preview depth cut.")
        .missing("Choose World plane in Placement first.")
        .on_state("nativerui.placed_depth")
        .wait_state("nativerui.idle")
        .request("nativerui.set_place", "preview_depth=true");
    placement_step(t, "Compare with the game",
                      "\"Capture native world pass\" asks a running game to draw the widget in the world and shows the "
                      "picture as \"Native world pass output\". Use it to check the preview against the real result. "
                      "It needs a running game and a widget from it. Without them it says \"World pass unavailable\".")
        .target("nativerui.world_pass")
        .focus("nativerui.part_panel")
        .missing("Choose World plane in Placement first. The button is below the boxes.");
    placement_step(t, "Place it on a sphere",
                      "\"World sphere\" bends the widget around part of a sphere. \"Radius\" is the size of the "
                      "sphere. A larger radius gives a flatter widget.")
        .target("nativerui.placement.Placement")
        .focus("nativerui.place.radius")
        .focus("nativerui.preview")
        .action("Choose World sphere in Placement.")
        .missing("Click Canvas and placement in the parts list on the left. Placement is on the right.")
        .on_state("nativerui.placed_sphere")
        .wait_state("nativerui.idle")
        .request("nativerui.set_placement", "sphere");
    placement_step(t, "How far it wraps",
                      "\"Horizontal arc (degrees)\" and \"Vertical arc (degrees)\" set how far the widget reaches "
                      "around the sphere. 360 is all the way around. \"Subdivision (degrees)\" is the size of each "
                      "flat piece that makes up the curve. Smaller pieces look rounder.")
        .target("nativerui.place.horizontal_arc")
        .focus("nativerui.place.vertical_arc")
        .focus("nativerui.place.arc_step")
        .focus("nativerui.preview")
        .action("Change an arc and look at the preview, then press Next.")
        .missing("Choose World sphere in Placement first.")
        .wait_state("nativerui.idle")
        .request("nativerui.set_placement", "sphere");
    placement_step(t, "Put it inside another widget",
                      "\"Nested widget\" shows this widget inside a larger one. \"Parent argument name\" is the name "
                      "of the argument in the larger widget that receives it. The preview shows only the inner widget, "
                      "before the larger one positions it.")
        .target("nativerui.placement.Placement")
        .focus("nativerui.place.macro_or_slot")
        .action("Choose Nested widget in Placement.")
        .missing("Click Canvas and placement in the parts list on the left. Placement is on the right.")
        .on_state("nativerui.placed_nested")
        .wait_state("nativerui.idle")
        .request("nativerui.set_placement", "nested");
    placement_step(t, "Put it in a sentence",
                   "\"Embedded text\" puts the widget in a line of text, like a button picture in a hint. \"Preview "
                   "text before\" and \"Preview text after\" show how the widget looks between words. They affect only "
                   "the preview.")
        .target("nativerui.placement.Placement")
        .focus("nativerui.place.text_before")
        .focus("nativerui.place.text_after")
        .focus("nativerui.preview")
        .action("Choose Embedded text in Placement.")
        .missing("Click Canvas and placement in the parts list on the left. Placement is on the right.")
        .on_state("nativerui.placed_embedded")
        .wait_state("nativerui.idle")
        .request("nativerui.set_placement", "embedded");
    placement_step(t, "The name in the sentence",
                      "\"Text substitution name\" is the word a script uses to mark the widget's place in the "
                      "sentence. The tool starts with the name of your widget.")
        .target("nativerui.place.macro_or_slot")
        .focus("nativerui.place.text_before")
        .focus("nativerui.place.text_after")
        .missing("Choose Embedded text in Placement first.");
    placement_step(t, "On an object or at the cursor",
                      "\"Static prop\" is for a map object that carries the widget, such as a screen on a wall. The "
                      "object itself names the widget, so there is nothing to fill in. \"Cursor tooltip\" is for a "
                      "hint beside the mouse pointer in a menu.")
        .target("nativerui.placement.Placement")
        .focus("nativerui.part_panel")
        .action("Choose Static prop in Placement.")
        .missing("Click Canvas and placement in the parts list on the left. Placement is on the right.")
        .on_state("nativerui.placed_prop")
        .wait_state("nativerui.idle")
        .request("nativerui.set_placement", "static_prop");
    placement_step(t, "Draw group",
                      "\"Draw group\" appears for \"Screen / viewmodel\". \"HUD\" is the information on your screen "
                      "while you play. \"Cockpit\" and \"Viewmodel\" are for things close to your eyes, such as your "
                      "weapon. \"Post effects\" is drawn with the screen effects.")
        .target("nativerui.placement.Placement")
        .focus("nativerui.placement.Draw group")
        .action("Choose Screen / viewmodel in Placement.")
        .missing("Click Canvas and placement in the parts list on the left. Placement is on the right.")
        .on_state("nativerui.placed_screen")
        .wait_state("nativerui.idle")
        .request("nativerui.set_placement", "screen");
    placement_step(t, "Sort key",
                      "\"Sort key\" is a number that sets the drawing order when widgets overlap. If another widget "
                      "covers yours, try a different number and test it in the game.")
        .target("nativerui.place.sort_key")
        .focus("nativerui.placement.Draw group")
        .missing("Choose Screen / viewmodel in Placement first.");
    practice_step(t, "Export the script",
                  "\"Placement script...\" in the \"Build\" menu writes a script file with this placement. A script is "
                  "a text file with instructions for the game. You choose the file name in the next window, and "
                  "nothing is written until you press \"Run operation\".")
        .open("reinterface.open_build_menu")
        .target("nativerui.build.placement")
        .focus("reinterface.build")
        .focus("nativerui.operation_window")
        .action("Choose Placement script... to see the window.")
        .missing("Click Build at the top of the page. The entry is in the menu.")
        .on_state("nativerui.operation_open")
        .wait_state("nativerui.idle")
        .request("nativerui.operation", "placement");
}

RSR_TUTORIAL("nativerui.images", "nativerui", "Add and animate image layers",
             "Put your own picture on a widget, animate it and let a script control it.")
{
    t.examples("nativerui");
    t.unsaved("nativerui.unsaved");
    fresh_step(t, "Add an image layer",
               "An image layer is your own picture on top of the widget. It must be a PNG file. Do it for me adds a "
               "practice picture.")
        .target("nativerui.image.add")
        .focus("nativerui.part.Image layers")
        .focus("nativerui.part_panel")
        .action("Click Image layers on the left, then Add image layer... and pick the file below.")
        .missing("Click Image layers in the parts list on the left. The button is on the right.")
        .path(PICTURE)
        .on_state("nativerui.has_image")
        .request("nativerui.section", "Image layers")
        .wait_state("nativerui.idle")
        .request("nativerui.add_image", PICTURE)
        .wait_state("nativerui.has_image");
    image_step(t, "Move and resize it",
               "Drag the picture on the preview to move it, or drag the small square at its lower right corner to "
               "resize it. For exact numbers, use the \"X / Y / width / height\" boxes.")
        .target("nativerui.preview")
        .focus("nativerui.image.rect")
        .action("Drag the picture to a new place.")
        .missing("The preview is in the middle of the page.")
        .on_state("nativerui.image_moved")
        .wait_state("nativerui.idle")
        .request("nativerui.set_image", "x=0.1\ny=0.1");
    image_step(t, "Order and removal",
               "The list shows your pictures. \"Move forward\" brings a picture closer to the front and \"Move back\" "
               "sends it further back. \"Remove image\" takes it off the widget.")
        .target("nativerui.image.list")
        .focus("nativerui.image.forward")
        .focus("nativerui.image.back")
        .focus("nativerui.image.remove")
        .missing("Click Image layers in the parts list on the left. The list is on the right.");
    image_step(t, "Opacity and rotation",
               "\"Opacity\" sets how solid the picture is, and \"Rotation\" turns it. Turning a picture also switches "
               "on \"Live Squirrel controls\", which lets a script move the picture while the game runs. Squirrel is "
               "the script language of these games.")
        .target("nativerui.image.opacity")
        .focus("nativerui.image.rotation")
        .focus("nativerui.image.live")
        .focus("nativerui.preview")
        .action("Drag Opacity down to about 50.")
        .missing("Click Image layers in the parts list on the left. Opacity is on the right.")
        .on_state("nativerui.image_faded")
        .wait_state("nativerui.idle")
        .request("nativerui.set_image", "opacity=0.5");
    image_step(t, "Your first keyframe",
               "A keyframe stores how the picture looks at 1 moment. With \"Time\" at 0, \"Add keyframe\" stores how "
               "it looks at the start.")
        .target("nativerui.image.add_key")
        .focus("nativerui.image.time")
        .action("Type 0 in Time and click Add keyframe.")
        .missing("Click Image layers on the left and scroll to Animation on the right.")
        .on_state("nativerui.image_1_key")
        .wait_state("nativerui.idle")
        .request("nativerui.set_image", "time=0")
        .press("nativerui.image.add_key");
    image_step(t, "Change the pose",
               "A pose is the position, size, rotation and opacity of the picture. Go to another moment and give the "
               "picture a new pose. If \"Edit pose at time\" is shown, press it before you move the picture.")
        .target("nativerui.image.time")
        .focus("nativerui.image.edit_pose")
        .focus("nativerui.preview")
        .action("Type 1 in Time, then drag the picture somewhere else.")
        .missing("Click Image layers on the left and scroll to Animation on the right.")
        .on_state("nativerui.image_new_pose")
        .wait_state("nativerui.idle")
        .request("nativerui.set_image", "time=1\nx=0.6\ny=0.5");
    image_step(t, "The second keyframe",
               "The picture can now move between 2 poses. \"Easing to next key\" sets how it speeds up and slows down "
               "on the way. If a keyframe already exists at this time, the button says \"Update keyframe\". \"Delete "
               "keyframe\" removes it.")
        .target("nativerui.image.add_key")
        .focus("nativerui.image.easing")
        .focus("nativerui.image.delete_key")
        .action("Click Add keyframe again.")
        .missing("Click Image layers on the left and scroll to Animation on the right.")
        .on_state("nativerui.image_2_keys")
        .press("nativerui.image.add_key");
    image_step(t, "Play it",
               "\"Play\" runs the animation. Drag the slider to look at a single moment. Tick \"Loop\" to repeat.")
        .target("nativerui.image.play")
        .focus("nativerui.image.scrub")
        .focus("nativerui.image.loop")
        .focus("nativerui.preview")
        .action("Click Play.")
        .missing("Click Image layers on the left and scroll to Animation on the right.")
        .on_state("nativerui.image_playing")
        .press("nativerui.image.play");
    image_step(t, "The keyframe list",
               "\"Keyframes\" lists each stored moment with its time. The number beside the name is the number of "
               "keyframes.")
        .target("nativerui.image.keys")
        .focus("nativerui.part_panel")
        .action("Click Keyframes to open the list.")
        .missing("Click Image layers on the left and scroll to Animation on the right.")
        .on_click()
        .press("nativerui.image.keys");
    image_step(t, "Values a script can change",
               "\"Widget arguments\" lists named values, 1 per line, that a script can change while the game runs. The "
               "number after = is the starting value.")
        .target("nativerui.image.arguments")
        .action("Type show_bar = 1 in Widget arguments.")
        .missing("Click Image layers on the left and scroll to Animation on the right.")
        .on_state("nativerui.image_has_argument")
        .wait_state("nativerui.idle")
        .request("nativerui.set_image", "arguments=show_bar = 1");
    image_step(t, "Use the value",
               "\"Layer bindings\" connects a property to a formula, 1 per line. With the line below, the picture "
               "fades in and out, and is visible only while show_bar is 1. A binding replaces the keyframes of that "
               "property.")
        .target("nativerui.image.bindings")
        .focus("nativerui.image.arguments")
        .focus("nativerui.preview")
        .action("Type opacity = show_bar * pulse(time) in Layer bindings.")
        .missing("Click Image layers on the left and scroll to Animation on the right.")
        .on_state("nativerui.image_bound")
        .wait_state("nativerui.idle")
        .request("nativerui.set_image", "arguments=show_bar = 1\nbindings=opacity = show_bar * pulse(time)");
    part_step(t, "Image layers", "Use an input the widget already has",
                 "Some widgets have an image input, a place the game fills with a picture. For these, the \"Bind image "
                 "input...\" button appears. It gives the input a starting picture of your own.")
        .target("nativerui.image.bind")
        .focus("nativerui.part_panel")
        .action("Click Bind image input...")
        .missing("Click Image layers in the parts list on the left. The button is beside Add image layer...")
        .on_state("nativerui.binding_open")
        .wait_state("nativerui.idle")
        .request("nativerui.operation", "add-input");
    t.step("Choose the input",
           "A widget can have several inputs. \"Image input\" lists them as slots, with the location where each one is "
           "stored. \"Arguments\" shows the same slots with their names.")
        .need("nativerui.practice_open", "This step uses the practice project.")
        .open("nativerui.operation", "add-input")
        .target("nativerui.binding.input")
        .focus("nativerui.binding")
        .missing("Click Image layers in the parts list on the left, then Bind image input... on the right.");
    t.step("Make an atlas",
           "The game reads pictures from an atlas, which is 1 big picture that holds many small ones. \"Export atlas "
           "for local image...\" asks for your picture and a folder, writes an atlas recipe there and fills in the "
           "path for you. The recipe must still be packed before the game can use it.")
        .need("nativerui.practice_open", "This step uses the practice project.")
        .open("nativerui.operation", "add-input")
        .target("nativerui.binding.export")
        .focus("nativerui.binding")
        .action("Press Next, or click the button and choose a folder.")
        .missing("Click Image layers in the parts list on the left, then Bind image input... on the right.");
    t.step("Type the path",
           "If the picture is already in an atlas, type its name in \"Atlas image path\". This is the name inside the "
           "game, not a file on your disk. \"Apply Image\" stays grey while the box is empty.")
        .need("nativerui.practice_open", "This step uses the practice project.")
        .open("nativerui.operation", "add-input")
        .target("nativerui.binding.path")
        .focus("nativerui.binding.apply")
        .focus("nativerui.binding")
        .action("Type rui/practice/icon in Atlas image path.")
        .missing("Click Image layers in the parts list on the left, then Bind image input... on the right.")
        .on_state("nativerui.binding_filled")
        .type("nativerui.binding.path", "rui/practice/icon");
    t.step("Apply or cancel",
           "\"Apply Image\" stores the picture as the default in your project. It does not write a game file, so build "
           "the widget to see it in the game. \"Cancel\" closes the window without a change.")
        .need("nativerui.practice_open", "This step uses the practice project.")
        .open("nativerui.operation", "add-input")
        .target("nativerui.binding.apply")
        .focus("nativerui.binding.cancel")
        .focus("nativerui.binding")
        .action("Click Apply Image.")
        .missing("Click Image layers in the parts list on the left, then Bind image input... on the right.")
        .on_state("nativerui.input_bound")
        .type("nativerui.binding.path", "rui/practice/icon")
        .press("nativerui.binding.apply");
    practice_step(t, "Build a widget with image layers",
                  "Build a widget that has image layers with \"UI RPAK bundle...\" in the \"Build\" menu. \"Recompile "
                  "RPAK...\" is grey while there are image layers. The tutorial about building explains both.")
        .target("reinterface.build")
        .missing("Build is in the bar at the top of the page.");
}

RSR_TUTORIAL("nativerui.values", "nativerui", "Arguments and default values",
             "Read the values a game sends to a widget and change their starting values.")
{
    t.examples("nativerui");
    t.unsaved("nativerui.unsaved");
    fresh_step(t, "Arguments of the widget",
               "Arguments are the values the game sends to the widget, such as a name or an amount. Each row shows "
               "the name, the type and where the value is stored.")
        .target("nativerui.argument.health")
        .focus("nativerui.part.Arguments")
        .focus("nativerui.part_panel")
        .action("Click Arguments on the left, then open the row health.")
        .missing("Click Arguments in the parts list on the left. The rows are on the right.")
        .on_click()
        .request("nativerui.section", "Arguments")
        .press("nativerui.argument.health");
    part_step(t, "Arguments", "Read a row",
                 "The type comes after the name. A \"float\" is a number that can have a decimal part, and an "
                 "\"image\" is a picture. The word byte and its number say where the value is stored. The last part is "
                 "the hash, a short code the game uses in place of the name.")
        .target("nativerui.argument.glow")
        .focus("nativerui.argument.picture")
        .focus("nativerui.part_panel")
        .missing("Click Arguments in the parts list on the left. The rows are on the right.");
    part_step(t, "Arguments", "Change a default",
              "\"Default\" is the value the widget starts with. After you change it, \"Restore stock default\" appears "
              "and brings the original back.")
        .target("nativerui.argument_default")
        .focus("nativerui.argument_restore")
        .focus("nativerui.argument.health")
        .action("Open the row health and change Default to 80.")
        .missing("Click the row health to open it. Default is inside.")
        .on_state("nativerui.default_changed")
        .request("nativerui.open_row", "health")
        .wait_state("nativerui.idle")
        .request("nativerui.set_default", "health=80");
    part_step(t, "Arguments", "Put the original back",
                 "\"Restore stock default\" is shown only after you change a value. Stock means the value that came "
                 "with the widget. Use it when a change did not help.")
        .target("nativerui.argument_restore")
        .focus("nativerui.argument_default")
        .action("Click Restore stock default.")
        .missing("Open the row health and change Default first. The button is beside it.")
        .on_click()
        .request("nativerui.open_row", "health")
        .press("nativerui.argument_restore");
    part_step(t, "Arguments", "Rows without a default",
                 "Some rows say \"No editable value in the authored defaults block.\" The game always supplies those "
                 "values, so there is nothing to change here. An older project can show a plain table with \"Slot\", "
                 "\"Type\", \"Value offset\", \"Short hash\" and \"Default\". You can read that table but not edit it.")
        .target("nativerui.part_panel")
        .missing("Click Arguments in the parts list on the left. The rows are on the right.");
    part_step(t, "Arguments", "Argument clusters",
              "The game finds arguments through small lookup groups called clusters, which this table lists. Most "
              "people never need to change anything here.")
        .target("nativerui.clusters")
        .focus("nativerui.part_panel")
        .action("Click Argument clusters.")
        .missing("Click Arguments in the parts list on the left and scroll down on the right.")
        .on_click()
        .press("nativerui.clusters");
    part_step(t, "Arguments", "Read the cluster table",
                 "\"First slot\" and \"Count\" say which arguments a cluster holds. \"Hash multiplier\" and "
                 "\"Hash addend\" are the 2 numbers the game uses to find a name quickly. \"Default bytes\" and "
                 "\"Instance bytes\" say how much memory the widget needs.")
        .target("nativerui.part_panel")
        .focus("nativerui.clusters")
        .missing("Click Arguments in the parts list on the left. Argument clusters is at the end on the right.");
}

RSR_TUTORIAL("nativerui.styles", "nativerui", "Styles",
             "Find the colours, tint and text settings of a widget and learn what a data offset is.")
{
    t.examples("nativerui");
    t.unsaved("nativerui.unsaved");
    fresh_step(t, "What a style is",
                  "A style is a look that jobs can share: colour, tint, blending and, for text, the font. The line at "
                  "the top says how many numbers each style has. Open \"Style 0\" to see them.")
        .target("nativerui.style.Style 0")
        .focus("nativerui.part.Styles")
        .focus("nativerui.part_panel")
        .action("Click Styles on the left, then Style 0.")
        .missing("Click Styles in the parts list on the left. The rows are on the right.")
        .on_click()
        .request("nativerui.section", "Styles")
        .press("nativerui.style.Style 0");
    part_step(t, "Styles", "What a data offset is",
                 "Most boxes end in \"data offset\". The number is not the colour itself but the address in the "
                 "widget's data where the colour is read. This lets a script change the value while the game runs. "
                 "Never type a colour here.")
        .target("nativerui.part_panel")
        .focus("nativerui.style.Style 0")
        .missing("Click Styles in the parts list on the left. Then open Style 0 on the right.");
    part_step(t, "Styles", "The main colour",
                 "\"Red data offset\", \"Green data offset\" and \"Blue data offset\" point to the 3 parts of the "
                 "colour. \"Alpha data offset\" points to its opacity. If 2 styles hold the same offsets, they always "
                 "have the same colour.")
        .target("nativerui.part_panel")
        .focus("nativerui.style.Style 0")
        .missing("Click Styles in the parts list on the left. Then open Style 0 on the right.");
    part_step(t, "Styles", "Change an offset",
                 "Changing an offset makes the style read another value of the widget. Here you make red read the "
                 "value stored at byte 8. In your own work, look in \"Arguments\" for the byte of the value you "
                 "want.")
        .target("nativerui.part_panel")
        .focus("nativerui.style.Style 0")
        .action("Type 8 in Red data offset.")
        .missing("Click Styles in the parts list on the left. Then open Style 0 on the right.")
        .on_state("nativerui.style_changed")
        .wait_state("nativerui.idle")
        .request("nativerui.style_example");
    part_step(t, "Styles", "Tint, hue and brightness",
                 "The 4 tint boxes, such as \"Tint red data offset\", point to a second colour that is multiplied in. "
                 "\"Hue data offset\" shifts the colour around the colour wheel. \"Saturation data offset\" makes it "
                 "stronger or greyer, and \"Brightness data offset\" makes it lighter or darker. Styles for TF|2 do "
                 "not have these.")
        .target("nativerui.part_panel")
        .missing("Click Styles in the parts list on the left. Then open Style 0 on the right.");
    part_step(t, "Styles", "Blending",
                 "\"Blend data offset\" chooses between normal drawing and adding light, which makes a picture glow. "
                 "\"Premultiply data offset\" says whether the picture's colours are already multiplied by its alpha. "
                 "If soft edges have a dark or bright rim, compare this value with a widget that looks right.")
        .target("nativerui.part_panel")
        .missing("Click Styles in the parts list on the left. Then open Style 0 on the right.");
    part_step(t, "Styles", "Text styles",
                 "\"Type\" at the top of a style says what it is for. Type 0 is for text. Only text styles have \"Font "
                 "face data offset\" and \"Text height data offset\". In TF|2 the first of them is \"Font face ID\", "
                 "which is the number of the font itself.")
        .target("nativerui.style.Style 1")
        .focus("nativerui.style.Style 0")
        .action("Open Style 1 and compare it with Style 0.")
        .missing("Click Styles in the parts list on the left. The rows are on the right.")
        .on_click()
        .press("nativerui.style.Style 1");
    practice_step(t, "See the result",
                     "Each job says which style it uses, so 1 change here can show in several places. \"Render draft\" "
                     "redraws the preview with your change.")
        .target("nativerui.render_draft")
        .focus("nativerui.part.Render jobs")
        .focus("nativerui.preview")
        .missing("Render draft is in the box below the parts list on the left.");
}

RSR_TUTORIAL("nativerui.jobs", "nativerui", "Render jobs",
             "Read the drawing steps of a widget and learn what each value does.")
{
    t.examples("nativerui");
    t.unsaved("nativerui.unsaved");
    fresh_step(t, "What a job is",
                  "A widget is drawn in steps, and each step is a job. A job can draw text, a picture or another "
                  "widget inside this one. The table lists the jobs in order, and later jobs are drawn on top.")
        .target("nativerui.part.Render jobs")
        .focus("nativerui.part_panel")
        .action("Click Render jobs.")
        .missing("The parts list is on the left side of the page.")
        .on_click()
        .press("nativerui.part.Render jobs");
    part_step(t, "Render jobs", "Read the table",
                 "\"Index\" is the job's place in the order, starting at 0. \"Family\" says what the job draws, and "
                 "\"Type code\" is the same as a number. \"Byte offset\" and \"Bytes\" say where the job is stored and "
                 "how long it is.")
        .target("nativerui.part_panel")
        .missing("Click Render jobs in the parts list on the left. The table is on the right.");
    part_step(t, "Render jobs", "Open a text job",
                 "Open \"Job 0\", which draws text. Its values work like those in \"Styles\": a name that ends in "
                 "\"data offset\" is an address and not the value itself.")
        .target("nativerui.job.0")
        .focus("nativerui.part_panel")
        .action("Click Job 0.")
        .missing("Click Render jobs in the parts list on the left and scroll below the table.")
        .on_click()
        .press("nativerui.job.0");
    part_step(t, "Render jobs", "Where a job is drawn",
                 "\"Transform frame\" is the number of the box the job is drawn in. These boxes are worked out in "
                 "\"Transforms\". \"Clip frame\" is a second box, and anything outside it is cut off.")
        .target("nativerui.job.0")
        .focus("nativerui.part_panel")
        .missing("Click Render jobs in the parts list on the left and scroll below the table. Then open Job 0.")
        .open("nativerui.open_row", "job 0");
    part_step(t, "Render jobs", "The text values",
                 "\"Text data offset\" points to the words. \"Fit width data offset\" points to the width that long "
                 "text shrinks to fit, and \"Fit height data offset\" to how much its height shrinks too. \"Wrap width "
                 "data offset\" sets where a new line starts. \"Alignment data offset\" and \"Line gap data offset\" "
                 "place the lines.")
        .target("nativerui.job.0")
        .focus("nativerui.part_panel")
        .missing("Click Render jobs in the parts list on the left and scroll below the table. Then open Job 0.")
        .open("nativerui.open_row", "job 0");
    part_step(t, "Render jobs", "Styles of a text job",
                 "\"Styles 1 and 2\" and \"Styles 3 and 4\" hold the numbers of up to 4 styles, 2 in each box. Text "
                 "can switch between them, for example to show a name in another colour.")
        .target("nativerui.job.0")
        .focus("nativerui.part_panel")
        .focus("nativerui.part.Styles")
        .missing("Click Render jobs in the parts list on the left and scroll below the table. Then open Job 0.")
        .open("nativerui.open_row", "job 0");
    part_step(t, "Render jobs", "Open a picture job",
                 "\"Job 1\" draws a picture. \"Image data offset\" points to the picture and \"Mask data offset\" to a "
                 "mask. A mask is a picture that hides parts of another one.")
        .target("nativerui.job.1")
        .focus("nativerui.part_panel")
        .action("Click Job 1.")
        .missing("Click Render jobs in the parts list on the left and scroll below the table.")
        .on_click()
        .press("nativerui.job.1");
    part_step(t, "Render jobs", "Which part is shown",
                 "\"Left data offset\", \"Top data offset\", \"Right data offset\" and \"Bottom data offset\" point to "
                 "the edges of the drawn area. A health bar often moves only the right edge. The 4 boxes that start "
                 "with \"Image\", such as \"Image left data offset\", choose which part of the picture is used.")
        .target("nativerui.job.1")
        .focus("nativerui.part_panel")
        .missing("Click Render jobs in the parts list on the left and scroll below the table. Then open Job 1.")
        .open("nativerui.open_row", "job 1");
    part_step(t, "Render jobs", "Move, rotate and scale",
                 "\"Rotation data offset\" turns the picture around its pivot, the point that stays still. \"Pivot x "
                 "data offset\" and \"Pivot y data offset\" place that point. \"Move x data offset\" shifts the "
                 "picture sideways and \"Scale x data offset\" stretches it. Both have a box for y as well.")
        .target("nativerui.job.1")
        .focus("nativerui.part_panel")
        .missing("Click Render jobs in the parts list on the left and scroll below the table. Then open Job 1.")
        .open("nativerui.open_row", "job 1");
    part_step(t, "Render jobs", "Style, flags and mask space",
                 "\"Style\" is the number of a style in \"Styles\". \"Flags\" holds several yes or no switches in 1 "
                 "number. \"Mask space data offset\" says how the mask is laid over the picture. Leave the last 2 as "
                 "they are unless you copy them from a widget that works.")
        .target("nativerui.job.1")
        .focus("nativerui.part_panel")
        .missing("Click Render jobs in the parts list on the left and scroll below the table. Then open Job 1.")
        .open("nativerui.open_row", "job 1");
    part_step(t, "Render jobs", "Jobs that show a camera or movie",
                 "Some jobs show a picture the game makes while it runs, such as a camera view or a movie. The game "
                 "draws it into a numbered slot. \"Native render-target slot\" picks the slot the widget starts with. "
                 "\"Engine or callback default\" leaves the choice to the game.")
        .target("nativerui.job.target_slot")
        .focus("nativerui.job.2")
        .action("Choose 3 in Native render-target slot.")
        .missing("Click Render jobs in the parts list on the left and scroll below the table. Then open Job 2.")
        .on_state("nativerui.slot_changed")
        .request("nativerui.open_row", "job 2")
        .wait_state("nativerui.idle")
        .request("nativerui.slot_example");
    part_step(t, "Render jobs", "Undo the slot",
                 "\"Restore target default\" appears after you change the slot. It returns to the slot the widget came "
                 "with. Some jobs say \"Set by the game\" here, which means they have no slot you can choose.")
        .target("nativerui.job.target_restore")
        .focus("nativerui.job.target_slot")
        .action("Click Restore target default.")
        .missing("Open Job 2 and choose a slot first. The button is below it.")
        .on_click()
        .request("nativerui.open_row", "job 2")
        .press("nativerui.job.target_restore");
    part_step(t, "Render jobs", "Jobs for nested widgets",
                 "A job can also show a whole widget inside this one. Its \"Nested widget data offset\" points to the "
                 "inner widget. The practice project has no such job.")
        .target("nativerui.part_panel")
        .missing("Click Render jobs in the parts list on the left. The table is on the right.");
    part_step(t, "Render jobs", "Look at 1 job",
              "With a widget from a game, an open job has the \"Preview job\" button, which draws only that job. The "
              "list in the preview options does the same, and \"All jobs\" shows everything again. The practice "
              "project has no real pictures, so the button may be missing here.")
        .target("nativerui.job_preview")
        .focus("nativerui.options")
        .focus("nativerui.preview")
        .missing("The button is inside an open job when the preview can draw that job.");
}

RSR_TUTORIAL("nativerui.transforms", "nativerui", "Transforms",
             "Change the list of rules that position and size the parts of a widget.")
{
    t.examples("nativerui");
    t.unsaved("nativerui.unsaved");
    fresh_step(t, "What a transform is",
                  "A transform is a rule that makes a box. It starts from another box and moves, resizes or turns it. "
                  "Jobs are then drawn in these boxes. The rules run from top to bottom, and each rule can use the "
                  "boxes made before it.")
        .target("nativerui.part.Transforms")
        .focus("nativerui.part_panel")
        .action("Click Transforms.")
        .missing("The parts list is on the left side of the page.")
        .on_click()
        .press("nativerui.part.Transforms");
    part_step(t, "Transforms", "The original rules",
                 "With a widget from a game, this part first lists the widget's own rules by name and byte. Open a "
                 "rule to change its numbers. \"No operands for this opcode.\" means the rule has no numbers. The "
                 "practice project has no rules yet, so it says \"Decompile the package first\".")
        .target("nativerui.part_panel")
        .missing("Click Transforms in the parts list on the left. The rules are on the right.");
    part_step(t, "Transforms", "Edit the list itself",
                 "To add, remove or reorder rules, press \"Edit transform program structure\". The tool makes a copy "
                 "of the list for you to work on. Numbers you changed before are kept in the copy.")
        .target("nativerui.transform.edit")
        .focus("nativerui.part_panel")
        .action("Click Edit transform program structure.")
        .missing("Click Transforms in the parts list on the left. The button is on the right.")
        .on_state("nativerui.transform_editing")
        .press("nativerui.transform.edit");
    part_step(t, "Transforms", "Choose a rule",
                 "An opcode is the kind of rule. \"New opcode\" lists them all. For example, \"Resize\" changes "
                 "the size of a box, \"Rotate\" turns it and \"Fit width\" fits it to a width. \"Reset\" starts "
                 "again from the whole canvas and needs no numbers.")
        .target("nativerui.transform.opcode")
        .focus("nativerui.transform.add")
        .action("Open New opcode and look at the names, then press Next.")
        .missing("Click Transforms in the parts list on the left. Press Edit transform program structure on the "
                 "right first.");
    part_step(t, "Transforms", "Add the rule",
                 "\"Add group\" puts the chosen rule at the end of the list. A group is 1 kind of rule with 1 or more "
                 "sets of numbers, which all start at 0. Do it for me makes a list with 2 groups.")
        .target("nativerui.transform.add")
        .focus("nativerui.part_panel")
        .action("Click Add group.")
        .missing("Click Transforms in the parts list on the left. Press Edit transform program structure on the "
                 "right first.")
        .on_state("nativerui.transform_has_group")
        .wait_state("nativerui.idle")
        .request("nativerui.transform_example");
    group_step(t, "Open a group",
                  "Each group is a row with the name of its rule. Open a group to see its numbers and buttons.")
        .target("nativerui.transform.group.1")
        .focus("nativerui.part_panel")
        .action("Click the second group.")
        .missing("Click Transforms in the parts list on the left. The groups are below Add group on the right.")
        .on_click()
        .press("nativerui.transform.group.1");
    group_step(t, "The operands",
                  "Operands are the numbers a rule works with, such as the box it starts from. \"Operands 1\" is "
                  "the first set and makes the first box. What each number means depends on the rule, so compare "
                  "it with the same rule in a widget that works.")
        .open("nativerui.open_row", "group 1")
        .target("nativerui.transform.operands")
        .focus("nativerui.transform.group.1")
        .action("Click Operands 1.")
        .missing("Open the second group on the right. Operands 1 is inside.")
        .on_click()
        .press("nativerui.transform.operands");
    group_step(t, "Make another box",
                  "\"Add operands\" adds another set of numbers, so the same rule makes 1 more box. \"Reset\" does not "
                  "have this button, because that rule has no numbers.")
        .open("nativerui.open_row", "group 1")
        .target("nativerui.transform.operand_add")
        .focus("nativerui.transform.operands")
        .action("Click Add operands.")
        .missing("Open the second group on the right. The button is at its end.")
        .on_state("nativerui.transform_2_rows")
        .press("nativerui.transform.operand_add");
    group_step(t, "Remove a set",
                  "Open a set of numbers to find \"Remove operands\". A group keeps at least 1 set, so the button is "
                  "shown only when there are 2 or more. Jobs refer to boxes by number, so check \"Transform frame\" in "
                  "your jobs after you remove one.")
        .open("nativerui.open_row", "group 1\noperands")
        .target("nativerui.transform.operand_remove")
        .focus("nativerui.transform.group.1")
        .action("Click Remove operands.")
        .missing("Open the second group and then Operands 1. The button is inside when there are 2 sets.")
        .on_click()
        .press("nativerui.transform.operand_remove");
    group_step(t, "Change the order",
                  "\"Move up\" makes a rule run earlier and \"Move down\" makes it run later. The first group has "
                  "no \"Move up\" and the last has no \"Move down\". Order matters, because a rule can only use "
                  "boxes that already exist.")
        .open("nativerui.open_row", "group 1")
        .target("nativerui.transform.move_up")
        .focus("nativerui.part_panel")
        .action("Click Move up in the second group.")
        .missing("Open the second group on the right. The button is inside.")
        .on_click()
        .press("nativerui.transform.move_up");
    group_step(t, "Remove a group",
                  "\"Remove group\" deletes the whole rule with all its numbers. The list keeps at least 1 group.")
        .open("nativerui.open_row", "group 1")
        .target("nativerui.transform.group_remove")
        .focus("nativerui.part_panel")
        .action("Click Remove group.")
        .missing("Open the second group on the right. The button is inside.")
        .on_click()
        .press("nativerui.transform.group_remove");
    part_step(t, "Transforms", "Go back to the original",
                 "\"Restore stock program\" discards your copy and shows the rules the widget came with. It does not "
                 "ask first, so save the project before you use it on real work.")
        .target("nativerui.transform.restore")
        .focus("nativerui.part_panel")
        .action("Click Restore stock program.")
        .missing("Click Transforms in the parts list on the left. The button is shown while you edit the list.")
        .on_state("nativerui.transform_stock")
        .press("nativerui.transform.restore");
}

RSR_TUTORIAL("nativerui.curves", "nativerui", "Mappings and curves",
             "Turn 1 number into another with a curve, and shape it key by key.")
{
    t.examples("nativerui");
    t.unsaved("nativerui.unsaved");
    fresh_step(t, "What a mapping is",
                  "A mapping is a curve that turns 1 number into another. For example, time goes in and a size comes "
                  "out. Widgets use mappings for smooth movements and colour changes.")
        .target("nativerui.part.Mappings")
        .focus("nativerui.part_panel")
        .action("Click Mappings.")
        .missing("The parts list is on the left side of the page.")
        .on_click()
        .press("nativerui.part.Mappings");
    part_step(t, "Mappings", "The table",
                 "The table lists the curves of the widget. \"Byte offset\" says where a curve is stored and \"Data "
                 "count\" how much data it has. \"Word A\", \"Word B\", \"Target page\" and \"Target offset\" are the "
                 "raw numbers the game reads. You edit the curves themselves below the table.")
        .target("nativerui.part_panel")
        .missing("Click Mappings in the parts list on the left. The table is on the right.");
    part_step(t, "Mappings", "Open a curve",
                 "This curve came with the widget. Its name says what type it is and where it is stored. \"Linear\" "
                 "means straight lines between the points.")
        .target("nativerui.mapping.stock.0")
        .focus("nativerui.part_panel")
        .action("Click Linear curve byte 0.")
        .missing("Click Mappings in the parts list on the left. The curve is below the table on the right.")
        .on_click()
        .press("nativerui.mapping.stock.0");
    part_step(t, "Mappings", "Read the graph",
                 "The input runs from left to right and the result from bottom to top. The line below the graph shows "
                 "the lowest and highest result. \"Channel 1\" is the first number the curve gives.")
        .open("nativerui.open_row", "stock curve")
        .target("nativerui.part_panel")
        .focus("nativerui.mapping.stock.0")
        .missing("Click Mappings in the parts list on the left. Then open the curve on the right.");
    part_step(t, "Mappings", "Change a key",
                 "A key is 1 point of the curve. \"Time\" is the number that goes in and \"Value 1\" is the number "
                 "that comes out. Open \"Key 1\" and change its value. The graph changes at once.")
        .open("nativerui.open_row", "stock curve\nstock key")
        .target("nativerui.curve.key")
        .focus("nativerui.mapping.stock.0")
        .action("Open Key 1 and type 0.5 in Value 1.")
        .missing("Click Mappings in the parts list on the left. Then open the curve and Key 1 on the right.")
        .on_state("nativerui.stock_curve_changed")
        .wait_state("nativerui.idle")
        .request("nativerui.curve_example");
    part_step(t, "Mappings", "Keep the times in order",
                 "Each key needs a higher \"Time\" than the key before it. If 2 keys are in the wrong order, the graph "
                 "is replaced by \"Curve times must be finite and strictly ordered.\" Correct the time to bring the "
                 "graph back.")
        .open("nativerui.open_row", "stock curve")
        .target("nativerui.part_panel")
        .missing("Click Mappings in the parts list on the left. Then open the curve on the right.");
    part_step(t, "Mappings", "Add your own curve",
                 "\"Add linear curve\" adds a new curve with 2 keys, from 0 to 1. It gets the next free number.")
        .target("nativerui.mapping.linear")
        .focus("nativerui.part_panel")
        .action("Click Add linear curve.")
        .missing("Click Mappings in the parts list on the left. The button is on the right.")
        .on_state("nativerui.has_curve")
        .press("nativerui.mapping.linear");
    curve_step(t, "Add a key",
                  "\"Append key\" adds a point at the end. It copies the last key and places it 1 later. More points "
                  "let the curve change direction more often.")
        .target("nativerui.curve.append")
        .focus("nativerui.part_panel")
        .action("Click Append key.")
        .missing("Click your new curve on the right to open it.")
        .on_state("nativerui.curve_has_key")
        .request("nativerui.open_row", "new curve")
        .press("nativerui.curve.append");
    t.step("Remove a key",
           "\"Remove key\" is inside an open key. A curve needs at least 2 keys, so the button is shown only when it "
           "has 3 or more.")
        .need("nativerui.has_curve", "This step uses a curve you added.")
        .open("nativerui.open_row", "new curve\nnew key")
        .target("nativerui.curve.remove_key")
        .focus("nativerui.curve.key")
        .action("Open Key 1 and click Remove key.")
        .missing("Open your new curve and a key on the right. Add a third key first.")
        .on_click()
        .wait_state("nativerui.idle")
        .request("nativerui.key_example")
        .wait_state("nativerui.curve_has_key")
        .press("nativerui.curve.remove_key");
    curve_step(t, "More than 1 result",
                  "\"Channels\" is how many numbers the curve gives at once. A colour needs 3 or 4 of them. Each key "
                  "then has a value for every channel. The graph always shows the first channel.")
        .target("nativerui.curve.channels")
        .focus("nativerui.part_panel")
        .action("Type 3 in Channels.")
        .missing("Click your new curve on the right to open it.")
        .on_state("nativerui.curve_3_channels")
        .wait_state("nativerui.idle")
        .request("nativerui.channels_example");
    part_step(t, "Mappings", "Add a smooth curve",
                 "\"Add Hermite curve\" adds a curve that bends smoothly through its keys. Use it when a movement "
                 "should start and stop gently.")
        .target("nativerui.mapping.hermite")
        .focus("nativerui.part_panel")
        .action("Click Add Hermite curve.")
        .missing("Click Mappings in the parts list on the left. The button is on the right.")
        .on_state("nativerui.has_hermite")
        .press("nativerui.mapping.hermite");
    t.step("Tangents",
           "In a smooth curve, each key also has \"Tangent 1\", which sets how steep the curve is at that key. 0 is "
           "flat, a number above 0 rises and a number below 0 falls.")
        .need("nativerui.has_hermite", "This step uses a smooth curve you added.")
        .open("nativerui.open_row", "new Hermite\nhermite key")
        .target("nativerui.curve.key")
        .focus("nativerui.part_panel")
        .action("Open Key 1 and type 2 in Tangent 1.")
        .missing("Open your Hermite curve and Key 1 on the right.")
        .on_state("nativerui.tangent_changed")
        .wait_state("nativerui.idle")
        .request("nativerui.tangent_example");
    curve_step(t, "Remove a curve",
                  "\"Remove curve\" deletes a curve you added. Curves that came with the widget cannot be deleted, "
                  "because other parts of the file point to them.")
        .target("nativerui.curve.remove")
        .action("Click Remove curve.")
        .missing("Click your new curve on the right to open it.")
        .on_click();
}

RSR_TUTORIAL("nativerui.data", "nativerui", "Relocations and raw data",
             "Look at the bytes of a widget and compare 2 widgets.")
{
    t.examples("nativerui");
    t.unsaved("nativerui.unsaved");
    fresh_step(t, "What a relocation is",
                  "A game file is divided into blocks called pages. A relocation is a link that says \"the data for "
                  "this place is over there\". You cannot edit relocations here. The tool writes them again when it "
                  "builds the widget.")
        .target("nativerui.part.Relocations")
        .focus("nativerui.part_panel")
        .action("Click Relocations.")
        .missing("The parts list is on the left side of the page.")
        .on_click()
        .press("nativerui.part.Relocations");
    part_step(t, "Relocations", "Read a link",
                 "\"Source page\" and \"Source offset\" say where the link is stored. \"Target page\" and \"Target "
                 "offset\" say where it points. \"No records in this project.\" means the widget has no links.")
        .target("nativerui.part_panel")
        .missing("Click Relocations in the parts list on the left. The table is on the right.");
    part_step(t, "Raw sections", "Open a data block",
                 "\"Raw sections\" lists the data blocks of the widget with their sizes. All files are made of bytes, "
                 "and each byte is a number from 0 to 255. Click a block to see its bytes.")
        .target("nativerui.raw.practice")
        .focus("nativerui.part_panel")
        .action("Click the block named practice.")
        .missing("Click Raw sections in the parts list on the left. The blocks are on the right.")
        .on_click()
        .press("nativerui.raw.practice");
    part_step(t, "Raw sections", "Read the bytes",
                 "Each pair of characters is 1 byte, written with the digits 0 to 9 and the letters A to F. A line "
                 "holds 16 bytes, and counting starts at 0, so the second line begins with byte 16. Large blocks end "
                 "with \"Showing the first 4096 bytes.\"")
        .target("nativerui.part_panel")
        .missing("Click Raw sections in the parts list on the left. Click a block on the right.");
    part_step(t, "Raw sections", "What raw data is useful for",
                 "This part is read-only, so you cannot break anything. If 2 versions of a widget behave differently, "
                 "open the same block in both and look for bytes that changed. An offset from \"Styles\" or \"Render "
                 "jobs\" tells you which byte to look at.")
        .target("nativerui.part_panel")
        .focus("nativerui.part.Styles")
        .focus("nativerui.part.Render jobs")
        .missing("Click Raw sections in the parts list on the left. The blocks are on the right.");
}

RSR_TUTORIAL("nativerui.preview", "nativerui", "Fill in the preview",
             "Replace what the game would supply, so you can see the widget. Most options need a widget from a "
             "game.")
{
    t.examples("nativerui");
    t.unsaved("nativerui.unsaved");
    practice_step(t, "What the box tells you",
                     "This box counts what the widget draws: pictures, masks, text and nested widgets. \"Some jobs "
                     "need game inputs\" means the game would normally supply something here. The next steps show how "
                     "to fill it in. The practice project shows only a few of these options.")
        .target("nativerui.options")
        .focus("nativerui.preview")
        .missing("The preview options are below the parts list on the left.");
    practice_step(t, "Missing parts",
                  "When the preview cannot find something, the message \"Missing dependencies or runtime inputs\" "
                  "names it. A dependency is a file the widget needs, such as a picture or a font.")
        .target("nativerui.options")
        .focus("nativerui.preview")
        .missing("The preview options are below the parts list on the left.");
    practice_step(t, "Add missing files",
                  "Pictures are often stored in another package. With a widget from a game, \"Add resource package\" "
                  "lets you choose that package, and the preview can then use the files inside. This needs game files "
                  "of your own.")
        .target("nativerui.options")
        .missing("The preview options are below the parts list on the left.");
    practice_step(t, "Sample values",
                  "The game normally supplies the numbers and the text. \"Use sample numbers\" and \"Fill missing text "
                  "with samples\" add stand-ins so you can see the layout. You can change them under \"Sample "
                  "numbers\" and \"Preview text\". These options appear when the widget has such values.")
        .target("nativerui.options")
        .focus("nativerui.preview")
        .missing("The preview options are below the parts list on the left.");
    practice_step(t, "Counters that belong together",
                     "Some widgets show the same number in more than 1 place, such as the ammo left and its bar. "
                     "\"Share counter samples across widgets\" uses the same test number for all of them. \"Reset "
                     "sample numbers\" returns to the numbers the tool chose.")
        .target("nativerui.options")
        .focus("nativerui.preview")
        .missing("The preview options are below the parts list on the left.");
    practice_step(t, "Your own words",
                     "\"Preview text\" has a box for each text job that has no words yet. Type a long name and a short "
                     "name to check that both fit. These words are only for the preview.")
        .target("nativerui.options")
        .focus("nativerui.preview")
        .missing("The preview options are below the parts list on the left.");
    practice_step(t, "Values for callbacks",
                     "A callback is code in the game that works out a value for the widget. The preview cannot run it, "
                     "so \"Callback inputs\" lets you type the values that code would use. In a text box, press Enter "
                     "to apply.")
        .target("nativerui.options")
        .focus("nativerui.preview")
        .missing("The preview options are below the parts list on the left.");
    practice_step(t, "Jobs that cannot be placed",
                     "If the position of a job depends on the game, the job is left out. \"Show unresolved job "
                     "bounds\" draws an outline for such a job, so you know that it exists.")
        .target("nativerui.options")
        .focus("nativerui.preview")
        .missing("The preview options are below the parts list on the left.");
    practice_step(t, "Pick 1 job",
                     "The list named \"All jobs\" selects a single job. The preview then shows only that job, and more "
                     "options for it appear below. \"Missing input\" names what the job still needs.")
        .target("nativerui.options")
        .focus("nativerui.preview")
        .missing("The preview options are below the parts list on the left.");
    practice_step(t, "Your own files for 1 job",
                  "When you select 1 job in the list, more options can appear. Depending on the job, you can use a "
                  "local image, use a local mask or attach a nested control. A mask is a picture that hides parts of "
                  "another picture. A nested control is another widget shown inside this one.")
        .target("nativerui.options")
        .missing("The preview options are below the parts list on the left.");
    practice_step(t, "Name the picture yourself",
                     "Jobs that show a camera, a movie or a scene have a box for an \"RPAK texture path or GUID\". "
                     "Type the name or GUID of a picture from a loaded package. Then press \"Bind scene texture\" or "
                     "\"Bind target texture\", whichever is shown.")
        .target("nativerui.options")
        .focus("nativerui.preview")
        .missing("The preview options are below the parts list on the left.");
    practice_step(t, "Fill a camera slot",
                     "For a job with a render-target slot, \"Assign slot image...\" puts a picture file in the slot. "
                     "\"Assign captured scene\" uses the scene from a capture you opened. A screenshot is enough when "
                     "you only need to judge the layout.")
        .target("nativerui.options")
        .focus("nativerui.preview")
        .missing("The preview options are below the parts list on the left.");
    practice_step(t, "Read a slot from the game",
                     "\"Capture live slot\" copies what is in the slot from a running game. A slot can hold several "
                     "pictures, and \"Plane\" picks one. The game must be running and showing a widget of yours.")
        .target("nativerui.options")
        .focus("nativerui.preview")
        .missing("The preview options are below the parts list on the left.");
    practice_step(t, "Preview appearance",
                  "\"Fit visible jobs\" fits the view to what the widget draws. \"Additive image preview\" adds the "
                  "picture's light to the background, as glowing surfaces do. \"Without colour\" shows the widget in "
                  "grey. These options change only the preview, not the widget.")
        .target("nativerui.options")
        .focus("nativerui.preview")
        .missing("The preview options are below the parts list on the left.");
    practice_step(t, "Values from a running game",
                  "\"Capture running game\" reads the widget's values from a game that is already running. \"Open "
                  "captured state\" loads values from a saved capture. \"Clear capture\" returns to the normal "
                  "preview. Use these with a widget from your own game.")
        .target("nativerui.options")
        .missing("The preview options are below the parts list on the left.");
}

RSR_TUTORIAL("nativerui.build", "nativerui", "Build files for the game",
             "What each entry of the Build menu makes and how to test the result.")
{
    t.examples("nativerui");
    t.unsaved("nativerui.unsaved");
    practice_step(t, "The Build menu",
                  "\"Build\" turns the open project into files. In this mode it has 4 entries. Each one opens a "
                  "window where you choose the output. Nothing is written until you press \"Run operation\".")
        .target("reinterface.build")
        .focus("nativerui.build.bundle")
        .focus("nativerui.build.recompile")
        .focus("nativerui.build.placement")
        .focus("nativerui.build.callback")
        .action("Click Build.")
        .missing("Build is in the bar at the top of the page.")
        .on_state("reinterface.build_menu_open")
        .request("reinterface.open_build_menu");
    practice_step(t, "Bundle or recompile",
                  "\"UI RPAK bundle...\" makes a folder with the widget's package and the extra files it needs. Use it "
                  "for widgets with image layers. \"Recompile RPAK...\" makes only the package from the project, and "
                  "works only without image layers.")
        .open("reinterface.open_build_menu")
        .target("nativerui.build.bundle")
        .focus("nativerui.build.recompile")
        .missing("Click Build at the top of the page. The entries are in the menu.");
    practice_step(t, "Fill in a bundle",
                  "\"Path *\" is your project. \"Output location *\" is where the new files go. Do it for me opens "
                  "the window with an output folder made for the tutorial. A box without a * can stay empty.")
        .target("nativerui.operation.field.output")
        .focus("nativerui.operation.field.path")
        .focus("nativerui.operation_window")
        .action("Click Do it for me, or open Build and choose UI RPAK bundle...")
        .missing("Open Build and choose UI RPAK bundle... to see this window.")
        .on_state("nativerui.operation_open")
        .wait_state("nativerui.idle")
        .request("nativerui.operation", "bundle");
    practice_step(t, "Read the whole window",
                     "The window is named \"Native RUI operation\". It lists every setting of the job, so scroll down "
                     "to see them all. If your project has image layers, a line tells you how many pictures go into "
                     "the bundle.")
        .open("nativerui.operation", "bundle")
        .target("nativerui.operation_window")
        .focus("nativerui.operation.run")
        .missing("Open Build and choose UI RPAK bundle... to see this window.");
    practice_step(t, "Run the build",
                  "\"Run operation\" starts the build once the boxes are filled in correctly. The practice project is "
                  "not a complete game widget, so leave this window with \"Cancel\". Use a widget of your own for a "
                  "real build.")
        .open("nativerui.operation", "bundle")
        .target("nativerui.operation.cancel")
        .focus("nativerui.operation.run")
        .focus("nativerui.operation_window")
        .action("Click Cancel.")
        .missing("Open Build and choose UI RPAK bundle... to see this window.")
        .on_click()
        .press("nativerui.operation.cancel");
    practice_step(t, "The callback template",
                  "Some widgets need extra code called a callback. \"Callback template\" writes a starting code file "
                  "for people who can write C++. Otherwise you can ignore it.")
        .open("reinterface.open_build_menu")
        .target("nativerui.build.callback")
        .missing("Click Build at the top of the page. The entry is in the menu.");
    t.step("Test in game",
           "\"Test in game\" is grey until you have built a bundle. It does not start the game. It opens a list of "
           "console commands for the widget you built. The console is the window in the game where you type commands.")
        .target("reinterface.test_in_game")
        .missing("Test in game is in the bar at the top of the page.");
    t.step("Squirrel controls",
           "\"Test in game\" opens a window named \"Squirrel controls\". Click a command's button to copy it, then "
           "paste it into the game console. \"Copy commands\" copies them all. Under \"Argument preview\" you can try "
           "values first, and \"Reset to defaults\" puts the defaults back.")
        .target("nativerui.squirrel")
        .focus("reinterface.test_in_game")
        .missing("The window opens from Test in game after you have built a bundle.");
    t.step("Find the files",
           "\"Open bundle folder\" in the same window opens the folder with everything the build made. Copy the "
           "files from there to your mod.")
        .target("nativerui.squirrel.folder")
        .focus("nativerui.squirrel")
        .missing("The button is in the window that Test in game opens after you have built a bundle.");
    t.step("Check the job bytes",
           "\"Check v39 Job Bytes...\" in the \"Tools\" menu inspects the bytes of render jobs, the drawing steps of a "
           "widget. It only reads, so nothing on your disk changes. It runs only when you click it yourself.")
        .open("reinterface.open_tools_menu")
        .target("reinterface.tools.Check v39 Job Bytes...")
        .focus("reinterface.tools")
        .missing("Click Tools at the top left. The entry is in the menu.");
    t.step("Many widgets at once",
           "The \"Tools\" menu can also work on whole sets. \"Decompile All...\" takes the widgets out of a package "
           "and \"Recompile All...\" builds many projects. \"Validate RPAK...\" only checks a package and writes no "
           "output. Apex Season 3 uses RUI version 39, and TF|2 uses 30.")
        .target("reinterface.tools")
        .focus("reinterface.tools_menu")
        .action("Click Tools to see the entries.")
        .missing("Tools is at the top left of the page, beside File.")
        .on_state("reinterface.tools_menu_open")
        .request("reinterface.open_tools_menu");
}

RSR_TUTORIAL("nativerui.live", "nativerui", "Play a widget in Live",
             "Look at the stage, play the widget and show several together. Needs a widget from a game.")
{
    t.examples("nativerui");
    t.unsaved("nativerui.unsaved");
    t.step("The stage",
           "\"Live\" plays the widget on a stage, which stands in for the game screen. The widget you have open is "
           "placed on it for you. It needs a widget from a game, because the practice project has nothing to play.")
        .target("kit.segment.native-view.Live")
        .focus("nativerui.live.canvas")
        .action("Click Live.")
        .missing("Open ReInterface, then click the Game RUI tab at the top. Edit and Live are beside it.")
        .on_state("nativerui.live_open")
        .set_int("kit.segmented.native-view", 1);
    live_step(t, "3 ways to view it",
              "\"Screen\" shows the finished picture. \"Layers\" pulls the drawing steps apart so you can see what "
              "is in front. \"World\" shows the widget on its surface in the game world. In \"Layers\" and "
              "\"World\", drag to turn the view.")
        .target("kit.segment.stage-view.Layers")
        .focus("kit.segment.stage-view.Screen")
        .focus("kit.segment.stage-view.World")
        .focus("nativerui.live.canvas")
        .action("Click Layers.")
        .missing("Click Live at the top. The 3 buttons are on the left.")
        .on_state("nativerui.live_turned")
        .set_int("kit.segmented.stage-view", 1);
    live_step(t, "Zoom and move",
              "Turn the mouse wheel to zoom. Hold the middle mouse button and drag to move the view. \"Fit RUI\" fills "
              "the view with the widget and \"Whole stage\" shows the full stage. In \"Layers\" and \"World\", "
              "\"Front\" returns to a straight view.")
        .target("nativerui.live.frame.Fit RUI")
        .focus("nativerui.live.frame.Whole stage")
        .focus("nativerui.live.frame.Front")
        .focus("nativerui.live.canvas")
        .action("Zoom with the wheel, then click Fit RUI.")
        .missing("Click Live at the top. Fit RUI is on the left.")
        .on_click()
        .press("nativerui.live.frame.Fit RUI");
    live_step(t, "See real pixels",
                 "\"100%\" shows the stage so that 1 pixel of the game is 1 pixel of your screen. Use it to judge "
                 "sharp edges and small text.")
        .target("nativerui.live.frame.100%")
        .focus("nativerui.live.canvas")
        .action("Click 100%.")
        .missing("Click Live at the top. 100% is on the left.")
        .on_click()
        .press("nativerui.live.frame.100%");
    live_step(t, "Spread the layers",
                 "In \"Layers\", \"RUI gap\" sets the space between widgets and \"Layer gap\" sets the space between "
                 "the drawing steps of 1 widget. A larger gap makes it easier to see what covers what.")
        .target("nativerui.live.layer_gap")
        .focus("nativerui.live.rui_gap")
        .focus("nativerui.live.canvas")
        .action("Drag Layer gap to the right, then press Next.")
        .missing("Click Layers on the left first. The 2 boxes are below it.")
        .set_int("kit.segmented.stage-view", 1);
    live_step(t, "Play and scrub",
              "The play button and the Space key start and stop the widget. Drag along the ruler to go to any moment. The "
              "boxes beside the play button set the speed, the frame rate and the length of the timeline.")
        .target("nativerui.live.timeline")
        .focus("nativerui.live.canvas")
        .focus("nativerui.live.stage")
        .action("Click the play button.")
        .missing("Click Live at the top. The timeline is under the stage.")
        .on_state("nativerui.live_playing")
        .request("nativerui.live_play");
    live_step(t, "Several widgets together",
              "\"Keep on stage\" keeps this widget here when you open another one, so you can see both. \"Add open "
              "RUI\" adds another copy. Each widget in the list has buttons to hide it or take it off the stage.")
        .target("nativerui.live.keep")
        .focus("nativerui.live.add")
        .focus("nativerui.live.stage")
        .missing("Click Live at the top. The list is on the left.");
    live_step(t, "Add a copy",
                 "After you press \"Keep on stage\", the button becomes \"Add open RUI\". It puts another copy of the "
                 "open widget on the stage, including your unsaved changes. Use it to see the same widget with 2 sets "
                 "of values.")
        .target("nativerui.live.add")
        .focus("nativerui.live.stage")
        .missing("Click Live at the top. Press Keep on stage first.");
    live_step(t, "The list of widgets",
                 "Click a name to choose the widget you work on. The tabs on the right then show its values. The "
                 "eye hides or shows it, and the x takes it off the stage. Your project stays open.")
        .target("nativerui.live.stage")
        .focus("nativerui.live.side")
        .missing("Click Live at the top. The list is on the left.");
    live_step(t, "Messages under a name",
                 "\"Simulating\" means the tool is still working out the frames, so wait a moment. \"The RUI hides "
                 "itself at this time.\" is not an error: the widget is meant to be invisible at that moment. Other "
                 "lines say what the game would supply, and you can add that in \"Edit\".")
        .target("nativerui.live.stage")
        .focus("nativerui.live.timeline")
        .missing("Click Live at the top. The list is on the left.");
    live_step(t, "When a widget fails",
                 "An error is shown under the name of the widget, with a \"Try again\" button. Fix what the message "
                 "names, such as a missing file, and then press the button.")
        .target("nativerui.live.stage")
        .missing("Click Live at the top. The list is on the left.");
    live_step(t, "Stage size",
              "\"Pixels\" is the size of the stage. \"Use RUI size\" matches it to the widget. \"Game time at 0 s\" "
              "is the game clock at the start of the timeline, which matters for widgets that count time.")
        .target("nativerui.live.pixels")
        .focus("nativerui.live.rui_size")
        .focus("nativerui.live.stage")
        .missing("Click Live at the top. Pixels is on the left.");
    live_step(t, "Place it on the stage",
              "The \"Place\" tab has the same \"Placement\" as \"Edit\". In \"Screen\" you can also drag the widget "
              "on the stage. \"Reset position\" puts it back.")
        .open("nativerui.live_tab", "Place")
        .target("nativerui.live.tab.Place")
        .focus("nativerui.live.side")
        .focus("nativerui.live.canvas")
        .missing("Click Live at the top. The Place tab is on the right.");
    live_step(t, "Exact position and scale",
                 "Under \"On the stage\", \"Position\" moves the widget sideways and up or down. \"Scale\" makes it "
                 "larger or smaller, and 1 is the normal size. These settings apply only to the stage and do not "
                 "change the widget.")
        .open("nativerui.live_tab", "Place")
        .target("nativerui.live.item_position")
        .focus("nativerui.live.item_scale")
        .focus("nativerui.live.canvas")
        .missing("Click Live at the top. Choose Screen on the left and open the Place tab on the right.");
}

RSR_TUTORIAL("nativerui.live_values", "nativerui", "Values, triggers and states in Live",
             "Change what a widget shows and make it react at a chosen moment. Needs a widget from a game.")
{
    t.examples("nativerui");
    t.unsaved("nativerui.unsaved");
    live_step(t, "Change values",
              "Each row in the \"Values\" tab is an argument the game can set. Change one and watch the stage. The "
              "name of a changed value turns orange. Click the name and choose \"Reset to default\" to undo the change.")
        .open("nativerui.live_tab", "Values")
        .target("nativerui.live.tab.Values")
        .focus("nativerui.live.side")
        .focus("nativerui.live.canvas")
        .action("Change a value and watch the stage, then press Next.")
        .missing("Click Live at the top. The Values tab is on the right.");
    live_step(t, "Start with useful values",
                 "A widget often starts empty, because the game has not sent anything. \"Use sample values\" fills the "
                 "numbers you have not changed with the test numbers from \"Edit\". The button is shown when the "
                 "widget has such numbers.")
        .open("nativerui.live_tab", "Values")
        .target("nativerui.live.samples")
        .focus("nativerui.live.side")
        .focus("nativerui.live.canvas")
        .action("Click Use sample values, or press Next.")
        .missing("Click Live at the top and open the Values tab on the right.");
    live_step(t, "Names in another colour",
                 "Without the game, some widgets would stay hidden. The tool then picks values that make them "
                 "show, and a line says \"Names in this color hold preview values.\" Point at a name to see where "
                 "its value came from. After you change one, click its name and choose \"Use the preview value\" "
                 "to get the picked value back.")
        .open("nativerui.live_tab", "Values")
        .target("nativerui.live.side")
        .focus("nativerui.live.canvas")
        .missing("Click Live at the top and open the Values tab on the right.");
    live_step(t, "Time values",
                 "Some values are a moment in game time, such as the start of a countdown. Their \"Now\" button sets "
                 "them to the current moment on the timeline. Drag along the ruler to a moment first, then press it.")
        .open("nativerui.live_tab", "Values")
        .target("nativerui.live.now")
        .focus("nativerui.live.timeline")
        .focus("nativerui.live.side")
        .missing("Click Live at the top and open the Values tab on the right. Only widgets with a time value have "
                 "this button.");
    live_step(t, "Change a value at a moment",
              "The playhead marks the current moment on the timeline. With \"From playhead\", a change takes effect at "
              "that moment and not before it. The tool stores the change as a trigger.")
        .open("nativerui.live_tab", "Values")
        .target("kit.segment.edit-scope.From playhead")
        .focus("nativerui.live.side")
        .action("Click From playhead.")
        .missing("Click Live at the top and open the Values tab on the right.")
        .on_state("nativerui.live_from_playhead")
        .set_int("kit.segmented.edit-scope", 1);
    live_step(t, "Triggers",
              "Every trigger is listed in the \"Values\" tab with a name and a time. \"Go\" jumps to it and \"Remove\" "
              "deletes it.")
        .open("nativerui.live_tab", "Values")
        .target("nativerui.live.side")
        .focus("nativerui.live.timeline")
        .action("Change a value to make a trigger, then press Next.")
        .missing("Click Live at the top. The Values tab is on the right.");
    live_step(t, "Add a trigger from the name",
                 "You can also click the name of a value and choose \"Add trigger at playhead\". The trigger keeps the "
                 "value of that moment. A yes or no value is switched to its opposite, because that is usually what "
                 "you want.")
        .open("nativerui.live_tab", "Values")
        .target("nativerui.live.side")
        .focus("nativerui.live.timeline")
        .action("Click a name and choose Add trigger at playhead.")
        .missing("Click Live at the top and open the Values tab on the right.");
    live_step(t, "Change a trigger",
                 "The first box of a trigger is its name, and you can type a better one. Point at it to see the "
                 "values it sets. The second box is its time. Drag it to make the change happen earlier or later.")
        .open("nativerui.live_tab", "Values")
        .target("nativerui.live.trigger_time")
        .focus("nativerui.live.trigger_label")
        .focus("nativerui.live.timeline")
        .missing("Click Live at the top and open the Values tab on the right. Add a trigger first.");
    live_step(t, "States",
              "A state is a named set of values, such as \"low health\". Type a name and press \"Save state\" to keep "
              "the current values. Click the state's name later to use it, or right-click it to delete it.")
        .open("nativerui.live_tab", "Values")
        .target("nativerui.live.state_name")
        .focus("nativerui.live.save_state")
        .action("Type low health as the name, then click Save state.")
        .missing("Click Live at the top and open the Values tab. The box is near the bottom.")
        .on_state("nativerui.live_has_state")
        .type("nativerui.live.state_name", "low health");
    live_step(t, "Use a state",
                 "Click the name of a state to use its values. With \"Whole timeline\" they apply from the start. With "
                 "\"From playhead\" the tool makes a trigger with the name of the state, so the widget switches at "
                 "that moment.")
        .open("nativerui.live_tab", "Values")
        .target("nativerui.live.state")
        .focus("kit.segment.edit-scope.From playhead")
        .focus("nativerui.live.canvas")
        .missing("Click Live at the top and open the Values tab on the right. Save a state first.");
    live_step(t, "Delete a state",
                 "Right-click a state and choose \"Delete state\". Triggers you made from it are kept.")
        .open("nativerui.live_tab", "Values")
        .target("nativerui.live.state")
        .action("Right-click the state and choose Delete state, or press Next.")
        .missing("Click Live at the top and open the Values tab on the right. Save a state first.");
}

RSR_TUTORIAL("nativerui.live_compare", "nativerui", "Compare with a screenshot",
             "Lay a picture over the stage and find the differences. Needs a widget from a game.")
{
    t.examples("nativerui");
    t.unsaved("nativerui.unsaved");
    live_step(t, "Change the background",
              "\"Background\" can be \"None\", \"Colour\" or \"Image\". Pick the one that makes the widget easiest to "
              "see.")
        .open("nativerui.live_tab", "Compare")
        .target("kit.segment.background.Colour")
        .focus("nativerui.live.side")
        .focus("nativerui.live.canvas")
        .action("Click Colour.")
        .missing("Click Live at the top and open the Compare tab on the right.")
        .on_state("nativerui.live_background")
        .set_int("kit.segmented.background", 1);
    live_step(t, "Compare with a picture",
              "Use a screenshot as a reference picture to check your work. \"Overlay\" lays it over the stage, "
              "\"Wipe\" splits the view, \"Blink\" switches back and forth and \"Difference\" shows where they differ. "
              "\"Match stage size\" gives both the same size.")
        .open("nativerui.live_tab", "Compare")
        .target("nativerui.live.show_reference")
        .focus("nativerui.live.side")
        .focus("nativerui.live.canvas")
        .action("Choose the picture below as the reference, then tick Show reference.")
        .missing("Click Live at the top and open the Compare tab on the right.")
        .path(REFERENCE)
        .on_state("nativerui.live_comparing")
        .request("nativerui.live_reference", REFERENCE)
        .set_bool("nativerui.live.show_reference", true);
    live_step(t, "Overlay",
                 "\"Overlay\" lays the screenshot over the stage. \"Opacity\" sets how strongly you see it. At 0.5 you "
                 "see both equally, so a line that is out of place shows up twice.")
        .open("nativerui.live_tab", "Compare")
        .target("kit.segment.compare-mode.Overlay")
        .focus("nativerui.live.reference_opacity")
        .focus("nativerui.live.canvas")
        .action("Click Overlay and drag Opacity.")
        .missing("Click Live at the top and open the Compare tab on the right. Choose a reference picture first.")
        .set_int("kit.segmented.compare-mode", 0);
    live_step(t, "Wipe",
                 "\"Wipe\" shows the screenshot on 1 side and the stage on the other. \"Split\" moves the line between "
                 "them. Slide it across an edge to see whether the edge jumps.")
        .open("nativerui.live_tab", "Compare")
        .target("kit.segment.compare-mode.Wipe")
        .focus("nativerui.live.split")
        .focus("nativerui.live.canvas")
        .action("Click Wipe.")
        .missing("Click Live at the top and open the Compare tab on the right. Choose a reference picture first.")
        .on_state("nativerui.live_wipe")
        .set_int("kit.segmented.compare-mode", 1);
    live_step(t, "Blink",
                 "\"Blink\" switches between the 2 pictures automatically. Your eye catches anything that jumps.")
        .open("nativerui.live_tab", "Compare")
        .target("kit.segment.compare-mode.Blink")
        .focus("nativerui.live.canvas")
        .action("Click Blink.")
        .missing("Click Live at the top and open the Compare tab on the right. Choose a reference picture first.")
        .on_state("nativerui.live_blink")
        .set_int("kit.segmented.compare-mode", 2);
    live_step(t, "Difference",
                 "\"Difference\" shows only what is not the same. Black means both are equal. \"Gain\" makes small "
                 "differences brighter, so raise it when the picture looks completely black.")
        .open("nativerui.live_tab", "Compare")
        .target("kit.segment.compare-mode.Difference")
        .focus("nativerui.live.gain")
        .focus("nativerui.live.canvas")
        .action("Click Difference.")
        .missing("Click Live at the top and open the Compare tab on the right. Choose a reference picture first.")
        .on_state("nativerui.live_difference")
        .set_int("kit.segmented.compare-mode", 3);
    live_step(t, "Line the pictures up",
                 "\"Position\" moves the screenshot and \"Scale\" resizes it, for example when it shows only part of "
                 "the screen. \"Fit to stage\" resets both.")
        .open("nativerui.live_tab", "Compare")
        .target("nativerui.live.reference_position")
        .focus("nativerui.live.reference_scale")
        .focus("nativerui.live.reference_fit")
        .focus("nativerui.live.canvas")
        .missing("Click Live at the top and open the Compare tab on the right. Choose a reference picture first.");
    live_step(t, "Use the same size",
                 "\"Match stage size\" makes the stage the same size as the screenshot. Do this first when you "
                 "compare, because a different size changes every edge.")
        .open("nativerui.live_tab", "Compare")
        .target("nativerui.live.match_size")
        .focus("nativerui.live.pixels")
        .action("Click Match stage size, or press Next.")
        .missing("Click Live at the top and open the Compare tab on the right. Choose a reference picture first.");
}

RSR_TUTORIAL("nativerui.live_capture", "nativerui", "Save pictures and videos from Live",
             "Keep a still, a video or single frames of a widget. Needs a widget from a game.")
{
    t.examples("nativerui");
    t.unsaved("nativerui.unsaved");
    live_step(t, "Save a picture",
                 "\"Save still...\" saves the current moment as a PNG picture at the size of the stage. With "
                 "\"Background\" set to \"None\", the empty parts are transparent. It asks for a file name first.")
        .open("nativerui.live_tab", "Capture")
        .target("nativerui.live.still")
        .focus("nativerui.live.capture")
        .action("Click Save still... to keep a picture, or press Next.")
        .missing("Click Live at the top and open the Capture tab on the right.");
    live_step(t, "Choose a format",
                 "\"MP4 video\" makes 1 video file that plays almost anywhere. \"PNG sequence\" makes 1 picture for "
                 "each frame. Choose it when you want to edit the result or need transparent parts.")
        .open("nativerui.live_tab", "Capture")
        .target("kit.segment.capture-format.PNG sequence")
        .focus("kit.segment.capture-format.MP4 video")
        .focus("nativerui.live.capture")
        .action("Click PNG sequence.")
        .missing("Click Live at the top and open the Capture tab on the right.")
        .on_state("nativerui.live_png")
        .set_int("kit.segmented.capture-format", 1);
    live_step(t, "Video quality",
                 "\"Quality\" goes from 1 to 100 and is shown only for a video. A higher number looks better and makes "
                 "a larger file.")
        .open("nativerui.live_tab", "Capture")
        .target("nativerui.live.quality")
        .focus("kit.segment.capture-format.MP4 video")
        .action("Click MP4 video, then look at Quality.")
        .missing("Click Live at the top and open the Capture tab on the right. Choose MP4 video first.")
        .on_state("nativerui.live_mp4")
        .set_int("kit.segmented.capture-format", 0);
    live_step(t, "Save only a part",
                 "Normally the whole timeline is saved. Tick \"Part of the timeline\" to choose a start and an end and "
                 "keep the file short.")
        .open("nativerui.live_tab", "Capture")
        .target("nativerui.live.range")
        .focus("nativerui.live.capture")
        .action("Tick Part of the timeline.")
        .missing("Click Live at the top and open the Capture tab on the right.")
        .on_state("nativerui.live_ranged")
        .set_bool("nativerui.live.range", true);
    live_step(t, "Set the start and the end",
                 "Move the timeline to the first moment and press \"Set start\". Then move it to the last moment "
                 "and press \"Set end\". You can also type the times in the boxes beside the buttons.")
        .open("nativerui.live_tab", "Capture")
        .target("nativerui.live.set_start")
        .focus("nativerui.live.set_end")
        .focus("nativerui.live.timeline")
        .action("Click Set start, then Set end at a later moment.")
        .missing("Click Live at the top and open the Capture tab on the right. Tick Part of the timeline first.")
        .set_bool("nativerui.live.range", true);
    live_step(t, "Start the capture",
                 "\"Capture...\" asks where to save and then draws every frame. A bar shows the progress. \"Cancel "
                 "capture\" stops it early. A slow computer only takes longer, because no frame is left out.")
        .open("nativerui.live_tab", "Capture")
        .target("nativerui.live.capture_start")
        .focus("nativerui.live.capture")
        .action("Click Capture... to make a file, or press Next.")
        .missing("Click Live at the top and open the Capture tab on the right.");
}
} // namespace

#undef PRACTICE
#undef PICTURE
#undef REFERENCE
