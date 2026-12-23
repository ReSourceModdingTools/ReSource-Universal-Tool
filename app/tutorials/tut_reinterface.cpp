// ReInterface tutorials. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/reinterface.
#include "foundation/ui_tutorial.hpp"

#define PRACTICE "reinterface/practice_widget.json"
#define BLANK "reinterface/blank_widget.json"
#define PICTURE "reinterface/practice_icon.png"
#define LAYOUT "reinterface/practice_layout.txt"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

// A step that works on the practice widget.
Step practice_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("reinterface.practice_open", "This step uses the practice widget.");
}
// A step that builds in the empty practice widget.
Step blank_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("reinterface.blank_open", "This step uses the empty practice widget.");
}
// A practice step about 1 layer, with that layer selected.
Step layer_step(Tutorial &t, const char *layer, const char *title, const char *body)
{
    return practice_step(t, title, body).open("reinterface.select_layer", layer);
}
// A practice step about the score argument, with it selected.
Step score_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .need("reinterface.score_exists", "This step uses the argument named score.")
        .open("reinterface.select_argument", "score");
}
// A practice step inside Advanced of the Title layer.
Step advanced_step(Tutorial &t, const char *title, const char *body)
{
    return practice_step(t, title, body).open("reinterface.open_advanced", "Title");
}
// The first step of a tutorial that goes straight to work: a fresh copy of the example is loaded as it appears.
Step fresh_step(Tutorial &t, const char *file, const char *title, const char *body)
{
    return t.step(title, body).open("reinterface.load_example", file);
}
// A step whose task is to open a fresh copy of an example.
Step load_step(Tutorial &t, const char *file, const char *state, const char *title, const char *body)
{
    return t.step(title, body)
        .target("reinterface.file")
        .focus("reinterface.canvas_panel")
        .action("Click Do it for me, or open the File menu, choose Open... and pick the file below.")
        .missing("The File button is at the top left of the page.")
        .path(file)
        .on_state(state)
        .wait_state("reinterface.idle")
        .request("reinterface.load_example", file)
        .wait_state(state);
}

RSR_TUTORIAL_LESSON("reinterface.practice_open", "Open the practice widget")
{
    load_step(t, PRACTICE, "reinterface.practice_open", "Open the practice widget",
              "This part works on a small widget made for the tutorial. It is a copy, so your own files are not "
              "changed.");
}
RSR_TUTORIAL_LESSON("reinterface.blank_open", "Open the empty practice widget")
{
    load_step(t, BLANK, "reinterface.blank_open", "Open the empty practice widget",
              "This part starts from an empty widget made for the tutorial. It is a copy, so your own files are not "
              "changed.");
}
RSR_TUTORIAL_LESSON("reinterface.score_exists", "Add the score argument")
{
    practice_step(t, "Add an argument named score",
                  "This part uses an argument named score. An argument is a named value the widget reads each time it "
                  "draws.")
        .target("reinterface.add.Arguments")
        .focus("reinterface.outliner")
        .focus("reinterface.field.name")
        .action("Click + beside Arguments, then type score in Name and click outside the box.")
        .missing("The + is beside Arguments, below the Layers list on the left.")
        .on_state("reinterface.score_exists")
        .press("reinterface.add.Arguments")
        .wait_state("reinterface.argument_added")
        .request("reinterface.select_last_argument")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "name=score");
}

RSR_TUTORIAL("reinterface.basics", "reinterface", "Start here",
             "Learn every part of the page with a small practice widget.")
{
    t.examples("reinterface");
    t.unsaved("reinterface.unsaved");
    t.step("Welcome to ReInterface",
           "ReInterface is an editor for game interface pieces, such as a health bar, a pickup prompt or a score "
           "counter. Each piece is called a widget. You build it from layers, preview it, animate it and save it as a "
           "small project file. Nothing here changes your game.")
        .sharp();
    load_step(t, PRACTICE, "reinterface.practice_open", "The practice widget",
              "This tour uses a small practice widget with a panel, a bar, some text and a picture. If you open a file "
              "while you have unsaved work, the tool asks before replacing it.");
    t.step("Widget mode",
           "These buttons choose what you work on. \"Widget\" is for building your own piece from layers. \"Game RUI\" "
           "is for editing a piece taken out of the game. RUI is the name of the game's interface format.")
        .target("reinterface.mode.Widget")
        .focus("reinterface.mode.Game RUI")
        .action("Click Widget.")
        .missing("The Widget button is in the bar at the top of the page.")
        .on_click()
        .press("reinterface.mode.Widget");
    practice_step(t, "The project name",
                  "The name of the open widget is shown here. \"(unsaved)\" means you have changes that are not in a "
                  "file yet.")
        .target("reinterface.title")
        .missing("The name is in the bar at the top of the page.");
    practice_step(t, "The layer list",
                  "A layer is 1 item in the widget, such as a shape, some text or an image. This list shows every "
                  "layer. Layers lower in the list are drawn on top of the ones above them.")
        .target("reinterface.row.Bar")
        .focus("reinterface.outliner")
        .action("Click the layer named Bar.")
        .missing("Bar is in the Layers list on the left.")
        .on_state("reinterface.bar_selected")
        .press("reinterface.row.Bar");
    practice_step(t, "Show and hide",
                  "The checkbox beside a layer shows or hides it, which is useful when 1 layer covers another. Watch "
                  "the canvas as you clear it. You can tick it again afterwards.")
        .target("reinterface.visible.Bar")
        .focus("reinterface.outliner")
        .focus("reinterface.canvas_panel")
        .action("Clear the checkbox beside Bar.")
        .missing("The checkbox is to the left of Bar in the Layers list.")
        .on_state("reinterface.bar_hidden")
        .press("reinterface.visible.Bar")
        .wait_state("reinterface.bar_hidden")
        .wait(1.f)
        .press("reinterface.visible.Bar");
    practice_step(t, "Arguments",
                  "An argument is a named value that can change while the widget is on screen, such as a health number "
                  "or a player name. Text and animations can read it. This widget has 1 argument, called \"health\".")
        .target("reinterface.row.health")
        .focus("reinterface.header.Arguments")
        .focus("reinterface.properties")
        .action("Click health under Arguments.")
        .missing("Arguments is below the Layers list on the left.")
        .on_state("reinterface.health_selected")
        .press("reinterface.row.health");
    practice_step(t, "The canvas",
                  "This is the preview of your widget. Click any item to select its layer. The selected layer gets a "
                  "frame with small square handles.")
        .target("reinterface.canvas")
        .focus("reinterface.outliner")
        .action("Click the panel on the canvas.")
        .missing("The canvas is in the middle of the page.")
        .on_state("reinterface.layer_selected")
        .request("reinterface.select_layer", "Panel");
    practice_step(t, "Fit the view",
                  "\"Fit layers\" zooms to the layers. \"Whole canvas\" shows the full area of the widget, including "
                  "the empty parts, so you can check where a piece sits on the screen.")
        .target("reinterface.whole_canvas")
        .focus("reinterface.fit_layers")
        .focus("reinterface.canvas_panel")
        .action("Click Whole canvas.")
        .missing("Whole canvas is on the canvas, at the top left.")
        .on_state("reinterface.whole_canvas_on")
        .press("reinterface.whole_canvas");
    layer_step(t, "Panel", "The properties panel",
               "This panel lists everything about the selected item: its name, position, size, colour and animation. A "
               "change is applied when you leave the box you typed in.")
        .target("reinterface.properties")
        .missing("The properties are on the right side of the page.");
    practice_step(t, "The timeline",
                  "Widgets can be animated, so there is a timeline under the canvas. The play button or the Space key "
                  "starts and stops it. Drag along the ruler to look at a single moment.")
        .target("reinterface.timeline")
        .focus("reinterface.canvas_panel")
        .action("Click the play button.")
        .missing("The timeline is under the canvas.")
        .on_state("reinterface.playing")
        .request("reinterface.play");
    t.step("The status line",
           "The line at the bottom shows what the tool is doing. Problems appear in red and say what is wrong. Look "
           "here first when something does not work.")
        .target("reinterface.status")
        .missing("The status line is at the bottom of the page.");
    practice_step(t, "Resize the panels and text",
                     "Drag the thin line between the list and the canvas to make the list wider. The line beside the "
                     "properties works the same way. If the text is too small, open \"File\" and drag \"Text size\". "
                     "You now know every part of the page. The next tutorial builds a widget from nothing.")
        .target("pane.nativerui.widget.list")
        .focus("reinterface.outliner")
        .focus("reinterface.file")
        .missing("The line is between the Layers list and the canvas.");
}

RSR_TUTORIAL("reinterface.first_widget", "reinterface", "Build your first widget",
             "Start with an empty widget, add a panel and text, then save.")
{
    t.examples("reinterface");
    t.unsaved("reinterface.unsaved");
    load_step(t, BLANK, "reinterface.blank_open", "Start with an empty widget",
              "To start a widget of your own later, open \"File\" and choose \"New widget\". This tutorial uses an "
              "empty widget in the practice folder, so nothing you make here mixes with your own files. If you have "
              "unsaved work, the tool asks first. \"Discard changes\" throws that work away and \"Keep editing\" "
              "returns to it.");
    blank_step(t, "Name it",
               "Click \"Canvas\" at the top of the list to see the settings of the whole widget. The canvas is the "
               "area your widget is drawn on. \"Width\" and \"Height\" are in pixels, the dots that make up a screen. "
               "1920 by 1080 is a common screen size.")
        .open("reinterface.select_canvas")
        .target("reinterface.field.name")
        .focus("reinterface.canvas_row")
        .focus("reinterface.field.width")
        .focus("reinterface.field.height")
        .action("Type My first widget in Name, then click outside the box.")
        .missing("Click Canvas at the top of the list on the left. Name is then on the right.")
        .on_state("reinterface.widget_named")
        .request("reinterface.select_canvas")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "name=My first widget");
    blank_step(t, "Pick a background",
               "\"Background\" is the colour behind your layers. It is written as # and 6 digits or letters from A to "
               "F: the first 2 are red, the next 2 are green and the last 2 are blue. You can also click the colour "
               "box to pick a colour.")
        .open("reinterface.select_canvas")
        .target("reinterface.field.background")
        .focus("reinterface.canvas_panel")
        .action("Type #18222C in Background, then click outside the box.")
        .missing("Click Canvas at the top of the list on the left. Background is then on the right.")
        .on_state("reinterface.background_set")
        .request("reinterface.select_canvas")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "background=#18222C");
    blank_step(t, "Add a shape",
               "The + button beside \"Layers\" adds a new layer. A shape is a plain coloured box. It appears on the "
               "canvas already selected. This one will be the panel behind your text.")
        .target("reinterface.add.Layers")
        .focus("reinterface.outliner")
        .focus("reinterface.add_layer.shape")
        .action("Click + beside Layers and choose Shape.")
        .missing("The + is beside Layers, at the top of the list on the left.")
        .on_state("reinterface.has_shape")
        .request("reinterface.open_add_layer")
        .press("reinterface.add_layer.shape")
        .wait_state("reinterface.has_shape");
    blank_step(t, "Rectangle or ellipse",
               "\"Shape\" switches between a rectangle and an ellipse, which is an oval. Keep \"rectangle\" for a panel.")
        .open("reinterface.select_kind", "rectangle")
        .target("reinterface.field.kind")
        .missing("Select the shape in the Layers list. Shape is then on the right.");
    blank_step(t, "Set the exact size",
               "Typing a size is the best way to make 2 items match exactly. The value is applied when you leave the box.")
        .open("reinterface.select_kind", "rectangle")
        .target("reinterface.field.width")
        .focus("reinterface.field.height")
        .focus("reinterface.canvas_panel")
        .action("Type 600 in Width and 200 in Height, then click outside the box.")
        .missing("Select the shape in the Layers list. Width is then on the right.")
        .on_state("reinterface.sized")
        .request("reinterface.select_kind", "rectangle")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "width=600\nheight=200");
    blank_step(t, "Choose the anchor",
               "The anchor is the point of the canvas that a position is measured from. With \"center\", an X and Y of "
               "0 put the layer in the middle. With \"bottom_left\", the layer stays tied to the bottom left corner. "
               "Pick the corner or side your widget belongs to.")
        .open("reinterface.select_kind", "rectangle")
        .target("reinterface.field.anchor")
        .focus("reinterface.field.x")
        .focus("reinterface.field.y")
        .focus("reinterface.canvas_panel")
        .action("Choose center in Anchor, then type 0 in X and in Y.")
        .missing("Select the shape in the Layers list. Anchor is then on the right.")
        .on_state("reinterface.centered")
        .request("reinterface.select_kind", "rectangle")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "anchor=center\nx=0\ny=0");
    blank_step(t, "Colour and opacity",
               "\"Color\" sets the colour of the layer. \"Opacity\" is how solid it is: 1 is fully solid and 0 is "
               "invisible. At 0.8, a little of the background shows through.")
        .open("reinterface.select_kind", "rectangle")
        .target("reinterface.field.opacity")
        .focus("reinterface.field.color")
        .focus("reinterface.canvas_panel")
        .action("Type #263B4D in Color and 0.8 in Opacity, then click outside the box.")
        .missing("Select the shape in the Layers list. Opacity is then on the right.")
        .on_state("reinterface.see_through")
        .request("reinterface.select_kind", "rectangle")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "color=#263B4D\nopacity=0.8");
    blank_step(t, "Add text",
               "Text is a layer too. It says \"SAMPLE TEXT\" until you change it. New layers go to the bottom of the "
               "list, so the text is drawn on top of the panel.")
        .target("reinterface.add.Layers")
        .focus("reinterface.outliner")
        .focus("reinterface.add_layer.text")
        .action("Click + beside Layers and choose Text.")
        .missing("The + is beside Layers, at the top of the list on the left.")
        .on_state("reinterface.has_text")
        .request("reinterface.open_add_layer")
        .press("reinterface.add_layer.text")
        .wait_state("reinterface.has_text");
    blank_step(t, "Write your own words",
               "\"Text\" holds the words and \"Font size\" sets the size of the letters. \"Align\" places the words at "
               "the left, center or right of the layer's own box.")
        .open("reinterface.select_kind", "text")
        .target("reinterface.field.text")
        .focus("reinterface.field.font_size")
        .focus("reinterface.field.align")
        .focus("reinterface.canvas_panel")
        .action("Type READY in Text, then click outside the box.")
        .missing("Select the text layer in the Layers list. Text is then on the right.")
        .on_state("reinterface.text_ready")
        .request("reinterface.select_kind", "text")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "text=READY\nalign=center");
    blank_step(t, "Change the order",
               "Right-click a layer in the list to move it. \"Move up\" puts it further back and \"Move down\" brings "
               "it further forward. If your text ever disappears, it may be behind a panel.")
        .open("reinterface.select_kind", "text")
        .target("reinterface.outliner")
        .focus("reinterface.row_menu")
        .action("Right-click a layer to see the menu, then press Next.")
        .missing("The Layers list is on the left.");
    blank_step(t, "Undo a mistake",
               "Changes to the widget can be undone. Ctrl+Z steps back and Ctrl+Y steps forward again. The same "
               "commands are in the \"File\" menu as \"Undo\" and \"Redo\".")
        .target("reinterface.file")
        .focus("reinterface.file.undo")
        .focus("reinterface.canvas_panel")
        .action("Press Ctrl+Z, or open File and choose Undo.")
        .missing("The File button is at the top left of the page.")
        .on_state("reinterface.can_redo")
        .request("reinterface.open_file_menu")
        .press("reinterface.file.undo");
    blank_step(t, "Save your widget",
               "\"Save\" writes the open widget to its file and replaces what was there. Here that is a file in the "
               "practice folder. \"Save as...\" asks for a folder and a name first, so use it to keep a copy or to "
               "save a new widget. The tool checks the widget before writing it.")
        .open("reinterface.open_file_menu")
        .target("reinterface.file.save")
        .focus("reinterface.file.save_as")
        .focus("reinterface.status")
        .action("Open File and choose Save.")
        .missing("Click File at the top left. Save is in the menu.")
        .on_state("reinterface.saved");
}

RSR_TUTORIAL("reinterface.canvas", "reinterface", "Move, resize and rotate on the canvas",
             "Work with the mouse, select several layers, copy and delete.")
{
    t.examples("reinterface");
    t.unsaved("reinterface.unsaved");
    fresh_step(t, PRACTICE, "Drag a layer",
               "Point at the panel on the canvas, hold the left mouse button and drag. The layer follows the mouse, "
               "and its X and Y change with it. Release the button to drop it there.")
        .target("reinterface.canvas")
        .focus("reinterface.properties")
        .action("Drag the panel to a new place.")
        .missing("The canvas is in the middle of the page.")
        .on_state("reinterface.panel_moved")
        .request("reinterface.select_layer", "Panel")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "x=40");
    layer_step(t, "Panel", "Resize with the handles",
               "The selected layer has 8 small squares around it. Drag a corner to change width and height together, "
               "or drag a side to change only 1 of them.")
        .target("reinterface.canvas")
        .focus("reinterface.properties")
        .action("Drag 1 of the small squares around the panel.")
        .missing("The canvas is in the middle of the page.")
        .on_state("reinterface.panel_resized")
        .request("reinterface.select_layer", "Panel")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "width=660");
    layer_step(t, "Panel", "Rotate",
               "Move the mouse just outside a corner of the selected layer, then drag to turn it. Hold Shift to "
               "turn in steps of 15 degrees. You can also type an angle in \"Rotation\".")
        .target("reinterface.canvas")
        .focus("reinterface.field.rotation")
        .action("Turn the panel, or type 15 in Rotation and click outside the box.")
        .missing("The canvas is in the middle of the page.")
        .on_state("reinterface.panel_rotated")
        .request("reinterface.select_layer", "Panel")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "rotation=15");
    practice_step(t, "Snap into line",
                  "\"Snap\" pulls a layer into line with other layers or the canvas as you drag it, so you do not have "
                  "to type numbers. Hold Alt while dragging to ignore it for a moment.")
        .target("reinterface.snap")
        .focus("reinterface.canvas_panel")
        .action("Tick Snap if it is not ticked, then press Next.")
        .missing("Snap is on the canvas, at the top left, near Whole canvas.")
        .set_bool("reinterface.snap", true);
    layer_step(t, "Panel", "Select several layers",
               "You can work on more than 1 layer at a time. Hold Shift and click another layer to add it to the "
               "selection.")
        .target("reinterface.row.Bar")
        .focus("reinterface.outliner")
        .focus("reinterface.canvas_panel")
        .action("Hold Shift and click Bar in the list.")
        .missing("Bar is in the Layers list on the left.")
        .on_state("reinterface.multi_selected")
        .request("reinterface.select_layer", "Panel")
        .request("reinterface.add_to_selection", "Bar");
    layer_step(t, "Icon", "Copy, paste and duplicate",
               "Ctrl+C copies the selected layer and Ctrl+V pastes it. Ctrl+D duplicates it in 1 step and leaves the "
               "clipboard unchanged.")
        .target("reinterface.canvas")
        .focus("reinterface.outliner")
        .action("Press Ctrl+D.")
        .missing("The canvas is in the middle of the page.")
        .on_state("reinterface.duplicated")
        .request("reinterface.select_layer", "Icon")
        .wait_state("reinterface.idle")
        .request("reinterface.duplicate");
    practice_step(t, "Delete a layer",
                  "The Delete and X keys remove the selected layer at once, without asking. Ctrl+Z brings it back. You "
                  "can also right-click the layer in the list and choose \"Delete\".")
        .target("reinterface.outliner")
        .focus("reinterface.canvas_panel")
        .action("Select the copy you made and press Delete.")
        .missing("The Layers list is on the left.")
        .on_state("reinterface.deleted");
    layer_step(t, "Panel", "Clear the selection",
                  "Press Escape to select nothing. This hides the handles, so you see the widget as it will look.")
        .target("reinterface.canvas")
        .action("Press Escape.")
        .missing("The canvas is in the middle of the page.")
        .on_state("reinterface.canvas_selected")
        .request("reinterface.select_canvas");
    practice_step(t, "Add from the canvas",
                  "Right-click the canvas to open a small menu. It adds a \"Shape\", \"Text\", \"Image...\" or "
                  "\"Argument\". \"Paste\" adds what you copied.")
        .target("reinterface.canvas")
        .focus("reinterface.canvas_menu")
        .action("Right-click the canvas.")
        .missing("The canvas is in the middle of the page.")
        .on_state("reinterface.canvas_menu_open")
        .request("reinterface.open_canvas_menu");
    practice_step(t, "See the whole picture",
                  "Before you finish, check where your layers sit in the full area. \"Whole canvas\" shows all of it, "
                  "and \"Fit layers\" zooms back in.")
        .target("reinterface.whole_canvas")
        .focus("reinterface.fit_layers")
        .focus("reinterface.canvas_panel")
        .action("Click Whole canvas.")
        .missing("Whole canvas is on the canvas, at the top left.")
        .on_click()
        .press("reinterface.whole_canvas")
        .wait(1.5f)
        .press("reinterface.fit_layers");
}

RSR_TUTORIAL("reinterface.images", "reinterface", "Add your own images",
             "Add a picture, tint it and see what the export makes.")
{
    t.examples("reinterface");
    t.unsaved("reinterface.unsaved");
    fresh_step(t, BLANK, "Add a picture",
               "A picture is a layer as well. PNG is a good choice because it can have transparent parts. Do it for me "
               "adds a practice picture.")
        .target("reinterface.add.Layers")
        .focus("reinterface.outliner")
        .focus("reinterface.add_layer.image")
        .action("Click + beside Layers, choose Image... and pick the file below.")
        .missing("The + is beside Layers, at the top of the list on the left.")
        .path(PICTURE)
        .on_state("reinterface.has_image")
        .wait_state("reinterface.idle")
        .request("reinterface.load_image", PICTURE)
        .wait_state("reinterface.has_image");
    blank_step(t, "Or drop it in",
               "You can also drag a picture from a folder and drop it on this page. This works for widget projects "
               "too. Drop 1 file at a time.")
        .target("reinterface.canvas")
        .missing("The canvas is in the middle of the page.")
        .path(PICTURE);
    blank_step(t, "The image path",
               "The widget does not contain the picture itself. \"Image path\" says where the file is. If you move or "
               "delete that file, the widget can no longer find it. \"Browse...\" picks another file.")
        .open("reinterface.select_kind", "image")
        .target("reinterface.field.image_path")
        .focus("reinterface.browse_image")
        .missing("Select the picture in the Layers list. Image path is then on the right.");
    blank_step(t, "Tint the picture",
               "\"Color\" also works on pictures. White leaves the picture unchanged, and any other colour tints it.")
        .open("reinterface.select_kind", "image")
        .target("reinterface.field.color")
        .focus("reinterface.canvas_panel")
        .action("Type #FF8A2A in Color, then click outside the box.")
        .missing("Select the picture in the Layers list. Color is then on the right.")
        .on_state("reinterface.tinted")
        .request("reinterface.select_kind", "image")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "color=#FF8A2A");
    blank_step(t, "Open the Build menu",
               "\"Build\" turns your work into files the game tools can use. In \"Widget\" mode it has 1 entry, "
               "\"Export Apex images...\", which is grey until the widget has a visible image layer.")
        .target("reinterface.build")
        .focus("reinterface.build.export_images")
        .action("Click Build.")
        .missing("Build is in the bar at the top of the page.")
        .on_state("reinterface.build_menu_open")
        .request("reinterface.open_build_menu");
    blank_step(t, "What the export makes",
               "\"Export Apex images...\" asks for a folder and creates a new folder inside it with an atlas recipe "
               "and a script. An atlas is 1 big picture that holds many small ones, and the recipe tells the packing "
               "tool how to build it. The script has commands that show and hide your images.")
        .open("reinterface.open_build_menu")
        .target("reinterface.build.export_images")
        .focus("reinterface.build")
        .action("Click Export Apex images... and pick a folder, or press Skip step.")
        .missing("Click Build at the top of the page. The entry is in the menu.")
        .path("reinterface")
        .on_state("reinterface.images_exported");
    t.step("What comes next",
           "The recipe must still be packed before the game can load it. The packing tools in this program, such as "
           "RePackage, do that.")
        .target("reinterface.build")
        .missing("Build is in the bar at the top of the page.");
}

RSR_TUTORIAL("reinterface.arguments", "reinterface", "Live values with arguments",
             "Make text and shapes follow a value that changes.")
{
    t.examples("reinterface");
    t.unsaved("reinterface.unsaved");
    fresh_step(t, PRACTICE, "Why use an argument",
                  "Imagine a health number that changes during a match. Making a new widget for each number would not "
                  "be practical. An argument is a named value that the widget reads each time it draws, so 1 widget "
                  "can show them all.")
        .target("reinterface.header.Arguments")
        .focus("reinterface.row.health")
        .missing("Arguments is below the Layers list on the left.");
    practice_step(t, "Add an argument",
                  "The + button beside \"Arguments\" adds a new argument. It gets a simple name, such as \"arg2\", "
                  "which you change next.")
        .target("reinterface.add.Arguments")
        .focus("reinterface.outliner")
        .action("Click + beside Arguments.")
        .missing("The + is beside Arguments, below the Layers list on the left.")
        .on_state("reinterface.argument_added")
        .press("reinterface.add.Arguments")
        .wait_state("reinterface.argument_added");
    practice_step(t, "Give it a name",
                  "A short name without spaces is the easiest to use in text and formulas.")
        .open("reinterface.select_last_argument")
        .target("reinterface.field.name")
        .focus("reinterface.outliner")
        .action("Type score in Name, then click outside the box.")
        .missing("Click the new argument in the list on the left. Name is then on the right.")
        .on_state("reinterface.score_exists")
        .request("reinterface.select_last_argument")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "name=score");
    score_step(t, "Choose a type",
               "The type says what kind of value the argument holds. \"string\" is text. \"int\" is a whole number and "
               "\"float\" can have a decimal part. \"bool\" is yes or no, and \"color\" is a colour.")
        .target("reinterface.field.kind")
        .action("Choose int in Type.")
        .missing("Click score in the list on the left. Type is then on the right.")
        .on_state("reinterface.score_int")
        .request("reinterface.select_argument", "score")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "kind=int\ndefault=0");
    score_step(t, "Set the default",
               "\"Default\" is the value used until something changes it.")
        .target("reinterface.field.default")
        .action("Type 50 in Default, then click outside the box.")
        .missing("Click score in the list on the left. Default is then on the right.")
        .on_state("reinterface.score_default")
        .request("reinterface.select_argument", "score")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "default=50");
    t.step("Show it in text",
                  "\"Insert argument\" adds an argument to the text of a layer. The tool writes {score} into the text, "
                  "and the curly brackets mean \"put the value here\".")
        .need("reinterface.score_exists", "This step uses the argument named score.")
        .open("reinterface.select_layer", "Title")
        .target("reinterface.insert_argument")
        .focus("reinterface.field.text")
        .focus("reinterface.canvas_panel")
        .action("Open Insert argument and choose score.")
        .missing("Click Title in the Layers list. Insert argument is then on the right.")
        .on_state("reinterface.score_shown")
        .request("reinterface.select_layer", "Title")
        .press("reinterface.insert_argument")
        .press("reinterface.insert.score");
    score_step(t, "Try another value",
               "Under \"Preview\", the \"Value\" box tries a different value. The canvas shows it, but the default "
               "stays the same, so it is a safe way to test small and large values.")
        .target("reinterface.value")
        .focus("reinterface.canvas_panel")
        .action("Drag Value to the right, or double-click it and type 75.")
        .missing("Click score in the list on the left. Value is at the bottom of the panel on the right.")
        .on_state("reinterface.score_previewed")
        .wait_state("reinterface.idle")
        .request("reinterface.preview_value", "score=75");
    score_step(t, "Go back to the default",
               "A test value stays until you reset it. Right-click the argument and choose \"Reset preview value\".")
        .target("reinterface.row.score")
        .focus("reinterface.row_menu")
        .action("Right-click score and choose Reset preview value.")
        .missing("score is under Arguments in the list on the left.")
        .on_state("reinterface.score_reset")
        .wait_state("reinterface.idle")
        .request("reinterface.preview_value", "score=");
    layer_step(t, "Panel", "Link a property",
               "The small \"@\" beside a property links it to an argument, which then controls that property. "
               "\"Unlink\" removes the link.")
        .target("reinterface.link.opacity")
        .focus("reinterface.links_menu")
        .focus("reinterface.field.opacity")
        .action("Click the @ beside Opacity to see the list.")
        .missing("Click Panel in the Layers list. The @ is beside Opacity on the right.")
        .on_state("reinterface.links_open")
        .request("reinterface.select_layer", "Panel")
        .press("reinterface.link.opacity");
    layer_step(t, "Bar", "Make a bar that fills",
               "The \"Fill from argument\" preset ties the width of a layer to a number argument that runs from 0 to "
               "100. Afterwards, select that argument and change its \"Value\" to watch the bar move.")
        .target("reinterface.add_preset")
        .focus("reinterface.canvas_panel")
        .action("Open Add preset and choose Fill from argument.")
        .missing("Click Bar in the Layers list. Add preset is under Animation on the right.")
        .on_state("reinterface.bar_linked")
        .request("reinterface.select_layer", "Bar")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "bindings=width = 480 * clamp(health / 100, 0.01, 1)");
    layer_step(t, "Bar", "Remove a link",
                  "A linked property shows the name of its argument, such as \"@health\". Click it and choose "
                  "\"Unlink\" to use your own number again. If the property has a formula, the menu has \"Remove "
                  "expression\" instead.")
        .target("reinterface.link.width")
        .focus("reinterface.links_menu")
        .focus("reinterface.properties")
        .action("Click the button beside Width and remove what is there.")
        .missing("Click Bar in the Layers list. The button is beside Width on the right.")
        .on_state("reinterface.bar_unlinked")
        .press("reinterface.link.width")
        .press("reinterface.unlink");
    layer_step(t, "Panel", "Link a colour",
                  "A colour can follow an argument too, but only an argument of type \"color\". The menu says \"No "
                  "color arguments yet.\" until you add one. Use this when a script should set the colour, such as a "
                  "team colour.")
        .target("reinterface.link.color")
        .focus("reinterface.links_menu")
        .focus("reinterface.properties")
        .action("Click @ beside Color.")
        .missing("Click Panel in the Layers list. The button is beside Color on the right.")
        .on_state("reinterface.links_open")
        .press("reinterface.link.color");
    layer_step(t, "Icon", "Show or hide with an argument",
                  "\"Visible\" at the end of the properties sets whether the layer is shown when the widget starts. "
                  "\"true\" means shown and \"false\" means hidden. Link it to an argument with the @, and a script "
                  "can turn the layer on and off.")
        .target("reinterface.field.visible")
        .focus("reinterface.link.visible")
        .focus("reinterface.canvas_panel")
        .action("Choose false in Visible.")
        .missing("Click Icon in the Layers list. Visible is near the end of the properties.")
        .on_state("reinterface.icon_hidden")
        .request("reinterface.select_layer", "Icon")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "visible=false");
}

RSR_TUTORIAL("reinterface.animation", "reinterface", "Animate a widget",
             "Use presets, the timeline, keyframes and formulas.")
{
    t.examples("reinterface");
    t.unsaved("reinterface.unsaved");
    fresh_step(t, PRACTICE, "Set the length",
                  "\"Duration (s)\" is the length of the timeline in seconds. \"Loop\" makes it start again at the "
                  "end. Both apply to the whole widget, so they are in the canvas settings.")
        .target("reinterface.canvas_row")
        .focus("reinterface.field.duration")
        .focus("reinterface.field.loop")
        .action("Click Canvas at the top of the list.")
        .missing("Canvas is at the top of the list on the left.")
        .on_click()
        .press("reinterface.canvas_row");
    layer_step(t, "Title", "Add a preset",
               "A preset is a ready-made animation for the selected layer. \"Fade in\" makes the layer appear over "
               "half a second.")
        .target("reinterface.add_preset")
        .focus("reinterface.properties")
        .focus("reinterface.canvas_panel")
        .action("Open Add preset and choose Fade in.")
        .missing("Click Title in the Layers list. Add preset is under Animation on the right.")
        .on_state("reinterface.title_fades")
        .request("reinterface.select_layer", "Title")
        .press("reinterface.add_preset")
        .press("reinterface.preset.Fade in");
    practice_step(t, "Play it",
                  "The play button runs the timeline, and so does the Space key. Use either again to pause.")
        .target("reinterface.timeline")
        .focus("reinterface.canvas_panel")
        .action("Click the play button under the canvas.")
        .missing("The timeline is under the canvas.")
        .on_state("reinterface.playing")
        .request("reinterface.play");
    practice_step(t, "Step through time",
                  "These buttons control the preview. \"Reverse\" plays backwards, and the stop button returns to 0 "
                  "seconds. \"Previous frame\" and \"Next frame\" move 1 frame at a time. A frame is 1 still picture "
                  "of the animation.")
        .target("reinterface.playback")
        .focus("reinterface.canvas_panel")
        .focus("reinterface.timeline")
        .action("Try the frame buttons, then press Next.")
        .missing("The playback controls are under the canvas.")
        .request("reinterface.step_frame");
    practice_step(t, "Speed and frame rate",
                  "The box with an x sets the playback speed. 0.5 is half speed, which helps you study a fast "
                  "movement. The box with fps sets the frame rate, the number of frames in each second.")
        .target("reinterface.playback")
        .focus("reinterface.canvas_panel")
        .action("Drag the box with the x to 0.5, or press Next.")
        .missing("The playback controls are under the canvas.")
        .on_state("reinterface.speed_changed")
        .request("reinterface.half_speed");
    practice_step(t, "Loop",
                  "\"Loop\" in the playback controls repeats the preview. Turn it off when you want to see how an "
                  "animation ends.")
        .target("reinterface.playback")
        .focus("reinterface.canvas_panel")
        .missing("The playback controls are under the canvas.");
    layer_step(t, "Title", "Remove 1 animation",
                  "Each animation has its own row with an x. The x on \"Fade in\" removes that fade and leaves the "
                  "others alone. \"Undo\" in the \"File\" menu brings it back.")
        .target("reinterface.fade_remove.fade_in")
        .focus("reinterface.properties")
        .action("Click the x beside Fade in.")
        .missing("Click Title in the Layers list. The row is under Animation. Add the preset Fade in if it is "
                 "gone.")
        .on_click()
        .press("reinterface.fade_remove.fade_in");
    layer_step(t, "Icon", "Combine animations",
               "A layer can have more than 1 preset. The list also has \"Fade out\", \"Spin\", \"Wobble\", \"Pulse\", "
               "\"Blink\", \"Bob\", \"Shake\", \"Slide in from left\" and \"Pop in\".")
        .target("reinterface.add_preset")
        .focus("reinterface.canvas_panel")
        .action("Open Add preset and choose Spin.")
        .missing("Click Icon in the Layers list. Add preset is under Animation on the right.")
        .on_state("reinterface.icon_spins")
        .request("reinterface.select_layer", "Icon")
        .press("reinterface.add_preset")
        .press("reinterface.preset.Spin");
    layer_step(t, "Icon", "Clear the animation",
               "The x beside an animation removes only that one. \"Clear\" removes every animation from this layer. "
               "When none are left, the panel says \"No animation yet. Add a preset.\"")
        .target("reinterface.clear_animation")
        .focus("reinterface.properties")
        .action("Click Clear.")
        .missing("Clear is beside Add preset. It is shown only when the layer has an animation.")
        .on_state("reinterface.icon_still");
    layer_step(t, "Title", "Open Advanced",
               "\"Advanced\" shows the values behind the presets. \"Fade in (s)\" and \"Fade out (s)\" are times in "
               "seconds.")
        .target("reinterface.advanced")
        .focus("reinterface.field.fade_in")
        .focus("reinterface.field.fade_out")
        .action("Click Advanced.")
        .missing("Click Title in the Layers list. Advanced is under Animation on the right.")
        .on_state("reinterface.advanced_open")
        .request("reinterface.open_advanced", "Title");
    advanced_step(t, "Keyframes",
                  "A keyframe says \"at this time, have this value\", and the tool fills in the values between "
                  "keyframes. Write 1 property on each line. The line below makes the layer appear over 1 second.")
        .target("reinterface.keyframes")
        .focus("reinterface.canvas_panel")
        .action("Type opacity: 0=0, 1=1 in Keyframes, then click outside the box.")
        .missing("Keyframes is inside Advanced, under Animation on the right.")
        .on_state("reinterface.title_keyed")
        .request("reinterface.select_layer", "Title")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "animations=opacity: 0=0, 1=1");
    layer_step(t, "Title", "Marks on the timeline",
               "The keyframes of the selected layer appear as marks on the timeline. Click a mark to jump to that moment.")
        .target("reinterface.timeline")
        .focus("reinterface.canvas_panel")
        .action("Click a mark on the timeline, then press Next.")
        .missing("The timeline is under the canvas.")
        .request("reinterface.seek_middle");
    advanced_step(t, "Expressions",
                  "An expression is a small formula that is worked out while the widget plays. This one makes a layer "
                  "pulse. The word time is the current moment on the timeline, in seconds. Keyframes override an "
                  "expression for the same property, so empty the Keyframes box first.")
        .target("reinterface.expressions")
        .focus("reinterface.canvas_panel")
        .action("Empty Keyframes, type opacity = 0.4 + 0.6 * pulse(time) in Expressions, then click outside the box.")
        .missing("Expressions is inside Advanced, under Animation on the right.")
        .on_state("reinterface.title_formula")
        .request("reinterface.select_layer", "Title")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "animations=\nbindings=opacity = 0.4 + 0.6 * pulse(time)");
    layer_step(t, "Title", "When a formula is wrong",
               "If a formula cannot be used, a message that starts with \"Binding error\" appears in this panel, or "
               "the red line at the bottom explains the problem. Correct the formula, or press \"Clear\" and try again.")
        .target("reinterface.properties")
        .focus("reinterface.status")
        .missing("The properties are on the right side of the page.");
}

RSR_TUTORIAL("reinterface.formulas", "reinterface", "Formulas and keyframes in detail",
             "Make layers move, blink and react to values with your own formulas.")
{
    t.examples("reinterface");
    t.unsaved("reinterface.unsaved");
    fresh_step(t, PRACTICE, "Where formulas live",
                  "The \"Expressions\" box holds formulas. A formula is a line such as x = 40. The left side is the "
                  "property, and the right side is worked out for every frame. Write 1 formula on each line.")
        .target("reinterface.advanced")
        .focus("reinterface.properties")
        .action("Click Advanced.")
        .missing("Click Title in the Layers list. Advanced is under Animation on the right.")
        .on_state("reinterface.advanced_open")
        .request("reinterface.open_advanced", "Title");
    practice_step(t, "What you can change",
                     "A formula can control \"x\", \"y\", \"width\", \"height\", \"rotation\", \"opacity\", "
                     "\"font_size\", \"visible\" and \"color\". Write the names exactly like this. A property with a "
                     "formula ignores the number in its own box.")
        .open("reinterface.open_advanced", "Title")
        .target("reinterface.expressions")
        .focus("reinterface.properties")
        .missing("Advanced is under Animation on the right. Click it to open the boxes.");
    practice_step(t, "Rotate over time",
                     "The word time is the number of seconds since the start. Multiply it to set a speed: \"rotation = "
                     "time * 90\" turns the layer by 90 degrees each second.")
        .open("reinterface.open_advanced", "Icon")
        .target("reinterface.expressions")
        .focus("reinterface.canvas_panel")
        .action("Type rotation = time * 90 in Expressions, then click outside the box.")
        .missing("Advanced is under Animation on the right. Click it to open the boxes.")
        .on_state("reinterface.icon_turns")
        .request("reinterface.open_advanced", "Icon")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "bindings=rotation = time * 90");
    practice_step(t, "Move up and down",
                     "\"sin\" makes a smooth wave between -1 and 1. The word tau is 1 full turn, so sin(time * tau) "
                     "makes 1 wave each second. Multiply it by the distance to move, then add the layer's resting "
                     "position.")
        .open("reinterface.open_advanced", "Title")
        .target("reinterface.expressions")
        .focus("reinterface.canvas_panel")
        .action("Type y = -40 + 20 * sin(time * tau) in Expressions, then click outside the box.")
        .missing("Advanced is under Animation on the right. Click it to open the boxes.")
        .on_state("reinterface.title_waves")
        .request("reinterface.open_advanced", "Title")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "bindings=y = -40 + 20 * sin(time * tau)");
    practice_step(t, "Use an argument",
                     "The name of an argument works as a number. Here \"health\" goes from 0 to 100 and the full "
                     "bar is 480 wide. \"clamp\" keeps a number between 2 limits, so the bar never grows past its "
                     "frame.")
        .open("reinterface.open_advanced", "Bar")
        .target("reinterface.expressions")
        .focus("reinterface.canvas_panel")
        .action("Type width = 480 * clamp(health / 100, 0, 1) in Expressions, then click outside the box.")
        .missing("Click Bar in the Layers list. Advanced is under Animation on the right. Click it to open the "
                 "boxes.")
        .on_state("reinterface.bar_linked")
        .request("reinterface.open_advanced", "Bar")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "bindings=width = 480 * clamp(health / 100, 0, 1)");
    practice_step(t, "Show it only at certain times",
                     "A comparison is either true or false, and \"visible\" can use the result. \"visible = health < "
                     "30\" shows the layer only when health is below 30. Join 2 comparisons with && for \"and\" or || "
                     "for \"or\".")
        .open("reinterface.open_advanced", "Icon")
        .target("reinterface.expressions")
        .focus("reinterface.canvas_panel")
        .action("Type visible = health < 30 in Expressions, then click outside the box.")
        .missing("Click Icon in the Layers list. Advanced is under Animation on the right. Click it to open the "
                 "boxes.")
        .on_state("reinterface.icon_conditional")
        .request("reinterface.open_advanced", "Icon")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "bindings=visible = health < 30");
    practice_step(t, "Choose between 2 numbers",
                     "\"select\" takes a condition and 2 numbers. It gives the first number when the condition is true "
                     "and the second when it is false. \"opacity = select(health < 30, 1, 0.5)\" makes the text solid "
                     "only when health is low.")
        .open("reinterface.open_advanced", "Title")
        .target("reinterface.expressions")
        .focus("reinterface.canvas_panel")
        .action("Type opacity = select(health < 30, 1, 0.5) in Expressions, then click outside the box.")
        .missing("Advanced is under Animation on the right. Click it to open the boxes.")
        .on_state("reinterface.title_formula")
        .request("reinterface.open_advanced", "Title")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "bindings=opacity = select(health < 30, 1, 0.5)");
    practice_step(t, "More functions",
                     "\"lerp(a, b, t)\" goes from a to b as t goes from 0 to 1. \"pulse(time)\" rises and falls "
                     "smoothly once each second. \"frac\" keeps only the part after the decimal point, so frac(time) "
                     "restarts every second. \"round\", \"floor\" and \"ceil\" make whole numbers.")
        .open("reinterface.open_advanced", "Title")
        .target("reinterface.expressions")
        .focus("reinterface.canvas_panel")
        .missing("Advanced is under Animation on the right. Click it to open the boxes.");
    layer_step(t, "Title", "The fx button",
                  "A property with a formula shows \"fx\" on its small button instead of \"@\". Point at it to read "
                  "the formula. Click it to choose an argument or \"Remove expression\".")
        .target("reinterface.link.opacity")
        .focus("reinterface.links_menu")
        .focus("reinterface.properties")
        .action("Click fx beside Opacity.")
        .missing("Click Title in the Layers list. The button is beside Opacity on the right.")
        .on_state("reinterface.links_open")
        .press("reinterface.link.opacity");
    practice_step(t, "Write keyframes",
                     "In \"Keyframes\", each line starts with a property and a colon, followed by pairs of a time and "
                     "a value. \"rotation: 0=0, 2=360\" turns the layer once in 2 seconds.")
        .open("reinterface.open_advanced", "Icon")
        .target("reinterface.keyframes")
        .focus("reinterface.canvas_panel")
        .action("Type rotation: 0=0, 2=360 in Keyframes, then click outside the box.")
        .missing("Click Icon in the Layers list. Advanced is under Animation on the right. Click it to open the "
                 "boxes.")
        .on_state("reinterface.icon_spins")
        .request("reinterface.open_advanced", "Icon")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "animations=rotation: 0=0, 2=360");
    practice_step(t, "Choose an ease",
                     "An ease sets how a movement speeds up and slows down. Write it after a value. \"ease_in\" starts "
                     "gently, \"ease_out\" ends gently and \"ease_in_out\" does both. \"linear\" keeps a constant "
                     "speed, \"step\" jumps and \"sine\" is a soft curve.")
        .open("reinterface.open_advanced", "Icon")
        .target("reinterface.keyframes")
        .focus("reinterface.canvas_panel")
        .focus("reinterface.timeline")
        .action("Type rotation: 0=0, 2=360 ease_in_out in Keyframes, then click outside the box.")
        .missing("Click Icon in the Layers list. Advanced is under Animation on the right. Click it to open the "
                 "boxes.")
        .on_state("reinterface.icon_eased")
        .request("reinterface.open_advanced", "Icon")
        .wait_state("reinterface.idle")
        .request("reinterface.set_fields", "animations=rotation: 0=0, 2=360 ease_in_out");
    layer_step(t, "Icon", "Formula and keyframes together",
                  "A property can have both a formula and keyframes. The keyframes then take priority and the formula "
                  "does nothing. If a formula seems to be ignored, look for a row with the same property that says "
                  "\"(keyframes)\" and remove it.")
        .target("reinterface.effect_remove.rotation")
        .focus("reinterface.properties")
        .action("Click the x beside rotation.")
        .missing("Click Icon in the Layers list. The rows are under Animation on the right.")
        .on_click()
        .press("reinterface.effect_remove.rotation");
}

RSR_TUTORIAL("reinterface.files", "reinterface", "Open and check files",
             "Open saved widgets and read reports.")
{
    t.examples("reinterface");
    t.unsaved("reinterface.unsaved");
    load_step(t, PRACTICE, "reinterface.practice_open", "Open a saved widget",
              "\"Open...\" in the \"File\" menu opens a widget project, which is a small text file that ends in .json. "
              "You can also drop the file on this page.");
    practice_step(t, "Unsaved changes",
                     "If you open or start another widget before you save, the \"Unsaved project\" window asks "
                     "\"Discard unsaved changes to this project?\" Discarding throws your changes away.")
        .open("reinterface.show_unsaved")
        .target("reinterface.unsaved_window")
        .missing("The window appears when you open a file while the widget has unsaved changes.");
    practice_step(t, "Keep your work",
                     "\"Keep editing\" closes the window and nothing is lost. You can then save from the File menu. "
                     "\"Discard changes\" cannot be undone, so press it only when you are sure.")
        .open("reinterface.show_unsaved")
        .target("reinterface.unsaved.keep")
        .focus("reinterface.unsaved.discard")
        .focus("reinterface.unsaved_window")
        .action("Click Keep editing.")
        .missing("The window appears when you open a file while the widget has unsaved changes.")
        .on_click()
        .press("reinterface.unsaved.keep");
    t.step("The Tools menu",
           "\"Tools\" holds commands that work on files. \"Inspect\" reads a file and describes it. \"Convert\" turns "
           "1 kind of file into another. \"Batch\" processes many files at once.")
        .target("reinterface.tools")
        .focus("reinterface.tools_menu")
        .action("Click Tools.")
        .missing("Tools is at the top left of the page, beside File.")
        .on_state("reinterface.tools_menu_open")
        .request("reinterface.open_tools_menu");
    t.step("Read a layout export",
           "\"Open RSX Layout Export...\" reads a text file made by RSX, a program that looks inside game files. The "
           "file lists the arguments of 1 interface piece. This step uses a practice file, and the tool only reads it.")
        .open("reinterface.open_tools_menu")
        .target("reinterface.tools.Open RSX Layout Export...")
        .focus("reinterface.tools")
        .action("Choose Open RSX Layout Export... and pick the file below.")
        .missing("Click Tools at the top left. The entry is in the menu.")
        .path(LAYOUT)
        .on_state("reinterface.report_open")
        .wait_state("reinterface.idle")
        .request("reinterface.load_layout", LAYOUT)
        .wait_state("reinterface.report_open");
    t.step("Read the report",
           "The report opens in its own window and lists what the tool found. \"Copy report\" copies the text to the "
           "clipboard so you can paste it elsewhere. \"Close\" closes the window.")
        .need("reinterface.report_ready", "Read a layout export first. Press Back to return to that step.")
        .open("reinterface.show_report")
        .target("reinterface.report")
        .focus("reinterface.report.copy")
        .focus("reinterface.report.close")
        .action("Read the report, then click Close.")
        .missing("Open Tools and choose Last report...")
        .on_click("reinterface.report.close")
        .press("reinterface.report.close");
    t.step("See it again",
           "\"Last report...\" at the bottom of \"Tools\" shows the newest report again. Most of the other entries "
           "work on game files. The tutorials for the \"Game RUI\" tab explain them.")
        .open("reinterface.open_tools_menu")
        .target("reinterface.tools.last_report")
        .focus("reinterface.tools")
        .action("Choose Last report...")
        .missing("Click Tools at the top left. Last report... is at the bottom of the menu.")
        .on_state("reinterface.report_open")
        .request("reinterface.show_report");
}
} // namespace

#undef PRACTICE
#undef BLANK
#undef PICTURE
#undef LAYOUT
