// Tutorials of the Parameters tab of ReShader (page and ids of the old Buffers module). Contract:
// research/tutorials/API.md. Example sources: app/tutorials/examples/buffers.
#include "foundation/ui_tutorial.hpp"

#define SHADER "buffers/example_shaderset.msw"
#define SAVED "buffers/saved_values.uber"
#define LIST_MISSING "The parameters are on the right of the Parameters tab. Press N if the right side is hidden."
#define FILES_MISSING "Click Open parameters at the top right of the Parameters tab to show the files."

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
    return t.step(title, body).need("buffers.example_fields", "This step needs the parameters of the practice shader to "
                                                              "be open.");
}
void open_step(Tutorial &t)
{
    t.step("Open the practice shader",
           "RUT compiled this shader set from its own code for the tutorial. Its parameters are read as soon as you "
           "choose it, which can take a few seconds. Whatever you had open comes back when the tutorial ends.")
        .open("buffers.show", "files")
        .target("buffers.shader")
        .focus("buffers.open")
        .missing(FILES_MISSING)
        .action("Click Do it for me, or click Open parameters and paste the path below into the shader set.")
        .path(SHADER)
        .on_state("buffers.example_fields")
        .wait_state("buffers.idle")
        .request("buffers.load_example")
        .request("buffers.load_fields")
        .wait_state("buffers.example_fields");
}

RSR_TUTORIAL_LESSON("buffers.example_fields", "Open the practice shader")
{
    open_step(t);
}

RSR_TUTORIAL("buffers.basics", "buffers", "Change the parameters of a material",
             "What parameters are, and what each part of the Parameters tab does.")
{
    begin(t);
    t.step("What the Parameters tab is for",
           "Parameters are the values a material gives to its shader, such as albedo tint, gloss and emissive "
           "strength. The game stores them in the uber buffer of the material, a .uber file. The Parameters tab "
           "changes these values without compiling the shader again.")
        .target("reshader.tab.parameters")
        .missing("The tabs Material, Parameters and Convert are at the top of ReShader.");
    open_step(t);
    fields_step(t, "The parameters",
                "Each row is 1 parameter. Known parameters are grouped by what they change. Point at a name to read the "
                "name the shader gives it.")
        .open("buffers.show", "fields")
        .target("buffers.fields")
        .missing(LIST_MISSING);
    fields_step(t, "The preview",
                "The preview shows every change at once. A shader set that does not come from the game shows its tint "
                "and gloss only, because the rest needs the game's textures.")
        .target("buffers.preview")
        .missing("The preview is the large area on the left of the Parameters tab.");
    fields_step(t, "Change a colour",
                "albedo_tint colours the whole surface. Watch the preview as you change it.")
        .open("buffers.show", "fields")
        .target("buffers.field.albedo_tint")
        .focus("buffers.preview")
        .missing(LIST_MISSING)
        .action("Click the colour of albedo_tint and pick another one.")
        .on_state("buffers.field_edited")
        .request("buffers.set_field", "albedo_tint=0.9, 0.3, 0.2");
    fields_step(t, "Modified parameters",
                "The name of a modified parameter turns gold and gets a line under it. The number of changes is at the "
                "top of the list and in the bar at the bottom.")
        .open("buffers.show", "fields")
        .target("buffers.field.albedo_tint")
        .focus("reshader.status")
        .missing(LIST_MISSING);
    fields_step(t, "Save the result",
                "Save parameters writes a new .uber file for the material. Nothing is saved before that. The tutorial "
                "Save parameters shows how.")
        .open("buffers.show", "fields")
        .target("buffers.save")
        .missing("Save parameters is at the top right of the Parameters tab.");
}

RSR_TUTORIAL("buffers.edit_fields", "buffers", "Edit every kind of parameter", "Colours, numbers, switches and groups.")
{
    begin(t);
    fields_step(t, "Colours",
                "A colour opens a colour picker. Its numbers are red, green and blue, where 0 is none and 1 is full. "
                "Emissive colours can go above 1.")
        .open("buffers.show", "fields")
        .target("buffers.field.albedo_tint")
        .focus("buffers.preview")
        .missing(LIST_MISSING)
        .action("Click the colour of albedo_tint and pick another one.")
        .on_state("buffers.field_edited")
        .request("buffers.set_field", "albedo_tint=0.2, 0.6, 1");
    fields_step(t, "Single numbers",
                "Drag the slider, or hold Ctrl and click the number beside it to type an exact value. The number can go "
                "past the ends of the slider. Gloss is how polished a surface is: 0 is dull and 1 is close to a mirror.")
        .open("buffers.show", "fields")
        .target("buffers.field.gloss")
        .focus("buffers.preview")
        .missing(LIST_MISSING)
        .action("Drag gloss to about 0.9.")
        .on_state("buffers.field_edited")
        .request("buffers.set_field", "gloss=0.9");
    fields_step(t, "Switches", "A parameter that is only on or off has a switch. This one makes the shader draw stripes.")
        .open("buffers.show", "fields")
        .target("buffers.field.use_stripes")
        .missing(LIST_MISSING)
        .action("Click the switch of use_stripes.")
        .on_state("buffers.field_edited")
        .request("buffers.set_field", "use_stripes=true");
    fields_step(t, "Groups of numbers",
                "Some parameters hold 2 to 4 numbers, each in its own box. uv_tiling sets how often a texture repeats "
                "across and down.")
        .open("buffers.show", "fields")
        .target("buffers.field.uv_tiling")
        .missing(LIST_MISSING)
        .action("Set both numbers of uv_tiling to 4.")
        .on_state("buffers.field_edited")
        .request("buffers.set_field", "uv_tiling=4, 4");
    fields_step(t, "Grey parameters",
                "Some shaders have parameters shown as grey text. RUT cannot edit those safely, so it leaves them as "
                "they are. This practice shader has none.")
        .open("buffers.show", "fields")
        .target("buffers.fields")
        .missing(LIST_MISSING);
    fields_step(t, "Reset 1 parameter",
                "Right click a modified parameter and choose Reset to the value in the file. The other changes stay.")
        .open("buffers.show", "fields")
        .target("buffers.field.gloss")
        .missing(LIST_MISSING);
    fields_step(t, "Reset all", "Reset all discards every change and shows the values of the file again.")
        .need("buffers.has_edits", "Change any parameter first.")
        .open("buffers.show", "fields")
        .target("buffers.reset")
        .missing("Reset all is at the top of the list. It appears after you change something.")
        .action("Click Reset all.")
        .on_state("buffers.no_edits")
        .request("buffers.reset_edits");
}
RSR_TUTORIAL_LESSON("buffers.has_edits", "Change a parameter")
{
    fields_step(t, "Change gloss", "Any change will do.")
        .open("buffers.show", "fields")
        .target("buffers.field.gloss")
        .missing(LIST_MISSING)
        .action("Drag gloss a little.")
        .on_state("buffers.has_edits")
        .request("buffers.set_field", "gloss=0.9");
}

RSR_TUTORIAL("buffers.existing", "buffers", "Start from a saved .uber file", "Open values that were saved earlier.")
{
    begin(t);
    fields_step(t, "2 files",
                "The shader set defines what the values mean, and the .uber file supplies them. Without a .uber file, "
                "every parameter starts at the default of the shader.")
        .open("buffers.show", "fields")
        .target("buffers.open")
        .missing("Open parameters is at the top right of the Parameters tab.")
        .action("Click Open parameters.")
        .on_click()
        .press("buffers.open");
    fields_step(t, "Choose the saved values",
                "This file was saved from the same shader. It has a blue tint, high gloss and stripes. The new values "
                "show as soon as it is read, and changes you have not saved are discarded.")
        .open("buffers.show", "files")
        .target("buffers.buffer")
        .focus("buffers.fields")
        .missing(FILES_MISSING)
        .action("Click Do it for me, or paste the path below into the uber buffer.")
        .path(SAVED)
        .on_state("buffers.loaded")
        .request("buffers.use_saved")
        .wait_state("buffers.loaded");
    fields_step(t, "The saved values",
                "You can change some of them and save a new file. The file you started from is never changed.")
        .open("buffers.show", "fields")
        .target("buffers.fields")
        .focus("buffers.preview")
        .missing(LIST_MISSING);
    fields_step(t, "The file must fit",
                "A .uber file only fits the shader it was made for. If its size is different, the bar at the bottom says "
                "so and nothing is changed.")
        .target("reshader.status")
        .missing("The status bar is the thin strip at the bottom of ReShader.");
    fields_step(t, "Drop files instead",
                "You can also drag files from Windows onto the Parameters tab: a .msw file is the shader set, and a "
                ".uber file holds the values.")
        .target("buffers.preview")
        .missing("The preview is the large area on the left of the Parameters tab.");
}

RSR_TUTORIAL("buffers.export_file", "buffers", "Save parameters", "Write your values to a file that a material can use.")
{
    begin(t);
    fields_step(t, "Change something first", "Give the file a value of your own, so that you can recognise it later.")
        .open("buffers.show", "fields")
        .target("buffers.field.gloss")
        .focus("buffers.preview")
        .missing(LIST_MISSING)
        .action("Drag gloss to about 0.8.")
        .on_state("buffers.field_edited")
        .request("buffers.set_field", "gloss=0.8");
    fields_step(t, "Where the file goes",
                "Save parameters asks where to save. Shader details holds the same path, together with the size of the "
                "buffer and the log. For this tutorial it points to the practice folder.")
        .open("buffers.show", "details")
        .target("buffers.output")
        .missing("The path is under Shader details, above the parameters.")
        .action("Click Do it for me, or type a path that ends in .uber.")
        .path("buffers/out")
        .on_state("buffers.output_in_practice")
        .request("buffers.use_practice_output");
    fields_step(t, "Save",
                "RUT writes every parameter in the exact layout the shader expects. The coloured button at the top right "
                "of ReShader does the same.")
        .need("buffers.output_in_practice", "Set the path to the practice folder in the previous step first.")
        .open("buffers.show", "fields")
        .target("buffers.save")
        .focus("reshader.status")
        .missing("Save parameters is at the top right of the Parameters tab.")
        .action("Click Save parameters and wait until it is done.")
        .on_state("buffers.exported");
    t.step("Use the file",
           "A material uses 1 shader set and 1 .uber file. In ReDesign, choose this file for a material that uses the "
           "same shader. This one is only for practice, because its shader does not come from the game.")
        .target("shell.ribbon.redesign")
        .missing("ReDesign is in the row of modules at the top of RUT.");
}
RSR_TUTORIAL_LESSON("buffers.output_in_practice", "Set the practice path")
{
    fields_step(t, "Set the path", "The new file goes into the tutorial's practice folder.")
        .open("buffers.show", "details")
        .target("buffers.output")
        .missing("The path is under Shader details, above the parameters.")
        .action("Click Do it for me.")
        .on_state("buffers.output_in_practice")
        .request("buffers.use_practice_output");
}

RSR_TUTORIAL("buffers.use_preview", "buffers", "Preview the parameters", "Turn the preview, move its light and change its "
                                                                        "shape.")
{
    begin(t);
    fields_step(t, "Turn the preview",
                "Hold the left mouse button and drag to turn it. Use the mouse wheel to move closer or further away.")
        .open("buffers.show", "fields")
        .target("buffers.preview")
        .missing("The preview is the large area on the left of the Parameters tab.")
        .action("Turn the sphere, then press Next.");
    fields_step(t, "Sphere or cube", "A cube shows flat sides and corners, and a sphere shows round surfaces.")
        .target("reshader.view.shape")
        .focus("buffers.preview")
        .missing("Sphere and Cube are at the top left of the preview.")
        .action("Click the other shape.")
        .on_state("shaderworkspace.shape_switched")
        .request("shaderworkspace.view", "shape");
    fields_step(t, "Studio or flat",
                "Studio light shows shape and gloss. Flat shows the plain colours without light or shadow, which is best "
                "for checking a tint.")
        .target("reshader.view.lighting")
        .focus("buffers.preview")
        .missing("Studio and Flat are at the top left of the preview.")
        .action("Click the other light.")
        .on_state("shaderworkspace.lighting_switched")
        .request("shaderworkspace.view", "lighting");
    fields_step(t, "Move the light", "The L key turns the light by 30 degrees, and the O key turns the view.")
        .target("buffers.preview")
        .missing("The preview is the large area on the left of the Parameters tab.")
        .action("Press L.")
        .on_state("shaderworkspace.light_moved")
        .request("shaderworkspace.view", "light");
    fields_step(t, "Reset the view", "The house button resets the view and the light. The Home key does the same.")
        .target("reshader.view.home")
        .focus("buffers.preview")
        .missing("The house button is at the top right of the preview.")
        .action("Click the button.")
        .on_state("shaderworkspace.view_reset")
        .request("shaderworkspace.view", "frame");
    fields_step(t, "The floor grid", "File, Floor grid shows where the ground is.")
        .target("kit.header_menu.File")
        .focus("buffers.preview")
        .missing("The File menu is at the top left of ReShader.");
}

RSR_TUTORIAL("buffers.window", "buffers", "Find a parameter", "Search, show rarely used parameters and make room.")
{
    begin(t);
    fields_step(t, "Search",
                "Search parameters looks at the names, the groups and the names in the shader. Empty it to see the list "
                "again.")
        .open("buffers.show", "fields")
        .target("buffers.fields")
        .missing(LIST_MISSING);
    fields_step(t, "Rarely used parameters",
                "Game shaders have many parameters. The list starts with the common ones and those you changed. Show "
                "rarely used parameters, under the list, shows all of them. The number beside it says how many show. A "
                "shader without common parameters, such as this one, always shows them all.")
        .open("buffers.show", "fields")
        .target("buffers.fields")
        .missing(LIST_MISSING);
    fields_step(t, "Hide the right side", "The N key hides and shows the right side, when you want a larger preview.")
        .target("buffers.preview")
        .missing("The preview is the large area on the left of the Parameters tab.")
        .action("Press N.")
        .on_state("buffers.side_hidden")
        .request("buffers.hide");
    fields_step(t, "Show it again", "The same key brings the right side back.")
        .target("buffers.preview")
        .missing("The preview is the large area on the left of the Parameters tab.")
        .action("Press N again.")
        .on_state("buffers.side_shown")
        .request("buffers.show", "fields");
    fields_step(t, "The log",
                "Shader details shows the size of the buffer, the path of the saved file and the log. If you ask someone "
                "for help, copy the log.")
        .open("buffers.show", "details")
        .target("buffers.output")
        .missing("Shader details is at the top right of the Parameters tab, above the parameters.");
    fields_step(t, "Back to the shader",
                "The Material tab holds the effects of a shader. The tabs keep what you have open, so you can switch at "
                "any time.")
        .target("reshader.tab.material")
        .missing("The tabs Material, Parameters and Convert are at the top of ReShader.");
}
} // namespace
