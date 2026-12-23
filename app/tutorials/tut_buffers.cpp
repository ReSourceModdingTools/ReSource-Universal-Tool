// Buffers tutorials. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/buffers.
// Ids: research/tutorials/drafts/C-buffers-macros.txt.
#include "foundation/ui_tutorial.hpp"

#define SHADER "buffers/example_shaderset.msw"
#define SAVED "buffers/saved_values.uber"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

void begin(Tutorial &t)
{
    t.examples("buffers");
    t.unsaved("buffers.unsaved");
}
Step fields_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("buffers.example_fields", "This step needs the fields of the practice shader to be "
                                                              "loaded.");
}

RSR_TUTORIAL_LESSON("buffers.example_fields", "Load the practice shader")
{
    t.step("Choose the practice shader",
           "RUT compiled this shader from its own code for the tutorial. Whatever you had open comes back when the "
           "tutorial ends.")
        .open("buffers.show", "fields")
        .target("buffers.shader")
        .missing("The Shader field is at the top right of Buffers. Press N if the right side is hidden.")
        .action("Click Do it for me, or paste the path below into Shader.")
        .path(SHADER)
        .on_state("buffers.example_open")
        .wait_state("buffers.idle")
        .request("buffers.load_example");
    t.step("Load its fields", "RUT reads the list of values that the shader uses. This can take a few seconds.")
        .open("buffers.show", "fields")
        .target("kit.button.Load reflected fields")
        .missing("Load reflected fields is at the top right of Buffers, under the Shader and Buffer fields.")
        .action("Click Load reflected fields.")
        .on_state("buffers.example_fields")
        .wait_state("buffers.idle")
        .request("buffers.load_fields")
        .wait_state("buffers.example_fields");
}

RSR_TUTORIAL("buffers.basics", "buffers", "Start here", "What an Uber buffer is and what each part of Buffers does.")
{
    begin(t);
    t.step("What Buffers is for",
           "A shader is a program that runs on the graphics card. Pixel shaders work out the colour of each pixel, "
           "vertex shaders position the points of a model, and compute shaders run general calculations such as "
           "physics. An Uber buffer is the block of numbers a material hands to its shader, such as colour, gloss and "
           "glow strength. Buffers edits those numbers without rebuilding the shader.");
    t.step("Choose a shader",
           "Buffers needs the shader first, because only the shader defines what each number means. The file ends in "
           ".msw. Whatever you had open comes back when the tutorial ends.")
        .open("buffers.show", "fields")
        .target("buffers.shader")
        .missing("The Shader field is at the top right of Buffers. Press N if the right side is hidden.")
        .action("Click Do it for me, or paste the path below into Shader.")
        .path(SHADER)
        .on_state("buffers.example_open")
        .wait_state("buffers.idle")
        .request("buffers.load_example");
    t.step("Load the fields",
           "Reflected means read from the shader itself. RUT looks up the name, type and position of every value in "
           "the buffer. This can take a few seconds.")
        .open("buffers.show", "fields")
        .target("kit.button.Load reflected fields")
        .missing("Load reflected fields is under the Shader and Buffer fields.")
        .action("Click Load reflected fields and wait for the list.")
        .on_state("buffers.example_fields")
        .wait_state("buffers.idle")
        .request("buffers.load_fields")
        .wait_state("buffers.example_fields");
    fields_step(t, "The fields",
                "Each row is 1 field of the shader, which holds a single number or a small group of numbers. The names "
                "were chosen by the author of the shader, so they differ from shader to shader.")
        .open("buffers.show", "fields")
        .target("buffers.fields")
        .missing("The Fields list is on the right, in the Uber buffer fields tab.");
    fields_step(t, "The buffer size",
                "These labels show the number of fields and the size of the buffer in bytes. The game needs exactly "
                "this size, and RUT keeps it whatever you change.")
        .open("buffers.show", "fields")
        .target("buffers.summary")
        .missing("The labels are under the Load reflected fields button.");
    fields_step(t, "The preview",
                "This ball gives a rough idea of tint and gloss. It is not drawn with the real shader, so other fields "
                "may change nothing here even though they work in the game.")
        .target("buffers.preview")
        .missing("The preview is the large area on the left of Buffers.");
    fields_step(t, "Change a number",
                "albedo_tint colours the whole surface. Watch the ball as you change it.")
        .open("buffers.show", "fields")
        .target("buffers.field.albedo_tint")
        .focus("buffers.preview")
        .missing("albedo_tint is in the Fields list on the right.")
        .action("Click the coloured square of albedo_tint and pick a colour.")
        .on_state("buffers.field_edited")
        .request("buffers.set_field", "albedo_tint=0.9, 0.3, 0.2");
    fields_step(t, "Save the result",
                "Output is the path of the file to write, and Export .uber writes it. Nothing is saved until you "
                "export. The tutorial Export a buffer shows how.")
        .open("buffers.show", "fields")
        .target("buffers.output")
        .focus("kit.button.Export .uber")
        .missing("Output is on the right, under the Fields list.");
    t.step("The log and the status bar",
           "The strip at the bottom shows the work in progress and the last message. If something goes wrong, the "
           "reason appears here in red.")
        .target("shaderworkspace.status")
        .missing("The status bar is the thin strip at the bottom of Buffers.");
    t.step("Where to go next",
           "Continue with Edit every kind of field, then Export a buffer. Together they cover everything you need for "
           "normal work.");
}

RSR_TUTORIAL("buffers.edit_fields", "buffers", "Edit every kind of field", "Colours, numbers, switches and groups.")
{
    begin(t);
    fields_step(t, "Colours",
                "A field with a colour in its name has a coloured square. Click the square to open a colour picker. "
                "The numbers beside it are red, green and blue, where 0 is none and 1 is full.")
        .open("buffers.show", "fields")
        .target("buffers.field.albedo_tint")
        .focus("buffers.preview")
        .missing("albedo_tint is in the Fields list on the right.")
        .action("Click the square of albedo_tint and pick a colour.")
        .on_state("buffers.field_edited")
        .request("buffers.set_field", "albedo_tint=0.2, 0.6, 1");
    fields_step(t, "Single numbers",
                "Drag left or right to change a number, or hold Ctrl and click it to type an exact value. Gloss is how "
                "polished a surface is: 0 is dull and 1 is close to a mirror.")
        .open("buffers.show", "fields")
        .target("buffers.field.gloss")
        .focus("buffers.preview")
        .missing("gloss is in the Fields list on the right.")
        .action("Drag gloss to about 0.9.")
        .on_state("buffers.field_edited")
        .request("buffers.set_field", "gloss=0.9");
    fields_step(t, "Switches",
                "A field that is only on or off has a checkbox. This one makes the shader draw stripes. They do not "
                "show in this rough preview.")
        .open("buffers.show", "fields")
        .target("buffers.field.use_stripes")
        .missing("use_stripes is in the Fields list on the right.")
        .action("Click the checkbox of use_stripes.")
        .on_state("buffers.field_edited")
        .request("buffers.set_field", "use_stripes=true");
    fields_step(t, "Groups of numbers",
                "Some fields hold 2 or more numbers separated by commas. uv_tiling sets how often a texture repeats "
                "across and down. Your text is applied only when you press Enter.")
        .open("buffers.show", "fields")
        .target("buffers.field.uv_tiling")
        .missing("uv_tiling is in the Fields list on the right.")
        .action("Click the text of uv_tiling, type 4, 4 and press Enter.")
        .on_state("buffers.field_edited")
        .request("buffers.set_field", "uv_tiling=4, 4");
    fields_step(t, "Keep the same number of values",
                "A field with 3 numbers must keep 3 numbers. If you type too few or too many, the export stops and "
                "tells you which field is wrong.")
        .open("buffers.show", "fields")
        .target("buffers.field.stripe_weights")
        .missing("stripe_weights is in the Fields list on the right.")
        .action("Type 1, 1, 0 in stripe_weights and press Enter.")
        .on_state("buffers.field_edited")
        .request("buffers.set_field", "stripe_weights=1, 1, 0");
    fields_step(t, "Grey fields",
                "Some shaders have fields shown as grey text. RUT cannot edit those safely, so it leaves them as they "
                "are. This practice shader has none.")
        .target("buffers.fields")
        .missing("The Fields list is on the right, in the Uber buffer fields tab.");
    fields_step(t, "Count your changes",
                "The label that ends in edited counts the fields you have changed. The same count is at the end of the "
                "row under the menus.")
        .open("buffers.show", "fields")
        .target("buffers.summary")
        .missing("The labels are under the Load reflected fields button.");
    fields_step(t, "Undo every change",
                "Reset edits discards all your changes and shows the loaded values again. There is no undo for a "
                "single field, so note a value before you change it if you may need it again.")
        .need("buffers.has_edits", "Change any field first.")
        .open("buffers.show", "fields")
        .target("buffers.reset")
        .missing("Reset edits is next to the labels under Load reflected fields. It appears after you change something.")
        .action("Click Reset edits.")
        .on_state("buffers.no_edits")
        .request("buffers.reset_edits");
}
RSR_TUTORIAL_LESSON("buffers.has_edits", "Change a field")
{
    fields_step(t, "Change gloss", "Any change will do.")
        .open("buffers.show", "fields")
        .target("buffers.field.gloss")
        .missing("gloss is in the Fields list on the right.")
        .action("Drag gloss a little.")
        .on_state("buffers.has_edits")
        .request("buffers.set_field", "gloss=0.9");
}

RSR_TUTORIAL("buffers.existing", "buffers", "Start from an existing buffer", "Open values that were saved earlier.")
{
    begin(t);
    fields_step(t, "Shader and Buffer",
                "The Shader field defines what the numbers mean, and the Buffer field supplies the starting values. "
                "Without a Buffer, every field starts at the shader's own default.")
        .open("buffers.show", "fields")
        .target("buffers.buffer")
        .focus("buffers.shader")
        .missing("The Buffer field is at the top right of Buffers, under Shader.");
    fields_step(t, "Choose the saved values",
                "This file was exported from the same shader. It has a blue tint, high gloss and stripes.")
        .open("buffers.show", "fields")
        .target("buffers.buffer")
        .missing("The Buffer field is at the top right of Buffers, under Shader.")
        .action("Click Do it for me, or paste the path below into Buffer.")
        .path(SAVED)
        .on_state("buffers.saved_open")
        .request("buffers.use_saved");
    fields_step(t, "Load again",
                "A new file takes effect only after you load it. Loading discards any changes you have not exported.")
        .need("buffers.saved_open", "Choose the saved values in the previous step first.")
        .open("buffers.show", "fields")
        .target("kit.button.Load reflected fields")
        .focus("buffers.fields")
        .missing("Load reflected fields is under the Shader and Buffer fields.")
        .action("Click Load reflected fields and wait until the numbers change.")
        .on_state("buffers.loaded")
        .wait_state("buffers.idle")
        .request("buffers.load_fields")
        .wait_state("buffers.loaded");
    fields_step(t, "The saved values",
                "The fields now show the values from the file. You can change some of them and export a new version. "
                "The file you started from is never changed.")
        .open("buffers.show", "fields")
        .target("buffers.fields")
        .focus("buffers.preview")
        .missing("The Fields list is on the right, in the Uber buffer fields tab.");
    fields_step(t, "The buffer must fit",
                "A buffer only fits the shader it was made for. If its size is different, loading stops with a message "
                "in the status bar and nothing is changed.")
        .target("shaderworkspace.status")
        .missing("The status bar is the thin strip at the bottom of Buffers.");
    fields_step(t, "Drop files instead",
                "You can also drag files from Windows onto Buffers. A .msw file goes into Shader and a buffer file "
                "goes into Buffer. Then load the fields.")
        .target("buffers.preview")
        .missing("The preview is the large area on the left of Buffers.");
}
RSR_TUTORIAL_LESSON("buffers.saved_open", "Choose the saved values")
{
    fields_step(t, "Choose the saved values", "These values were exported from the practice shader.")
        .open("buffers.show", "fields")
        .target("buffers.buffer")
        .missing("The Buffer field is at the top right of Buffers, under Shader.")
        .action("Click Do it for me, or paste the path below into Buffer.")
        .path(SAVED)
        .on_state("buffers.saved_open")
        .request("buffers.use_saved");
}

RSR_TUTORIAL("buffers.export_file", "buffers", "Export a buffer", "Write your values to a file that a material can use.")
{
    begin(t);
    fields_step(t, "Change something first", "Give the export a value of your own, so that you can recognise it later.")
        .open("buffers.show", "fields")
        .target("buffers.field.gloss")
        .focus("buffers.preview")
        .missing("gloss is in the Fields list on the right.")
        .action("Drag gloss to about 0.8.")
        .on_state("buffers.field_edited")
        .request("buffers.set_field", "gloss=0.8");
    fields_step(t, "Where the file goes",
                "Output is the name and location of the new file. RUT never replaces an existing file, so each export "
                "needs a new name. For this tutorial it points to the practice folder.")
        .open("buffers.show", "fields")
        .target("buffers.output")
        .missing("Output is on the right, under the Fields list.")
        .action("Click Do it for me, or type a path that ends in .uber.")
        .path("buffers/out")
        .on_state("buffers.output_in_practice")
        .request("buffers.use_practice_output");
    fields_step(t, "Export",
                "RUT writes all fields in the exact layout the shader expects. The coloured button at the top right of "
                "Buffers does the same.")
        .need("buffers.output_in_practice", "Set Output to the practice folder in the previous step first.")
        .open("buffers.show", "fields")
        .target("kit.button.Export .uber")
        .focus("shaderworkspace.status")
        .missing("Export .uber is on the right, at the end of the Uber buffer fields tab.")
        .action("Click Export .uber and wait until it is done.")
        .on_state("buffers.exported");
    fields_step(t, "Find your file",
                "The new file is at the path in Output. The Log tab holds the messages of the run, and the status bar "
                "shows the last one.")
        .open("buffers.show", "fields")
        .target("buffers.output")
        .focus("shaderworkspace.log")
        .missing("Output is on the right, under the Fields list.");
    t.step("Use the file",
           "A material uses 1 shader and 1 Uber buffer. In ReDesign, choose this file for a material that uses the "
           "same shader. This one is only for practice, because its shader does not come from the game.")
        .target("shell.ribbon.redesign")
        .missing("ReDesign is in the row of modules at the top of RUT.");
}
RSR_TUTORIAL_LESSON("buffers.output_in_practice", "Set the practice output")
{
    fields_step(t, "Set Output", "The new file goes into the tutorial's practice folder.")
        .open("buffers.show", "fields")
        .target("buffers.output")
        .missing("Output is on the right, under the Fields list.")
        .action("Click Do it for me.")
        .on_state("buffers.output_in_practice")
        .request("buffers.use_practice_output");
}

RSR_TUTORIAL("buffers.use_preview", "buffers", "Use the preview", "Turn the preview, move its light and change its shape.")
{
    begin(t);
    fields_step(t, "Turn the preview",
                "Hold the left mouse button and drag to turn the ball. Use the mouse wheel to move closer or further "
                "away.")
        .open("buffers.show", "fields")
        .target("buffers.preview")
        .missing("The preview is the large area on the left of Buffers.")
        .action("Turn the ball, then press Next.");
    fields_step(t, "Sphere or Cube",
                "A cube shows flat sides and corners, and a sphere shows round surfaces. The button names the shape in "
                "use.")
        .target("buffers.view.shape")
        .focus("buffers.preview")
        .missing("The button is at the top right of the preview.")
        .action("Click the button.")
        .on_state("shaderworkspace.shape_switched")
        .request("shaderworkspace.view", "shape");
    fields_step(t, "Studio or Flat",
                "Studio light shows shape and gloss. Flat shows the plain colours without light or shadow, which is "
                "best for checking a tint.")
        .target("buffers.view.lighting")
        .focus("buffers.preview")
        .missing("The button is at the top right of the preview, after the shape button.")
        .action("Click the button.")
        .on_state("shaderworkspace.lighting_switched")
        .request("shaderworkspace.view", "lighting");
    fields_step(t, "The floor grid",
                "The grid shows where the ground is, so you can tell up from down. Turn it off for a clean picture.")
        .target("buffers.view.grid")
        .focus("buffers.preview")
        .missing("The grid button is in the top right corner of the preview.")
        .action("Click the button.")
        .on_click()
        .press("buffers.view.grid");
    fields_step(t, "Turn in steps",
                "The eye button turns the view by 30 degrees each time. The O key does the same.")
        .target("buffers.view.orbit")
        .focus("buffers.preview")
        .missing("The eye button is at the left edge of the preview.")
        .action("Click the button.")
        .on_click()
        .press("buffers.view.orbit");
    fields_step(t, "Move the light",
                "The sun button turns the light by 30 degrees and switches to studio light. The L key does the same.")
        .target("buffers.view.light")
        .focus("buffers.preview")
        .missing("The sun button is at the left edge of the preview, under the eye.")
        .action("Click the button.")
        .on_click()
        .press("buffers.view.light");
    fields_step(t, "Reset the view",
                "This button resets the view and the light if you have turned them too far. The Home key does the same.")
        .target("buffers.view.frame")
        .focus("buffers.preview")
        .missing("The button is at the left edge of the preview, under the sun.")
        .action("Click the button.")
        .on_click()
        .press("buffers.view.frame");
    fields_step(t, "Material preview",
                "This button gathers the same choices in 1 list: Sphere, Cube, Flat lighting and Floor grid. It is "
                "shown only when the preview is wide enough.")
        .target("kit.button.Material preview")
        .focus("buffers.preview")
        .missing("The preview is too narrow for this button. Make the window wider, or use the separate buttons.");
    fields_step(t, "View",
                "View, next to Material preview, hides or shows the right side, like the N key. In a narrow window it "
                "is replaced by a small button that opens the Uber buffer fields.")
        .target("buffers.view.side")
        .focus("kit.icon_button.fields")
        .missing("View is at the top left of a wide preview. In a narrow window, use the small button there.");
    fields_step(t, "Cube preview",
                "Cube preview in the View menu also switches the shape. A check mark means that the cube is shown.")
        .target("kit.header_menu.View")
        .focus("buffers.menu.cube")
        .focus("buffers.preview")
        .missing("The View menu is at the top of Buffers.")
        .action("Open View and click Cube preview.")
        .on_click("buffers.menu.cube")
        .press("kit.header_menu.View")
        .wait(0.5f)
        .press("buffers.menu.cube");
}

RSR_TUTORIAL("buffers.window", "buffers", "Arrange the window", "Show and hide panels, use the menus and the log, and "
                                                                "find any command.")
{
    begin(t);
    fields_step(t, "Hide the right side",
                "Press N, or use View, Properties, when you want a larger preview.")
        .open("buffers.show", "fields")
        .target("kit.header_menu.View")
        .focus("buffers.menu.properties")
        .missing("The View menu is at the top of Buffers.")
        .action("Press N.")
        .on_state("buffers.side_hidden")
        .request("buffers.hide");
    fields_step(t, "Show it again", "The same key brings the right side back.")
        .target("kit.header_menu.View")
        .missing("The View menu is at the top of Buffers.")
        .action("Press N again.")
        .on_state("buffers.side_shown")
        .request("buffers.show", "fields");
    fields_step(t, "The Log tab",
                "The log lists what RUT did, line by line. If you ask someone for help, copy it with the button next "
                "to Open report. Open report and Open output folder belong to RePort batches, so they are often grey.")
        .open("buffers.show", "fields")
        .target("shaderworkspace.log")
        .missing("Log is at the left end of the status bar at the bottom.")
        .action("Click Log in the status bar.")
        .on_state("buffers.tab_log")
        .press("shaderworkspace.log");
    fields_step(t, "Find any command",
                "Click Search commands and settings, or press F3 or Ctrl F. Type a few letters, such as export, and "
                "press Enter. The same search is in the Help menu.")
        .target("buffers.search")
        .focus("kit.header_menu.Help")
        .missing("The search field is in the row under the menus. It is hidden when the window is narrow.");
    fields_step(t, "The RUT menus",
                "View, Application menus and ribbon shows or hides the menus and the row of modules at the top of RUT.")
        .target("kit.header_menu.View")
        .focus("buffers.menu.shell")
        .missing("The View menu is at the top of Buffers.");
    fields_step(t, "Batch items in the File menu",
                "Open batch..., Save batch as... and Load example batch do not affect your buffer. A batch is a list "
                "of shaders to convert, and it belongs to the Shaders page of RePort.")
        .target("kit.header_menu.File")
        .focus("buffers.menu.open_batch")
        .focus("buffers.menu.save_batch")
        .focus("buffers.menu.example_batch")
        .missing("The File menu is at the top left of Buffers.");
    fields_step(t, "Convert shader file...",
                "This item converts a whole shader from TF|2 to Apex Season 3. Buffers does not have the settings for "
                "it, so start the conversion from the Shaders page of RePort instead.")
        .target("kit.header_menu.File")
        .focus("buffers.menu.convert")
        .focus("shell.ribbon.report")
        .missing("Convert shader file... is in the File menu.");
    fields_step(t, "Batch results",
                "Open output folder and Open batch report in this menu show the result of a shader batch from RePort. "
                "They stay grey until a batch has run. Your own buffer is at the path in Output.")
        .target("kit.header_menu.File")
        .focus("buffers.menu.output")
        .focus("buffers.menu.report")
        .missing("The File menu is at the top left of Buffers.");
    fields_step(t, "The Help menu",
                "Help lists the keys. The list is shared with RePort, so not every line applies here: in Buffers, "
                "dragging turns the ball, F does nothing, and Shift B has no jobs to show.")
        .target("kit.header_menu.Help")
        .missing("The Help menu is at the top of Buffers, after View.")
        .action("Click Help to read the list.")
        .on_click()
        .press("kit.header_menu.Help");
    fields_step(t, "RePackage ready",
                "This label shows whether RUT found the tool that packs files for the game. You do not need it to edit "
                "or export a buffer, so RePackage not found only matters when you pack.")
        .target("shaderworkspace.status")
        .missing("The label is at the right end of the status bar at the bottom.");
    fields_step(t, "Go to another module",
                "The name ReShader, to the left of File, opens a list of all RUT modules. Pick a name to go there. "
                "Your buffer stays open.")
        .target("kit.header_menu.File")
        .missing("The list is at the top left of Buffers, before File.");
    fields_step(t, "Switch to ReShader and back",
                "Shaders opens ReShader, where shaders are built. The same switch is in the same place there, so you "
                "can come back the same way.")
        .target("kit.segment.workspace.Shaders")
        .missing("The switch with Shaders and Uber buffer is at the left of the row under the menus.");
}
} // namespace
