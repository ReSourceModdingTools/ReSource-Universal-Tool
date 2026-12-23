// ReShader tutorials. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/reshader.
// Ids: research/tutorials/drafts/C-reshader-macros.txt.
#include "foundation/ui_tutorial.hpp"

#define START "reshader/start.json"
#define LAYERS "reshader/layers.json"
#define LINKS "reshader/links.json"
#define TEXTURE "reshader/texture.json"
#define MOTION "reshader/motion.json"
#define FINISHED "reshader/finished.json"
#define PATTERN "reshader/pattern.png"
#define REFERENCE "reshader/example_reference.msw"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

void begin(Tutorial &t)
{
    t.examples("reshader");
    t.unsaved("reshader.unsaved");
}
// Steps that work on 1 of the practice designs; the lesson of that design opens it when it is not open.
Step start_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("reshader.example.start", "This step uses the empty practice design.");
}
Step layers_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("reshader.example.layers", "This step uses the layers practice design.");
}
Step links_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("reshader.example.links", "This step uses the links practice design.");
}
Step texture_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("reshader.example.texture", "This step uses the texture practice design.");
}
Step motion_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("reshader.example.motion", "This step uses the motion practice design.");
}
Step finished_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("reshader.example.finished", "This step uses the finished practice design.");
}
Step reference_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("reshader.reference_loaded", "This step needs a loaded reference shader.");
}

// ----------------------------------------------------------------------------------------------------------- lessons
void open_lesson(Tutorial &t, const char *file, const char *state)
{
    t.step("Open the practice design",
           "A design is a small file that describes how 1 shader is built. This one was made for the tutorial, so your "
           "own work is not touched. What you had open comes back when the tutorial ends.")
        .target("kit.header_menu.File")
        .missing("The File menu is at the top left of ReShader.")
        .action("Click Do it for me, or choose File, Open design... and pick the file below.")
        .path(file)
        .on_state(state)
        .wait_state("reshader.idle")
        .request("reshader.load_example", file);
}
RSR_TUTORIAL_LESSON("reshader.example.start", "Open the empty practice design")
{
    open_lesson(t, START, "reshader.example.start");
}
RSR_TUTORIAL_LESSON("reshader.example.layers", "Open the layers practice design")
{
    open_lesson(t, LAYERS, "reshader.example.layers");
}
RSR_TUTORIAL_LESSON("reshader.example.links", "Open the links practice design")
{
    open_lesson(t, LINKS, "reshader.example.links");
}
RSR_TUTORIAL_LESSON("reshader.example.texture", "Open the texture practice design")
{
    open_lesson(t, TEXTURE, "reshader.example.texture");
}
RSR_TUTORIAL_LESSON("reshader.example.motion", "Open the motion practice design")
{
    open_lesson(t, MOTION, "reshader.example.motion");
}
RSR_TUTORIAL_LESSON("reshader.example.finished", "Open the finished practice design")
{
    open_lesson(t, FINISHED, "reshader.example.finished");
}
RSR_TUTORIAL_LESSON("reshader.has_family", "Pick a shader family")
{
    t.step("Pick a shader family",
           "A family is the base your shader is built on. It sets the kind of game material the shader is for and the "
           "outputs it has. Every design needs 1 before you can add anything.")
        .target("reshader.family")
        .missing("The Shader family list is in the row under the ReShader menus.")
        .action("Open the list and pick Unlit (skinned).")
        .on_state("reshader.has_family")
        .press("reshader.family")
        .wait(0.5f)
        .press("reshader.family_option.unlit_skinned");
}
RSR_TUTORIAL_LESSON("reshader.reference_loaded", "Load the practice reference")
{
    t.step("Open the finished practice design", "This part needs a design that already has something to draw.")
        .target("kit.header_menu.File")
        .missing("The File menu is at the top left of ReShader.")
        .action("Click Do it for me, or choose File, Open design... and pick the file below.")
        .path(FINISHED)
        .on_state("reshader.example.finished")
        .wait_state("reshader.idle")
        .request("reshader.load_example", FINISHED);
    t.step("Load the practice reference",
           "A reference is an existing shader that shows RUT which inputs the game supplies. RUT reads it once, which "
           "can take a few seconds.")
        .target("reshader.reference")
        .missing("The Reference shader list is in the row under the menus, next to the family.")
        .action("Click Do it for me, or pick Shaderset file... and choose the file below.")
        .path(REFERENCE)
        .on_state("reshader.reference_loaded")
        .request("reshader.load_reference", REFERENCE)
        .wait_state("reshader.reference_loaded");
}

// -------------------------------------------------------------------------------------------------------- start here
RSR_TUTORIAL("reshader.basics", "reshader", "Start here", "What a shader is, and what each part of ReShader does.")
{
    begin(t);
    t.step("What ReShader is",
           "A shader is a program that runs on the graphics card. A vertex shader calculates where each corner of a "
           "model appears, a pixel shader calculates the colour of each pixel the model covers, and a compute shader "
           "does general calculations. ReShader writes the pixel shader for you from ready made blocks.");
    t.step("Open a finished design",
           "It is easier to look around with something on screen. This practice design is an orange surface with a "
           "blue glow. What you had open comes back when the tutorial ends.")
        .open("reshader.show", "all")
        .target("kit.header_menu.File")
        .missing("The File menu is at the top left of ReShader.")
        .action("Click Do it for me, or choose File, Open design... and pick the file below.")
        .path(FINISHED)
        .on_state("reshader.example.finished")
        .wait_state("reshader.idle")
        .request("reshader.load_example", FINISHED);
    finished_step(t, "The preview",
                  "This ball is drawn with your shader. It updates after every change, so you always see the result of "
                  "what you just did.")
        .target("reshader.preview")
        .missing("The preview is the large area in the middle of ReShader.");
    finished_step(t, "The feature library",
                  "A feature is a ready made block of shader code, for example a colour, a texture or a glow. The "
                  "library lists all features in groups. Click one to add it to your shader.")
        .open("reshader.show", "library")
        .target("reshader.library")
        .missing("The library is on the left. Turn it on with View, Feature library.");
    finished_step(t, "The layers",
                  "Every feature you add becomes a layer. The list shows the layers in the order they run. This design "
                  "has 3: a colour, a gradient mask and an emission, which is a glow.")
        .open("reshader.show", "properties")
        .target("reshader.properties")
        .focus("kit.section.Layers")
        .missing("The layers are on the right. Turn them on with View, Layers and properties.");
    finished_step(t, "The surface outputs",
                  "Layers only calculate values. A surface output is where a value is applied to the surface. Here "
                  "albedo, the base colour, comes from the Color layer, and emissive, the glow, comes from the "
                  "Emission layer.")
        .open("reshader.show", "properties")
        .target("reshader.output.albedo")
        .focus("reshader.output.ao")
        .focus("reshader.output.emissive")
        .missing("Surface outputs are on the right, under the layer list.");
    finished_step(t, "Layer settings",
                  "Click a layer to see its settings at the bottom of the right side. Each kind of layer has its own "
                  "settings.")
        .open("reshader.show", "properties")
        .target("reshader.layer.emissive")
        .focus("reshader.properties")
        .missing("The Emission layer is in the Layers list on the right.")
        .action("Click the Emission layer.")
        .on_click()
        .press("reshader.layer.emissive");
    finished_step(t, "Change something",
                  "Intensity sets how strong the glow is. 0 turns it off, and higher numbers make it brighter. Watch "
                  "the ball while you change it.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.param.intensity")
        .focus("reshader.preview")
        .missing("Intensity is on the right, under the layer list, while the Emission layer is selected.")
        .action("Drag Intensity to about 3.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "intensity=3");
    finished_step(t, "Code and reports",
                  "The lower part shows the code that ReShader writes for you and, later, the results of building it. "
                  "Reading it is a good way to learn, but it is optional.")
        .open("reshader.show", "code")
        .target("reshader.code")
        .missing("This part is under the preview. Turn it on with View, Code and reports.");
    finished_step(t, "The top row",
                  "This row holds the shader family, the reference shader, which you need for building, and the name "
                  "of your shader.")
        .target("reshader.family")
        .focus("reshader.reference")
        .focus("reshader.name")
        .missing("The row is directly under the File, Build, View and Help menus.");
    finished_step(t, "The state of your shader",
                  "This label shows how far you are. Preview only means that you can design and look at the shader, "
                  "but cannot build it yet, because no reference shader is chosen.")
        .target("reshader.state")
        .missing("The label is at the end of the row under the menus.");
    finished_step(t, "The status bar",
                  "The bar at the bottom shows what is running, the first error, or a short tip. Look here to see "
                  "whether something is still working.")
        .target("reshader.status")
        .missing("The status bar is the thin strip at the bottom of ReShader.");
    t.step("Where to go next",
           "Continue with the tutorial Your first shader. It builds a shader from an empty design in a few minutes. "
           "The others each teach 1 tool and can be done in any order.");
}

// ------------------------------------------------------------------------------------------------------ first shader
RSR_TUTORIAL("reshader.first_shader", "reshader", "Your first shader",
             "Build a coloured, glowing surface from an empty design.")
{
    begin(t);
    t.step("Start empty",
           "You will build a shader from an empty design. The practice file is inside the tutorial folder, so nothing "
           "you do here changes your own work.")
        .open("reshader.show", "all")
        .target("kit.header_menu.File")
        .missing("The File menu is at the top left of ReShader.")
        .action("Click Do it for me, or choose File, Open design... and pick the file below.")
        .path(START)
        .on_state("reshader.example.start")
        .wait_state("reshader.idle")
        .request("reshader.load_example", START);
    start_step(t, "Pick a family",
               "The family sets the kind of game material. Unlit means that lights in the game do not affect the "
               "surface, so it always shows its own colour. Skinned means that it is for models that move with bones.")
        .target("reshader.family")
        .focus("reshader.preview")
        .missing("The Shader family list is in the row under the menus.")
        .action("Open Shader family and pick Unlit (skinned).")
        .on_state("reshader.has_family")
        .press("reshader.family")
        .wait(0.5f)
        .press("reshader.family_option.unlit_skinned");
    start_step(t, "Name it",
               "RUT uses this name for the files it writes later. It can contain small letters, digits and _, and it "
               "must start with a letter. Capital letters are changed to small ones automatically.")
        .target("reshader.name")
        .missing("The name field is in the row under the menus, after the reference list.")
        .action("Type my_glow and press Enter.")
        .on_state("reshader.changed")
        .request("reshader.set_name", "my_glow");
    start_step(t, "Add a colour",
               "Color gives 1 fixed colour. It is in the Color group of the library. Click it to add it as the first "
               "layer.")
        .need("reshader.has_family", "Pick a shader family first.")
        .open("reshader.show", "library")
        .target("reshader.feature.color")
        .missing("Color is in the library on the left, in the group Color. If the group is closed, click its name, and "
                 "empty the Filter field.")
        .action("Click Color.")
        .on_state("reshader.has_layers")
        .press("reshader.feature.color");
    start_step(t, "Send the colour to the surface",
               "The layer exists, but nothing uses it yet. Albedo is the base colour of a surface. Pick color.rgb, the "
               "red, green and blue values of the Color layer.")
        .need("reshader.has_layers", "Add the Color feature first.")
        .open("reshader.show", "properties")
        .target("reshader.output.albedo")
        .focus("reshader.preview")
        .missing("Albedo is on the right, under Surface outputs.")
        .action("Open albedo and pick color.rgb.")
        .on_state("reshader.output_bound")
        .press("reshader.output.albedo")
        .wait(0.5f)
        .press("reshader.link_option.color.rgb");
    start_step(t, "Choose your colour",
               "Click the square to open a colour picker. The numbers next to it are red, green, blue and alpha, where "
               "0 is none and 1 is full.")
        .open("reshader.select_layer", "color")
        .target("reshader.param.color")
        .focus("reshader.preview")
        .missing("Color is at the bottom right while the Color layer is selected.")
        .action("Click the square and pick any colour.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "color=0.95,0.35,0.08,1");
    start_step(t, "Add a glow",
               "Emission makes the surface look as if it gives off light. Its result has the same name as the emissive "
               "output, so ReShader connects the 2 for you.")
        .need("reshader.has_family", "Pick a shader family first.")
        .open("reshader.show", "library")
        .target("reshader.feature.emissive")
        .focus("reshader.output.emissive")
        .missing("Emission is in the library on the left, in the group Emissive. Empty the Filter field if you do not "
                 "see it.")
        .action("Click Emission.")
        .on_state("reshader.changed")
        .press("reshader.feature.emissive");
    start_step(t, "Connected for you",
               "The color input of the new layer was connected to color.rgb automatically, because that is the nearest "
               "earlier colour. The glow therefore has your colour. It is added on top of the base colour, which makes "
               "the ball brighter.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.input.color")
        .focus("reshader.preview")
        .missing("The color input is at the bottom right while the Emission layer is selected.");
    start_step(t, "Make the glow softer",
               "Intensity multiplies the colour of the glow. A low number keeps the base colour visible.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.param.intensity")
        .focus("reshader.preview")
        .missing("Intensity is at the bottom right while the Emission layer is selected.")
        .action("Drag Intensity to about 0.2.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "intensity=0.2");
    start_step(t, "Save your design",
               "Saving stores the design so that you can open it again later. It does not make a file for the game "
               "yet. Here it goes into the practice file, not into your own folders.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.save")
        .missing("The File menu is at the top left of ReShader.")
        .action("Open File and click Save design, or press Ctrl and S.")
        .on_state("reshader.saved");
    t.step("You made a shader",
           "You picked a family, added layers and connected them to the surface. Everything else in ReShader builds on "
           "these 3 steps.");
}

// ------------------------------------------------------------------------------------------------------- the library
RSR_TUTORIAL("reshader.find_features", "reshader", "Find features", "Search the library and learn what each group is for.")
{
    begin(t);
    start_step(t, "The groups",
               "Features are sorted into groups such as Color, Mask, Texture, UV and Animation. The number next to a "
               "group shows how many features it holds. Click the group name to close or open it.")
        .open("reshader.show", "library")
        .target("reshader.library")
        .missing("The library is on the left. Turn it on with View, Feature library.");
    start_step(t, "Grey entries",
               "Without a family the entries are grey, because ReShader does not know yet what kind of shader you are "
               "making. Point at any entry to read what it does.")
        .target("reshader.family")
        .focus("reshader.library")
        .missing("The Shader family list is in the row under the menus.")
        .action("Open Shader family and pick any entry.")
        .on_state("reshader.has_family")
        .press("reshader.family")
        .wait(0.5f)
        .press("reshader.family_option.unlit_skinned");
    start_step(t, "Search",
               "Filter searches the name, the group and the description. You can type what you want to do, even if you "
               "do not know the name.")
        .open("reshader.show", "library")
        .target("kit.search.##feature-filter")
        .focus("reshader.library")
        .missing("Filter is at the top of the library on the left.")
        .action("Type mask.")
        .on_edit()
        .type("kit.search.##feature-filter", "mask");
    start_step(t, "What a mask is",
               "A mask is 1 number for each point of the surface: 0 means none, 1 means full, and values between give "
               "a soft edge. Masks decide where something appears, for example where a glow is visible.")
        .target("reshader.feature.mask_gradient")
        .focus("reshader.feature.mask_threshold")
        .missing("Gradient mask is in the group Mask. Empty the Filter field if you do not see it.");
    start_step(t, "Clear the search",
               "Empty the field to see every feature again. If a feature seems to be missing, check this field first.")
        .target("kit.search.##feature-filter")
        .missing("Filter is at the top of the library on the left.")
        .action("Empty the Filter field.")
        .on_state("reshader.filter_empty")
        .request("reshader.clear_filter");
    start_step(t, "Colour features",
               "Color gives 1 colour. Tint multiplies a colour by another one. Color adjust changes brightness, "
               "contrast and saturation, which is how colourful it is.")
        .target("reshader.feature.color")
        .focus("reshader.feature.tint")
        .focus("reshader.feature.adjust")
        .missing("These are in the group Color of the library.");
    start_step(t, "Texture and UV features",
               "A texture is an image that the shader reads. UV is a pair of numbers that says which part of the image "
               "each point of the surface shows. UV transform scales, rotates and moves the image, and UV scroll keeps "
               "it moving.")
        .target("reshader.feature.texture_sample")
        .focus("reshader.feature.uv_transform")
        .focus("reshader.feature.uv_scroll")
        .missing("These are in the groups Texture and UV of the library.");
    start_step(t, "Effects and animation",
               "Fresnel is weak where the surface faces you and strong at the edges, where it turns away. Wave is a "
               "number that rises and falls over time. Both are mostly used to control other layers.")
        .target("reshader.feature.fresnel")
        .focus("reshader.feature.time_wave")
        .missing("These are in the groups Effects and Animation of the library.");
    start_step(t, "Where a new layer goes",
               "A new layer is placed directly after the selected one. Its inputs are connected to the nearest earlier "
               "layer that gives the same kind of value.")
        .open("reshader.show", "all")
        .target("reshader.feature.color")
        .focus("reshader.properties")
        .missing("Color is in the library on the left, in the group Color.")
        .action("Click Color.")
        .on_state("reshader.has_layers")
        .press("reshader.feature.color");
    start_step(t, "Reload the library",
               "File, Reload feature library reads the features from disk again. You only need it after adding or "
               "editing feature files yourself in engine/res/designer/shader_features.")
        .target("kit.header_menu.File")
        .missing("The File menu is at the top left of ReShader.");
}

// ------------------------------------------------------------------------------------------------------------ layers
RSR_TUTORIAL("reshader.work_layers", "reshader", "Work with layers", "Select, switch off, blend, reorder and remove "
                                                                     "layers.")
{
    begin(t);
    layers_step(t, "A chain of layers",
                "This design has 4 layers. Color gives an orange, Tint and then Color adjust change it, and Surface "
                "values holds a few fixed numbers.")
        .open("reshader.show", "properties")
        .target("reshader.properties")
        .focus("reshader.preview")
        .missing("The layers are on the right. Turn them on with View, Layers and properties.");
    layers_step(t, "Select a layer",
                "The selected layer is highlighted, and its settings are shown below. New features are placed after it.")
        .target("reshader.layer.tint")
        .missing("Tint is in the Layers list on the right.")
        .action("Click Tint.")
        .on_click()
        .press("reshader.layer.tint");
    layers_step(t, "Switch a layer off",
                "The checkbox switches a layer off without losing its settings. A layer that is off passes on the "
                "value it received. Use this to see what a layer contributes.")
        .target("reshader.layer_on.tint")
        .focus("reshader.preview")
        .missing("The checkbox is in front of Tint in the Layers list.")
        .action("Clear the checkbox in front of Tint.")
        .on_state("reshader.layer_off")
        .press("reshader.layer_on.tint");
    layers_step(t, "Switch it on again", "You can compare the ball with and without the layer as often as you like.")
        .target("reshader.layer_on.tint")
        .focus("reshader.preview")
        .missing("The checkbox is in front of Tint in the Layers list.")
        .action("Tick the checkbox again.")
        .on_state("reshader.layers_all_on")
        .press("reshader.layer_on.tint");
    layers_step(t, "Blend modes",
                "A blend mode is the rule for combining the result of a layer with the value it received. Normal "
                "replaces the value, multiply darkens it and screen brightens it.")
        .target("reshader.layer_blend.tint")
        .focus("reshader.preview")
        .missing("The blend list is next to the name Tint in the Layers list.")
        .action("Open the list next to Tint and pick multiply.")
        .on_state("reshader.has_blend")
        .press("reshader.layer_blend.tint")
        .wait(0.5f)
        .press("reshader.blend_option.multiply");
    layers_step(t, "Blend opacity",
                "A layer with a blend mode gets 1 more setting. Blend opacity sets how much of the blend you see: 0 is "
                "none, 1 is all of it.")
        .open("reshader.select_layer", "tint")
        .target("reshader.blend_opacity")
        .focus("reshader.preview")
        .missing("Blend opacity is under the settings of Tint, at the bottom right. It appears after you pick a blend "
                 "mode.")
        .action("Drag Blend opacity to about 0.5.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "blend_opacity=0.5");
    layers_step(t, "The order matters",
                "A layer can only use results from layers above it. If you move a layer above one it depends on, that "
                "connection no longer works.")
        .target("kit.section.Layers")
        .focus("reshader.properties")
        .missing("The Layers list is at the top right.");
    layers_step(t, "Move a layer",
                "Surface values does not depend on another layer, so it can go anywhere. The arrows move a layer 1 "
                "place at a time.")
        .target("reshader.layer_up.surface_values")
        .focus("kit.section.Layers")
        .missing("The up arrow is at the right end of the Surface values row in the Layers list.")
        .action("Click the up arrow on Surface values.")
        .on_state("reshader.changed")
        .press("reshader.layer_up.surface_values");
    layers_step(t, "Ambient occlusion",
                "Ambient occlusion is the soft darkening in corners and folds, where less light arrives. Surface "
                "values gives 1 number for the whole surface, and it is connected to the ao output. 1 does not darken, "
                "0 darkens fully.")
        .open("reshader.select_layer", "surface_values")
        .target("reshader.param.ao")
        .focus("reshader.preview")
        .missing("Ambient occlusion is at the bottom right while Surface values is selected.")
        .action("Drag Ambient occlusion to about 0.4.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "ao=0.4");
    layers_step(t, "Remove a layer",
                "The bin removes a layer and every connection to it. ReShader has no undo, so if you are not sure, "
                "switch the layer off instead. This is only a practice file, so try it.")
        .target("reshader.layer_remove.surface_values")
        .missing("The bin is at the right end of the Surface values row in the Layers list.")
        .action("Click the bin on Surface values.")
        .on_state("reshader.changed");
    layers_step(t, "The output is free again",
                "The ao output now says Not bound, because its layer is gone. Not bound means that the output uses its "
                "default value.")
        .open("reshader.show", "properties")
        .target("reshader.output.ao")
        .missing("The ao output is on the right, under Surface outputs.");
}

// ------------------------------------------------------------------------------------------------------------ values
RSR_TUTORIAL("reshader.values", "reshader", "Change values exactly",
             "Use sliders, type numbers, pick colours and return to the default.")
{
    begin(t);
    layers_step(t, "Sliders",
                "Values with a useful smallest and largest number are shown as a slider. Saturation is how colourful "
                "something is: 0 is grey, 1 is unchanged.")
        .open("reshader.select_layer", "adjust")
        .target("reshader.param.saturation")
        .focus("reshader.preview")
        .missing("Saturation is at the bottom right while Color adjust is selected.")
        .action("Drag Saturation all the way to the left.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "saturation=0");
    layers_step(t, "Type a number",
                "Hold Ctrl and click a number to type it. Use this when you need an exact value such as 1.5.")
        .open("reshader.select_layer", "adjust")
        .target("reshader.param.contrast")
        .focus("reshader.preview")
        .missing("Contrast is at the bottom right while Color adjust is selected.")
        .action("Hold Ctrl, click Contrast, type 1.5 and press Enter.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "contrast=1.5");
    layers_step(t, "Back to the default",
                "Every value has a default, the number it had when you added the layer. Right click a value to restore "
                "it.")
        .open("reshader.select_layer", "adjust")
        .target("reshader.param.saturation")
        .focus("reshader.preview")
        .missing("Saturation is at the bottom right while Color adjust is selected.")
        .action("Right click Saturation and pick Reset to default.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "saturation");
    layers_step(t, "Colours",
                "Click the square to open a colour picker, or drag the numbers. This tint is a light blue that is "
                "multiplied with the orange.")
        .open("reshader.select_layer", "tint")
        .target("reshader.param.tint")
        .focus("reshader.preview")
        .missing("Tint is at the bottom right while the Tint layer is selected.")
        .action("Change the tint to a green.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "tint=0.5,1,0.5");
    layers_step(t, "Strength",
                "Many features have a Strength. 0 leaves the value as it was, and 1 applies the full effect.")
        .open("reshader.select_layer", "tint")
        .target("reshader.param.strength")
        .focus("reshader.preview")
        .missing("Strength is at the bottom right while the Tint layer is selected.")
        .action("Drag Strength to 1.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "strength=1");
}

// ------------------------------------------------------------------------------------------------------------- links
RSR_TUTORIAL("reshader.connect", "reshader", "Connect layers", "Use the result of 1 layer to control another.")
{
    begin(t);
    links_step(t, "What an input is",
               "An input is a value that a layer receives. Without a connection it uses its default value. In this "
               "design the whole ball glows. You will make only its edge glow.")
        .open("reshader.select_layer", "emissive")
        .target("kit.section.Inputs")
        .focus("reshader.input.mask")
        .focus("reshader.input.color")
        .missing("Inputs are at the bottom right while the Emission layer is selected.");
    links_step(t, "Look at Fresnel",
               "Fresnel compares the direction the surface faces with the direction you look from. The result is near "
               "0 in the middle of the ball and near 1 at its edge.")
        .open("reshader.show", "properties")
        .target("reshader.layer.fresnel")
        .missing("Fresnel is in the Layers list on the right.")
        .action("Click the Fresnel layer.")
        .on_click()
        .press("reshader.layer.fresnel");
    links_step(t, "Connect it to the glow",
               "The mask input of Emission decides where it glows. Pick fresnel.value, the result called value of the "
               "Fresnel layer.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.input.mask")
        .focus("reshader.preview")
        .missing("The mask input is at the bottom right while the Emission layer is selected.")
        .action("Open mask and pick fresnel.value.")
        .on_state("reshader.changed")
        .press("reshader.input.mask")
        .wait(0.5f)
        .press("reshader.link_option.fresnel.value");
    links_step(t, "A rim light",
               "The glow now appears only at the edge of the ball. This is called a rim light and is often used for "
               "shields and highlighted items.")
        .target("reshader.preview")
        .missing("The preview is the large area in the middle of ReShader.");
    links_step(t, "Make the rim thinner",
               "Power sets how fast the effect fades towards the middle. A higher number gives a thinner rim.")
        .open("reshader.select_layer", "fresnel")
        .target("reshader.param.power")
        .focus("reshader.preview")
        .missing("Power is at the bottom right while the Fresnel layer is selected.")
        .action("Drag Power to about 8.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "power=8");
    links_step(t, "Bright and dim entries",
               "In these lists, bright entries give exactly the type of value the input expects. Dim entries are of "
               "another type. A float is 1 number, and a float3 is 3 numbers, such as a colour.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.input.mask")
        .missing("The mask input is at the bottom right while the Emission layer is selected.");
    links_step(t, "A fixed number instead",
               "Constant gives the input a number that you set yourself. A field called Value then appears under the "
               "input. It starts at 0, so the glow disappears.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.input.mask")
        .focus("reshader.preview")
        .missing("The mask input is at the bottom right while the Emission layer is selected.")
        .action("Open mask and pick Constant.")
        .on_state("reshader.has_constant")
        .press("reshader.input.mask")
        .wait(0.5f)
        .press("reshader.link_option.constant");
    links_step(t, "Set the number", "0 is no glow and 1 is the full glow everywhere.")
        .need("reshader.has_constant", "Pick Constant for the mask input first.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.constant.mask")
        .focus("reshader.preview")
        .missing("Value is directly under the mask input at the bottom right.")
        .action("Drag Value to about 0.3.")
        .on_state("reshader.changed")
        .request("reshader.set_constant", "mask=0.3");
    links_step(t, "Remove the connection",
               "Not bound removes the connection. The input returns to its default value, which is 1 for this mask, so "
               "the whole ball glows again.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.input.mask")
        .focus("reshader.preview")
        .missing("The mask input is at the bottom right while the Emission layer is selected.")
        .action("Open mask and pick Not bound.")
        .on_state("reshader.changed")
        .press("reshader.input.mask")
        .wait(0.5f)
        .press("reshader.link_option.not_bound");
}

// ---------------------------------------------------------------------------------------------------------- textures
RSR_TUTORIAL("reshader.textures", "reshader", "Use a texture", "Put an image on the surface and repeat it.")
{
    begin(t);
    texture_step(t, "Texture and UV",
                 "This design has 2 layers. Texture reads an image. UV transform changes which part of the image each "
                 "point shows. No image is chosen yet.")
        .open("reshader.show", "properties")
        .target("kit.section.Layers")
        .focus("reshader.properties")
        .missing("The Layers list is at the top right.");
    texture_step(t, "Choose the image",
                 "A Texture layer has a field called map for the image file. You can type a path, use the folder "
                 "button, or drop a file on ReShader while the layer is selected.")
        .open("reshader.select_layer", "texture_sample")
        .target("reshader.texture.map")
        .focus("reshader.preview")
        .missing("The field map is at the bottom right while the Texture layer is selected.")
        .action("Click Do it for me, or paste the path below into map.")
        .path(PATTERN)
        .on_state("reshader.has_texture")
        .request("reshader.set_texture", PATTERN);
    texture_step(t, "Repeat it",
                 "Scale multiplies the UV numbers. A scale of 4 repeats the image 4 times in that direction, so each "
                 "copy is smaller. The first number is across, the second is down.")
        .open("reshader.select_layer", "uv_transform")
        .target("reshader.param.scale")
        .focus("reshader.preview")
        .missing("Scale is at the bottom right while the UV transform layer is selected.")
        .action("Set both numbers of Scale to 4.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "scale=4,4");
    texture_step(t, "Rotate it", "Rotation turns the image around its middle. The number is in degrees, so 45 is half of "
                               "a right angle.")
        .open("reshader.select_layer", "uv_transform")
        .target("reshader.param.rotation")
        .focus("reshader.preview")
        .missing("Rotation is at the bottom right while the UV transform layer is selected.")
        .action("Drag Rotation to about 45.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "rotation=45");
    texture_step(t, "The connection",
                 "The Texture layer takes its uv input from uv_transform.uv. Without that connection, the scale and "
                 "the rotation would have no effect.")
        .open("reshader.select_layer", "texture_sample")
        .target("reshader.input.uv")
        .missing("The uv input is at the bottom right while the Texture layer is selected.");
    texture_step(t, "Look at a flat side",
                 "A cube has flat sides, so it is easier to judge an image on it than on a ball.")
        .target("kit.segment.mesh.Cube")
        .focus("reshader.preview")
        .missing("Sphere and Cube are at the top left of the preview.")
        .action("Click Cube.")
        .on_state("reshader.cube")
        .press("kit.segment.mesh.Cube");
}

// ---------------------------------------------------------------------------------------------------------- movement
RSR_TUTORIAL("reshader.motion", "reshader", "Make it move", "Make a glow pulse and an image slide.")
{
    begin(t);
    motion_step(t, "What Wave does",
                "Wave gives a number that rises and falls repeatedly. It draws nothing by itself. It becomes useful "
                "when it controls another layer.")
        .open("reshader.select_layer", "time_wave")
        .target("reshader.layer.time_wave")
        .focus("reshader.properties")
        .missing("Wave is in the Layers list on the right.");
    motion_step(t, "Make the glow pulse",
                "Connect the wave to the mask input of Emission. The glow then follows the wave.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.input.mask")
        .focus("reshader.preview")
        .missing("The mask input is at the bottom right while the Emission layer is selected.")
        .action("Open mask and pick time_wave.value.")
        .on_state("reshader.changed")
        .press("reshader.input.mask")
        .wait(0.5f)
        .press("reshader.link_option.time_wave.value");
    motion_step(t, "Speed", "Speed sets how fast the wave repeats. A higher number makes the glow pulse faster.")
        .open("reshader.select_layer", "time_wave")
        .target("reshader.param.speed")
        .focus("reshader.preview")
        .missing("Speed is at the bottom right while the Wave layer is selected.")
        .action("Drag Speed to about 2.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "speed=2");
    motion_step(t, "Minimum and maximum",
                "The wave moves between these 2 numbers. With a minimum above 0, the glow never goes out completely.")
        .open("reshader.select_layer", "time_wave")
        .target("reshader.param.minimum")
        .focus("reshader.param.maximum")
        .focus("reshader.preview")
        .missing("Minimum is at the bottom right while the Wave layer is selected.")
        .action("Drag Minimum to about 0.3.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "minimum=0.3");
    motion_step(t, "The shape of the wave",
                "Sine is smooth, Triangle rises and falls at an even rate, Square jumps between low and high, and "
                "Sawtooth rises steadily and drops at once. Square looks like a warning light.")
        .open("reshader.select_layer", "time_wave")
        .target("reshader.param.wave")
        .focus("reshader.preview")
        .missing("Wave is the last setting at the bottom right while the Wave layer is selected.")
        .action("Open Wave and pick Square.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "wave=2");
    motion_step(t, "Moving images",
                "UV scroll moves an image over time. Add it before a Texture layer to make the image slide. Its Speed "
                "has 2 numbers, across and down.")
        .open("reshader.show", "library")
        .target("reshader.feature.uv_scroll")
        .missing("UV scroll is in the library on the left, in the group UV. Empty the Filter field if you do not see "
                 "it.");
    motion_step(t, "Which families can move",
                "Families with animated in their name can read the game clock. Pick 1 of those when your shader uses "
                "Wave or UV scroll.")
        .target("reshader.family")
        .missing("The Shader family list is in the row under the menus.");
}

// ----------------------------------------------------------------------------------------------------------- preview
RSR_TUTORIAL("reshader.use_preview", "reshader", "Use the preview", "Turn, zoom, light and enlarge the preview.")
{
    begin(t);
    finished_step(t, "Look around",
                  "Hold the left mouse button on the ball and move the mouse to turn the view. Use the mouse wheel to "
                  "move closer or further away.")
        .open("reshader.show", "all")
        .target("reshader.preview")
        .missing("The preview is the large area in the middle of ReShader.")
        .action("Turn the ball, then press Next.");
    finished_step(t, "Ball or cube",
                  "A ball shows how a shader looks on round shapes, and a cube shows it on flat sides and corners.")
        .target("kit.segment.mesh.Cube")
        .focus("reshader.preview")
        .missing("Sphere and Cube are at the top left of the preview.")
        .action("Click Cube.")
        .on_state("reshader.cube")
        .press("kit.segment.mesh.Cube");
    finished_step(t, "Turn in steps", "This button turns the view by 30 degrees each time. The O key does the same.")
        .target("kit.icon_button.orbit")
        .focus("reshader.preview")
        .missing("The button is in the row at the top left of the preview, after Sphere and Cube.")
        .action("Click the button.")
        .on_state("shaderworkspace.turned")
        .request("shaderworkspace.view", "orbit");
    finished_step(t, "Move the sun",
                  "This button turns the light of the preview by 30 degrees. The L key does the same, and so does "
                  "dragging with the right mouse button.")
        .target("kit.icon_button.light")
        .focus("reshader.preview")
        .missing("The button is the first sun in the row at the top left of the preview.")
        .action("Click the button.")
        .on_state("shaderworkspace.light_moved")
        .request("shaderworkspace.view", "light");
    finished_step(t, "Studio or flat light",
                  "Studio light shows the shape. Flat light shows only the base colour, without light, shadow or glow. "
                  "In the game, unlit families are not affected by lights.")
        .target("kit.icon_button.lighting")
        .focus("reshader.preview")
        .missing("The button is the second sun in the row at the top left of the preview.")
        .action("Click the button.")
        .on_state("shaderworkspace.lighting_switched")
        .request("shaderworkspace.view", "lighting");
    finished_step(t, "The floor grid", "The grid shows where the ground is. Turn it off for a clean picture.")
        .target("kit.icon_button.grid")
        .focus("reshader.preview")
        .missing("The grid button is in the row at the top left of the preview.")
        .action("Click the button.")
        .on_state("shaderworkspace.grid_switched")
        .request("shaderworkspace.view", "grid");
    finished_step(t, "Reset the view",
                  "If you lose sight of the ball or turn it too far, this button resets the view and the light. The "
                  "Home key does the same. Double-click the preview to reset only the view.")
        .target("kit.icon_button.frame")
        .focus("reshader.preview")
        .missing("The house button is in the row at the top left of the preview.")
        .action("Click the button.")
        .on_state("shaderworkspace.view_reset")
        .request("shaderworkspace.view", "frame");
    finished_step(t, "Make it large",
                  "This button hides everything except the preview. Click it again, or press Ctrl and Space, to bring "
                  "the rest back.")
        .target("kit.icon_button.maximize")
        .missing("The button is the last one in the row at the top left of the preview.")
        .action("Click the button.")
        .on_state("reshader.maximized")
        .request("shaderworkspace.view", "maximize");
    finished_step(t, "And small again", "Nothing was closed. The other parts were only hidden.")
        .target("kit.icon_button.maximize")
        .missing("The button is the last one in the row at the top left of the preview.")
        .action("Click the button again.")
        .on_state("reshader.not_maximized")
        .request("shaderworkspace.view", "maximize");
    finished_step(t, "When something is wrong",
                  "If the layers do not fit together, a red label with the number of errors appears at the bottom left "
                  "of the preview. Point at it to read the errors, or click it to open Compile output.")
        .target("reshader.preview")
        .missing("The preview is the large area in the middle of ReShader.");
}

// ------------------------------------------------------------------------------------------------------------ window
RSR_TUTORIAL("reshader.window", "reshader", "Arrange the window", "Show and hide parts, and find any command.")
{
    begin(t);
    finished_step(t, "The View menu", "The View menu shows and hides the parts of ReShader. Hide what you do not need "
                                      "to give the preview more room.")
        .open("reshader.show", "all")
        .target("kit.header_menu.View")
        .missing("The View menu is at the top of ReShader, after Build.")
        .action("Click View.")
        .on_click()
        .press("kit.header_menu.View");
    finished_step(t, "Hide the library", "The T key does the same, so you can switch it quickly while you work.")
        .target("kit.header_menu.View")
        .focus("reshader.menu.library")
        .missing("Feature library is in the View menu.")
        .action("Click Feature library in the View menu, or press T.")
        .on_state("reshader.library_hidden")
        .request("reshader.hide", "library");
    finished_step(t, "Bring it back", "Everything in the library is as you left it.")
        .target("kit.header_menu.View")
        .focus("reshader.menu.library")
        .missing("Feature library is in the View menu.")
        .action("Press T, or click Feature library in the View menu.")
        .on_state("reshader.library_shown")
        .request("reshader.show", "library");
    finished_step(t, "Layers and properties", "The N key hides and shows the right side in the same way.")
        .target("reshader.properties")
        .missing("The right side is hidden. Press N to bring it back.");
    finished_step(t, "Hide the code",
                  "Code and reports is the part under the preview. You do not need it while you are only trying out "
                  "layers.")
        .target("kit.header_menu.View")
        .focus("reshader.menu.code")
        .missing("The View menu is at the top of ReShader, after Build.")
        .action("Open View and click Code and reports.")
        .on_state("reshader.code_hidden")
        .request("reshader.hide", "code");
    finished_step(t, "Show the code again", "The same menu item brings it back, on the tab that was open before.")
        .target("kit.header_menu.View")
        .focus("reshader.menu.code")
        .missing("The View menu is at the top of ReShader, after Build.")
        .action("Open View and click Code and reports again.")
        .on_state("reshader.code_shown")
        .request("reshader.show", "code");
    finished_step(t, "Cube preview",
                  "Cube preview in the View menu switches between ball and cube, like Sphere and Cube on the preview. "
                  "A check mark means that the cube is shown.")
        .target("kit.header_menu.View")
        .focus("reshader.menu.cube")
        .focus("reshader.preview")
        .missing("The View menu is at the top of ReShader, after Build.")
        .action("Open View and click Cube preview.")
        .on_click("reshader.menu.cube")
        .press("kit.header_menu.View")
        .wait(0.5f)
        .press("reshader.menu.cube");
    finished_step(t, "Maximize preview",
                  "This hides everything except the preview, so you can judge the look without distraction.")
        .target("kit.header_menu.View")
        .focus("reshader.menu.maximize")
        .missing("The View menu is at the top of ReShader, after Build.")
        .action("Open View and click Maximize preview.")
        .on_state("reshader.maximized")
        .press("kit.header_menu.View")
        .wait(0.5f)
        .press("reshader.menu.maximize");
    finished_step(t, "Leave the large preview",
                  "Click this button on the preview, or press Ctrl and Space, to bring the other parts back.")
        .target("kit.icon_button.maximize")
        .missing("The button is at the end of the row at the top left of the preview.")
        .action("Click the button.")
        .on_state("reshader.not_maximized")
        .request("shaderworkspace.view", "maximize");
    finished_step(t, "Change the sizes",
                  "Drag the thin lines between the parts to make them wider or narrower. Drag the line above the code "
                  "to change its height.")
        .target("pane.shaderdesigner.bottom")
        .focus("pane.shaderdesigner.library")
        .focus("pane.shaderdesigner.props")
        .missing("The code is under the preview. Turn it on with View, Code and reports.");
    finished_step(t, "Find any command",
                  "Press F3 or Ctrl F to open the command search. Type a few letters of what you want, such as "
                  "reference or export, and press Enter. Help, Search commands and settings opens it too.")
        .target("kit.header_menu.Help")
        .focus("reshader.menu.search")
        .missing("The Help menu is at the top of ReShader, after View.");
    finished_step(t, "The menus of RUT",
                  "View, Application menus and ribbon shows or hides the menus and the row of modules at the top of "
                  "RUT.")
        .target("kit.header_menu.View")
        .focus("reshader.menu.shell")
        .missing("The View menu is at the top of ReShader, after Build.");
    finished_step(t, "The Help menu",
                  "Help lists what the mouse and the main keys do in ReShader. Look here when you forget a key.")
        .target("kit.header_menu.Help")
        .missing("The Help menu is at the top of ReShader, after View.")
        .action("Click Help to read the list.")
        .on_click()
        .press("kit.header_menu.Help");
    finished_step(t, "Go to another module",
                  "The name ReShader to the left of File opens a list of all RUT modules. Pick a name to go there. "
                  "Your design stays open.")
        .target("kit.header_menu.File")
        .missing("The list is at the top left of ReShader, before File.");
}

// -------------------------------------------------------------------------------------------------------------- code
RSR_TUTORIAL("reshader.read_code", "reshader", "Read the code", "What the parts under the preview show.")
{
    begin(t);
    finished_step(t, "HLSL",
                  "HLSL is the programming language these shaders are written in. ReShader writes the code from your "
                  "layers after every change. You cannot edit it here, but you can select and copy it.")
        .open("reshader.tab", "hlsl")
        .target("reshader.code")
        .missing("The code is under the preview. Turn it on with View, Code and reports.");
    finished_step(t, "Surface", "Surface is the short part that comes from your layers. It is the best place to start "
                                "reading, because each layer has its own lines.")
        .open("reshader.tab", "hlsl")
        .target("kit.segment.hlsl-view.Surface")
        .focus("reshader.code")
        .missing("Surface is above the code, next to the tabs.")
        .action("Click Surface.")
        .on_state("reshader.code_surface")
        .press("kit.segment.hlsl-view.Surface");
    finished_step(t, "Game pixel",
                  "Game pixel is the complete pixel shader for the game. A pixel shader runs for each pixel that the "
                  "surface covers on screen and calculates its colour. It contains your part plus everything the game "
                  "needs around it.")
        .open("reshader.tab", "hlsl")
        .target("kit.segment.hlsl-view.Game pixel")
        .focus("reshader.code")
        .missing("Game pixel is above the code, next to Surface.")
        .action("Click Game pixel.")
        .on_state("reshader.code_game")
        .press("kit.segment.hlsl-view.Game pixel");
    finished_step(t, "Preview", "Preview is the version of the shader that draws the ball in ReShader. The game does "
                                "not use it.")
        .open("reshader.tab", "hlsl")
        .target("kit.segment.hlsl-view.Preview")
        .focus("reshader.code")
        .missing("Preview is above the code, next to Game pixel.")
        .action("Click Preview.")
        .on_state("reshader.code_preview")
        .press("kit.segment.hlsl-view.Preview");
    finished_step(t, "Compile output",
                  "Compiling translates the HLSL code into the binary form that the game loads and the graphics driver "
                  "accepts. Errors, the files that were made and the log appear here.")
        .open("reshader.show", "code")
        .target("kit.segment.bottom-tabs.Compile output")
        .focus("reshader.code")
        .missing("The tabs are at the top of the part under the preview.")
        .action("Click Compile output.")
        .on_state("reshader.tab_compile")
        .press("kit.segment.bottom-tabs.Compile output");
    finished_step(t, "ABI report",
                  "ABI is short for application binary interface: the inputs that the game passes to a shader, such as "
                  "textures and buffers, and the slot of each. This report shows whether your shader matches the "
                  "reference.")
        .open("reshader.show", "code")
        .target("kit.segment.bottom-tabs.ABI report")
        .focus("reshader.code")
        .missing("The tabs are at the top of the part under the preview.")
        .action("Click ABI report.")
        .on_state("reshader.tab_abi")
        .press("kit.segment.bottom-tabs.ABI report");
    finished_step(t, "Uber layout",
                  "The Uber buffer is a constant buffer, a block of numbers that a material passes to its shader. This "
                  "table has 1 row for each value in it.")
        .open("reshader.show", "code")
        .target("kit.segment.bottom-tabs.Uber layout")
        .focus("reshader.code")
        .missing("The tabs are at the top of the part under the preview.")
        .action("Click Uber layout.")
        .on_state("reshader.tab_uber")
        .press("kit.segment.bottom-tabs.Uber layout");
    finished_step(t, "The columns",
                  "Field is the name and Type is the data type, for example float3 for 3 numbers. Offset is the "
                  "position in the buffer and Size is the length, both in bytes.")
        .open("reshader.tab", "uber")
        .target("reshader.code")
        .missing("The table is under the preview, on the tab Uber layout.");
    finished_step(t, "Design and Reference",
                  "The column Source shows where a value comes from. Design is a setting of your layers. Reference is "
                  "a value the reference shader already had, which RUT keeps in its place.")
        .open("reshader.tab", "uber")
        .target("reshader.code")
        .missing("The table is under the preview, on the tab Uber layout.");
}

// ------------------------------------------------------------------------------------------------------------- files
RSR_TUTORIAL("reshader.files", "reshader", "Save, open and drop files", "Keep your designs and bring files in.")
{
    begin(t);
    layers_step(t, "What a design file is",
                "A design is saved as a small text file ending in .json. It holds the family, the layers, their values "
                "and their connections. Images are not stored in it, only the paths to them.")
        .target("kit.header_menu.File")
        .missing("The File menu is at the top left of ReShader.");
    layers_step(t, "Save design",
                "Save design writes to the file you opened. The first time you save a new design, RUT asks where to "
                "put it. Ctrl and S does the same.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.save")
        .missing("The File menu is at the top left of ReShader.")
        .action("Open File and click Save design. It saves the practice file.")
        .on_state("reshader.saved");
    layers_step(t, "Save design as",
                "This saves the design under a new name. Use it before a large change, so that you can go back. RUT "
                "asks where to save it, so there is no need to click it now.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.save_as")
        .missing("Save design as... is in the File menu.");
    layers_step(t, "New design",
                "This starts an empty design and keeps only the family and the reference. It does not ask whether you "
                "want to save, so save your own work first. There is no need to click it now.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.new")
        .missing("New design is in the File menu.");
    layers_step(t, "Open another design",
                "Open design... asks for a file, and Ctrl and O does the same. You can also drag a design file from "
                "Windows onto ReShader.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.open")
        .missing("The File menu is at the top left of ReShader.")
        .action("Click Do it for me, or choose File, Open design... and pick the file below.")
        .path(FINISHED)
        .on_state("reshader.example.finished")
        .wait_state("reshader.idle")
        .request("reshader.load_example", FINISHED);
    t.step("What you can drop on ReShader",
           "A .json file opens as a design. A .msw file becomes the reference shader. An image goes to the selected "
           "layer if that layer uses one. A .hlsl file becomes the vertex shader, the program that calculates where "
           "each corner of a model appears.")
        .target("reshader.status")
        .missing("The status bar at the bottom of ReShader shows a short reminder of this.");
    t.step("The work folder",
           "Open work folder opens the folder where RUT keeps the files of this shader while it builds. Each shader "
           "name has its own folder. It opens in Windows Explorer.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.work")
        .missing("Open work folder is in the File menu.");
}

// ------------------------------------------------------------------------------------------------------------- build
RSR_TUTORIAL("reshader.build", "reshader", "Build and check a shader",
             "Load a reference, compile, and read the result.")
{
    begin(t);
    t.step("From preview to game file",
           "The preview only needs your design. A file for the game also needs a reference: an existing shader for the "
           "same kind of material. RUT follows its input layout, so that your shader receives its textures and values "
           "where it expects them.");
    finished_step(t, "Load a reference",
                  "A shaderset pairs the vertex shader and the pixel shader that a material uses. It is stored in a "
                  ".msw file. RUT made this one from its own code for this tutorial. Reading it can take a few seconds.")
        .open("reshader.show", "all")
        .target("reshader.reference")
        .focus("reshader.state")
        .missing("The Reference shader list is in the row under the menus, next to the family.")
        .action("Click Do it for me, or pick Shaderset file... and choose the file below.")
        .path(REFERENCE)
        .on_state("reshader.reference_loaded")
        .request("reshader.load_reference", REFERENCE)
        .wait_state("reshader.reference_loaded");
    reference_step(t, "The same from the File menu",
                   "Open reference shaderset... in the File menu asks for a .msw file and loads it as the reference. "
                   "Your layers stay as they are. There is no need to click it now.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.open_reference")
        .missing("The File menu is at the top left of ReShader.");
    reference_step(t, "The other entries",
                   "The list can also show shaders of the game by name. They need the game files on your computer. For "
                   "real work, pick one whose material is close to what you want to make.")
        .target("reshader.reference")
        .missing("The Reference shader list is in the row under the menus, next to the family.");
    reference_step(t, "Reference ABI loaded",
                   "The label is now green. RUT knows which inputs the game supplies, and it has rewritten your code "
                   "to match them.")
        .target("reshader.state")
        .missing("The label is at the end of the row under the menus.");
    reference_step(t, "Compile",
                   "Compile builds the shader into the work folder of this practice design. This is only a test and "
                   "does not touch the game. Ctrl and Enter does the same.")
        .target("kit.header_menu.Build")
        .focus("reshader.menu.compile")
        .focus("reshader.status")
        .missing("The Build menu is at the top of ReShader, after File.")
        .action("Open Build and click Compile, then wait for the result.")
        .on_state("reshader.build_done");
    reference_step(t, "Read the result",
                   "These are the files that were made. Shaderset is the finished shader file, and pixel is the pixel "
                   "shader made from your design. Click a name to open its folder.")
        .open("reshader.tab", "compile")
        .target("reshader.code")
        .missing("The result is under the preview, on the tab Compile output.");
    reference_step(t, "Red lines",
                   "Red text is an error. Start with the first line, because later ones often follow from it. A line "
                   "that says a material needs a reference material JSON is about packing: the shader file above it "
                   "was still made.")
        .open("reshader.tab", "compile")
        .target("reshader.code")
        .focus("reshader.status")
        .missing("The result is under the preview, on the tab Compile output.");
    reference_step(t, "Check the ABI",
                   "Check ABI builds in the same way and then shows the ABI report, which compares your shader with "
                   "the reference.")
        .target("kit.header_menu.Build")
        .focus("reshader.menu.check_abi")
        .missing("The Build menu is at the top of ReShader, after File.")
        .action("Open Build and click Check ABI.")
        .on_state("reshader.tab_abi");
    reference_step(t, "The ABI report",
                   "When the build is finished, the plan shows how each input of your shader is matched with the "
                   "reference. If something does not match, the build stops, because the game could show wrong "
                   "colours or crash.")
        .open("reshader.tab", "abi")
        .target("reshader.code")
        .missing("The report is under the preview, on the tab ABI report.");
}

// ------------------------------------------------------------------------------------------------------------ export
RSR_TUTORIAL("reshader.export", "reshader", "Export and use the shader", "Write the shader file and learn where it goes next.")
{
    begin(t);
    reference_step(t, "When you can export",
                   "Export shaderset stays grey until 3 things are true: the design has no errors, the name is valid, "
                   "and a reference is loaded. All 3 are done here.")
        .target("kit.header.primary")
        .focus("reshader.state")
        .missing("Export shaderset is the coloured button at the top right of ReShader.");
    reference_step(t, "Export the shader",
                   "RUT asks for a folder and writes the shader there. Use the practice folder below. RUT never "
                   "replaces an older export. It adds a new number instead.")
        .target("kit.header.primary")
        .focus("reshader.status")
        .missing("Export shaderset is the coloured button at the top right of ReShader.")
        .action("Click Export shaderset, pick the folder below, and wait until it is done.")
        .path("reshader/out")
        .on_state("reshader.exported");
    reference_step(t, "Your files",
                   "Click the name next to shaderset to see the file in Windows Explorer. This export is only for "
                   "learning. For the game, use a reference from the game instead of the practice one.")
        .open("reshader.tab", "compile")
        .target("reshader.code")
        .missing("The result is under the preview, on the tab Compile output.");
    reference_step(t, "A shader needs a material",
                   "A shader has no effect in the game until a material uses it. A material combines a shaderset with "
                   "textures and settings, and models use materials for their surfaces. Materials are made in ReDesign.")
        .target("shell.ribbon.redesign")
        .missing("ReDesign is in the row of modules at the top of RUT.");
    reference_step(t, "Send to ReDesign",
                   "After a build without errors, Send to ReDesign opens ReDesign with your shader already filled in. "
                   "There is no need to click it now, because it would change what is open there.")
        .target("kit.header_menu.Build")
        .focus("reshader.menu.send")
        .missing("Send to ReDesign is in the Build menu.");
    reference_step(t, "Pack into RPAK",
                   "An RPAK is a package file that the game loads. Pack into RPAK also needs a description of a game "
                   "material, which this practice shader does not have. There is no need to click it now.")
        .target("kit.header_menu.Build")
        .focus("reshader.menu.pack")
        .missing("Pack into RPAK is in the Build menu.");
    reference_step(t, "Uber buffer",
                   "The switch at the left opens Buffers, where you can change the numbers a finished shader uses "
                   "without building it again. Buffers has its own tutorials.")
        .target("kit.segment.workspace.Uber buffer")
        .missing("The switch with Shader and Uber buffer is at the left of the row under the menus.");
}

// ---------------------------------------------------------------------------------------------------------- messages
RSR_TUTORIAL("reshader.messages", "reshader", "Labels and messages", "What ReShader tells you, and what to do about it.")
{
    begin(t);
    finished_step(t, "The state label",
                  "This label answers 1 question: can this shader be built for the game? Green means ready, and red "
                  "means that something needs your attention.")
        .open("reshader.show", "all")
        .target("reshader.state")
        .missing("The label is at the end of the row under the menus.");
    finished_step(t, "Make a mistake",
                  "A shader name can contain small letters, digits and _, but it cannot begin with a digit. Try it and "
                  "look at the label.")
        .target("reshader.name")
        .focus("reshader.state")
        .missing("The name field is in the row under the menus, after the reference.")
        .action("Type 1glow as the name.")
        .on_state("reshader.name_bad")
        .request("reshader.set_name", "1glow");
    finished_step(t, "Name must start with a letter",
                  "The red label says what is wrong. While it is shown, the shader cannot be exported. Put a letter "
                  "first to clear it.")
        .target("reshader.name")
        .focus("reshader.state")
        .missing("The name field is in the row under the menus, after the reference.")
        .action("Type glow1 as the name.")
        .on_state("reshader.name_ok")
        .request("reshader.set_name", "glow1");
    finished_step(t, "Reflecting reference",
                  "This label appears for a few seconds after you pick a reference. Reflecting means that RUT is "
                  "reading which textures and values that shader expects. Wait until it is done.")
        .target("reshader.state")
        .focus("reshader.reference")
        .missing("The label is at the end of the row under the menus.");
    finished_step(t, "Reference failed",
                  "This red label means that RUT could not read the reference, for example because the file is "
                  "damaged. Your layers are safe. Read the reason on the tab Compile output, then pick another "
                  "reference.")
        .open("reshader.tab", "compile")
        .target("reshader.state")
        .focus("reshader.code")
        .missing("The label is at the end of the row under the menus.");
    finished_step(t, "Preview compile error",
                  "If the preview code cannot be compiled, this red label appears at the bottom left of the preview. "
                  "Point at it to read the error, or click it to open Compile output. Reverse your last change, or "
                  "switch layers off until the label disappears.")
        .target("reshader.preview")
        .missing("The preview is the large area in the middle of ReShader.");
    start_step(t, "An empty preview",
               "When there is nothing to draw, the preview says what to do next. Pick a shader family to start means "
               "that the design has no family. Add features from the library means that it has no layers.")
        .target("reshader.preview")
        .focus("reshader.family")
        .focus("reshader.library")
        .missing("The preview is the large area in the middle of ReShader.");
    start_step(t, "Almost there",
               "Composing means that RUT is writing the code, so wait a moment. Bind a surface output to preview means "
               "that no layer is connected to a surface output such as albedo. The outputs are on the right.")
        .target("reshader.preview")
        .focus("reshader.properties")
        .missing("The preview is the large area in the middle of ReShader.");
    start_step(t, "No shader families found",
               "No shader families found in engine/res/designer means that the feature files of RUT are missing. Put the "
               "folder engine/res/designer back, then use File, Reload feature library.")
        .target("reshader.preview")
        .focus("kit.header_menu.File")
        .missing("The preview is the large area in the middle of ReShader.");
    finished_step(t, "The status bar",
                  "The strip at the bottom says Building shader while RUT works and Build finished when the build "
                  "succeeds. After a problem, it shows the first line of the error in red.")
        .target("reshader.status")
        .missing("The status bar is the thin strip at the bottom of ReShader.");
}

// --------------------------------------------------------------------------------------------------------- shortcuts
RSR_TUTORIAL("reshader.shortcuts", "reshader", "Keyboard shortcuts", "The keys that save the most time.")
{
    begin(t);
    finished_step(t, "Before you start", "Keys work when ReShader is active and you are not typing in a field. If a "
                                         "key does nothing, click an empty part of the preview first.")
        .open("reshader.show", "all")
        .target("reshader.preview")
        .missing("The preview is the large area in the middle of ReShader.");
    finished_step(t, "Library", "T hides and shows the feature library.")
        .target("reshader.preview")
        .focus("reshader.library")
        .missing("The preview is the large area in the middle of ReShader.")
        .action("Press T.")
        .on_state("reshader.library_hidden")
        .request("reshader.hide", "library");
    finished_step(t, "Library again", "Press the same key to bring it back.")
        .target("reshader.preview")
        .missing("The preview is the large area in the middle of ReShader.")
        .action("Press T again.")
        .on_state("reshader.library_shown")
        .request("reshader.show", "library");
    finished_step(t, "Large preview", "Ctrl and Space hides everything except the preview.")
        .target("reshader.preview")
        .missing("The preview is the large area in the middle of ReShader.")
        .action("Press Ctrl and Space.")
        .on_state("reshader.maximized")
        .request("shaderworkspace.view", "maximize");
    finished_step(t, "Normal size", "The same keys bring everything else back.")
        .target("reshader.preview")
        .missing("The preview is the large area in the middle of ReShader.")
        .action("Press Ctrl and Space again.")
        .on_state("reshader.not_maximized")
        .request("shaderworkspace.view", "maximize");
    finished_step(t, "The rest",
                  "N hides the right side. O turns the view, L turns the light, and Home resets both. Ctrl and S "
                  "saves, Ctrl and O opens, and Ctrl and Enter compiles. Press F3 or Ctrl F to search for a command.")
        .target("kit.header_menu.Help")
        .missing("The Help menu at the top of ReShader lists most of these keys.");
}
} // namespace
