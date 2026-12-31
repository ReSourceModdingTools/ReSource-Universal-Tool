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
#define FILE_MISSING "The File menu is at the top left of ReShader."
#define PREVIEW_MISSING "The preview is the large area in the middle of the Material tab."
#define EFFECTS_MISSING "The effects are on the left of the Material tab. Press T if they are hidden."
#define CARDS_MISSING "The cards of the effects are under the preview on the Material tab."
#define CODE_MISSING "The Code panel is on the right. Click Code at the top of ReShader to open it."

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

void begin(Tutorial &t)
{
    t.examples("reshader");
    t.unsaved("reshader.unsaved");
}
// Steps that work on 1 of the practice shaders; the lesson of that shader opens it when it is not open.
Step start_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("reshader.example.start", "This step uses the empty practice shader.");
}
Step layers_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("reshader.example.layers", "This step uses the effects practice shader.");
}
Step links_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("reshader.example.links", "This step uses the links practice shader.");
}
Step texture_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("reshader.example.texture", "This step uses the texture practice shader.");
}
Step motion_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("reshader.example.motion", "This step uses the motion practice shader.");
}
Step finished_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("reshader.example.finished", "This step uses the finished practice shader.");
}
Step reference_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("reshader.reference_loaded", "This step needs the practice shader set.");
}

// ----------------------------------------------------------------------------------------------------------- lessons
void open_lesson(Tutorial &t, const char *file, const char *state)
{
    t.step("Open the practice shader",
           "A shader is saved as a small file that lists its effects. This one was made for the tutorial, so your "
           "own work is not touched. What you had open comes back when the tutorial ends.")
        .target("kit.header_menu.File")
        .missing(FILE_MISSING)
        .action("Click Do it for me, or choose File, Open... and pick the file below.")
        .path(file)
        .on_state(state)
        .wait_state("reshader.idle")
        .request("reshader.load_example", file);
}
RSR_TUTORIAL_LESSON("reshader.example.start", "Open the empty practice shader")
{
    open_lesson(t, START, "reshader.example.start");
}
RSR_TUTORIAL_LESSON("reshader.example.layers", "Open the effects practice shader")
{
    open_lesson(t, LAYERS, "reshader.example.layers");
}
RSR_TUTORIAL_LESSON("reshader.example.links", "Open the links practice shader")
{
    open_lesson(t, LINKS, "reshader.example.links");
}
RSR_TUTORIAL_LESSON("reshader.example.texture", "Open the texture practice shader")
{
    open_lesson(t, TEXTURE, "reshader.example.texture");
}
RSR_TUTORIAL_LESSON("reshader.example.motion", "Open the motion practice shader")
{
    open_lesson(t, MOTION, "reshader.example.motion");
}
RSR_TUTORIAL_LESSON("reshader.example.finished", "Open the finished practice shader")
{
    open_lesson(t, FINISHED, "reshader.example.finished");
}
RSR_TUTORIAL_LESSON("reshader.has_layers", "Add the Color effect")
{
    t.step("Add the Color effect", "Color gives 1 fixed colour. It is the first effect of this practice shader.")
        .open("reshader.show", "library")
        .target("reshader.feature.color")
        .missing(EFFECTS_MISSING)
        .action("Click Color.")
        .on_state("reshader.has_layers")
        .press("reshader.feature.color");
}
RSR_TUTORIAL_LESSON("reshader.reference_loaded", "Load the practice shader set")
{
    t.step("Open the finished practice shader", "This part needs a shader that already has something to draw.")
        .target("kit.header_menu.File")
        .missing(FILE_MISSING)
        .action("Click Do it for me, or choose File, Open... and pick the file below.")
        .path(FINISHED)
        .on_state("reshader.example.finished")
        .wait_state("reshader.idle")
        .request("reshader.load_example", FINISHED);
    t.step("Load the practice shader set",
           "RUT follows the inputs of an existing shader, so that the game can use yours. It reads the file once, which "
           "can take a few seconds.")
        .open("reshader.tab", "compile")
        .target("reshader.reference")
        .missing("Game material is in Shader details, on the Code panel.")
        .action("Click Do it for me, or choose File, Start from a shader set file... and pick the file below.")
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
           "does general calculations. ReShader writes the pixel shader for you from ready made effects.");
    t.step("The start page",
           "ReShader opens with 4 ways to begin: start from a game material, start empty, convert TF|2 shaders, or open "
           "a saved shader.")
        .open("reshader.show", "start")
        .target("reshader.start.game")
        .focus("reshader.start.empty")
        .focus("reshader.start.convert")
        .focus("reshader.start.open")
        .missing("The start page shows while no shader is open. New in the File menu opens it.");
    t.step("Open a finished shader",
           "It is easier to look around with something on screen. This practice shader is an orange surface with a "
           "blue glow. What you had open comes back when the tutorial ends.")
        .open("reshader.show", "all")
        .target("kit.header_menu.File")
        .missing(FILE_MISSING)
        .action("Click Do it for me, or choose File, Open... and pick the file below.")
        .path(FINISHED)
        .on_state("reshader.example.finished")
        .wait_state("reshader.idle")
        .request("reshader.load_example", FINISHED);
    finished_step(t, "The 3 tabs",
                  "Material is where you make a shader. Parameters changes the values of a finished material, and "
                  "Convert turns TF|2 shaders into Season 3 ones.")
        .target("reshader.tab.material")
        .focus("reshader.tab.parameters")
        .focus("reshader.tab.convert")
        .missing("The tabs are at the top of ReShader.");
    finished_step(t, "The preview",
                  "This sphere is drawn with your shader. It updates after every change, so you always see the result "
                  "of what you just did.")
        .target("reshader.preview")
        .missing(PREVIEW_MISSING);
    finished_step(t, "The effects",
                  "An effect is a ready made block of shader code, for example a colour, a texture or a glow. The list "
                  "on the left holds all effects in groups. Click one to add it to your shader.")
        .open("reshader.show", "library")
        .target("reshader.library")
        .missing(EFFECTS_MISSING);
    finished_step(t, "The effects in use",
                  "Every effect you add becomes a card under the preview. The cards run from left to right. This shader "
                  "has 3: a colour, a gradient mask and an emissive glow.")
        .target("reshader.layers")
        .missing(CARDS_MISSING);
    finished_step(t, "The settings of an effect",
                  "Click a card to see its settings on the right. Each kind of effect has its own settings.")
        .open("reshader.show", "properties")
        .target("reshader.layer.emissive")
        .focus("reshader.properties")
        .missing(CARDS_MISSING)
        .action("Click the Emissive card.")
        .on_click()
        .press("reshader.layer.emissive");
    finished_step(t, "Change something",
                  "Intensity sets how strong the glow is. 0 turns it off, and higher numbers make it brighter. Watch "
                  "the sphere while you change it.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.param.intensity")
        .focus("reshader.preview")
        .missing("Intensity is on the right while the Emissive card is selected.")
        .action("Drag Intensity to about 3.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "intensity=3");
    finished_step(t, "The material outputs",
                  "Effects only calculate values. A material output is where a value is applied to the surface. Here "
                  "Albedo, the base colour, comes from the Color effect, and Emissive, the glow, comes from the "
                  "Emissive effect.")
        .open("reshader.show", "properties")
        .target("reshader.output.albedo")
        .focus("reshader.output.ao")
        .focus("reshader.output.emissive")
        .missing("Material outputs are on the right, under the settings of the effect.");
    finished_step(t, "The code",
                  "Code opens the shader that ReShader writes for you, with a list of checks under it. Reading it is a "
                  "good way to learn, but it is optional.")
        .open("reshader.show", "code")
        .target("reshader.menu.code")
        .focus("reshader.code")
        .missing("Code is at the top right of ReShader.");
    finished_step(t, "The status bar",
                  "The bar at the bottom shows what is running, the first error, or that your shader is ready. Look "
                  "here to see whether something is still working.")
        .open("reshader.show", "all")
        .target("reshader.status")
        .missing("The status bar is the thin strip at the bottom of ReShader.");
    t.step("Where to go next",
           "Continue with the tutorial Your first shader. It builds a shader from nothing in a few minutes. The others "
           "each teach 1 tool and can be done in any order.");
}

// ------------------------------------------------------------------------------------------------------ first shader
RSR_TUTORIAL("reshader.first_shader", "reshader", "Your first shader",
             "Build a coloured, glowing surface from an empty shader.")
{
    begin(t);
    t.step("Start empty",
           "You will build a shader from nothing. The practice file is inside the tutorial folder, so nothing you do "
           "here changes your own work.")
        .open("reshader.show", "all")
        .target("kit.header_menu.File")
        .missing(FILE_MISSING)
        .action("Click Do it for me, or choose File, Open... and pick the file below.")
        .path(START)
        .on_state("reshader.example.start")
        .wait_state("reshader.idle")
        .request("reshader.load_example", START);
    start_step(t, "Name it",
               "RUT uses this name for the files it writes later. It can contain lower case letters, digits and _, and "
               "it must start with a letter.")
        .target("reshader.name")
        .missing("The name field is at the top of ReShader, after File.")
        .action("Type my_glow and press Enter.")
        .on_state("reshader.changed")
        .request("reshader.set_name", "my_glow");
    start_step(t, "Add a colour", "Color gives 1 fixed colour. Click it in the list of effects to add it.")
        .open("reshader.show", "library")
        .target("reshader.feature.color")
        .missing("Color is in the list of effects on the left, in the group Color. Empty Search effects if you do not "
                 "see it.")
        .action("Click Color.")
        .on_state("reshader.has_layers")
        .press("reshader.feature.color");
    start_step(t, "Connect the colour to the surface",
               "The effect exists, but nothing uses it yet. Albedo is the base colour of a surface. Pick the red, green "
               "and blue values of the Color effect, 1 Color, rgb.")
        .need("reshader.has_layers", "Add the Color effect first.")
        .open("reshader.show", "properties")
        .target("reshader.output.albedo")
        .focus("reshader.preview")
        .missing("Albedo is on the right, under Material outputs.")
        .action("Open Albedo and pick 1 Color, rgb.")
        .on_state("reshader.output_bound")
        .press("reshader.output.albedo")
        .wait(0.5f)
        .press("reshader.link_option.color.rgb");
    start_step(t, "Choose your colour",
               "Click the colour to open a colour picker. Its numbers are red, green, blue and alpha, where 0 is none "
               "and 1 is full.")
        .need("reshader.has_layers", "Add the Color effect first.")
        .open("reshader.select_layer", "color")
        .target("reshader.param.color")
        .focus("reshader.preview")
        .missing("Color is on the right while the Color card is selected.")
        .action("Click the colour and pick any other one.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "color=0.95,0.35,0.08,1");
    start_step(t, "Add a glow",
               "Emissive makes the surface look as if it gives off light. Its result has the same name as the Emissive "
               "output of the material, so ReShader connects the 2 for you.")
        .open("reshader.show", "library")
        .target("reshader.feature.emissive")
        .missing("Emissive is in the list of effects on the left, in the group Lighting. Empty Search effects if you do "
                 "not see it.")
        .action("Click Emissive.")
        .on_state("reshader.changed")
        .press("reshader.feature.emissive");
    start_step(t, "Connected for you",
               "The Color input of the new effect was connected to the Color effect automatically, because that is the "
               "nearest colour to its left. The glow therefore has your colour. It is added on top of the base colour, "
               "which makes the sphere brighter.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.input.color")
        .focus("reshader.preview")
        .missing("The Color input is on the right while the Emissive card is selected.");
    start_step(t, "Make the glow softer",
               "Intensity multiplies the colour of the glow. A low number keeps the base colour visible.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.param.intensity")
        .focus("reshader.preview")
        .missing("Intensity is on the right while the Emissive card is selected.")
        .action("Drag Intensity to about 0.2.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "intensity=0.2");
    start_step(t, "Save your shader",
               "Saving stores the shader so that you can open it again later. It does not make a file for the game "
               "yet. Here it goes into the practice file, not into your own folders.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.save")
        .missing(FILE_MISSING)
        .action("Open File and click Save, or press Ctrl and S.")
        .on_state("reshader.saved");
    t.step("You made a shader",
           "You added effects and connected them to the material. Everything else in ReShader builds on these 2 steps.");
}

// ------------------------------------------------------------------------------------------------------- the effects
RSR_TUTORIAL("reshader.find_features", "reshader", "Find effects", "Search the effects and learn what each group is for.")
{
    begin(t);
    start_step(t, "The groups",
               "Effects are sorted into groups such as Color, Textures, Lighting, UV and animation, and Blending and "
               "masks. Point at an effect to read what it does.")
        .open("reshader.show", "library")
        .target("reshader.library")
        .missing(EFFECTS_MISSING);
    start_step(t, "Search",
               "Search effects looks at the name, the group and the description. You can type what you want to do, even "
               "if you do not know the name.")
        .open("reshader.show", "library")
        .target("kit.search.##feature-filter")
        .focus("reshader.library")
        .missing("Search effects is at the top of the left side.")
        .action("Type mask.")
        .on_edit()
        .type("kit.search.##feature-filter", "mask");
    start_step(t, "What a mask is",
               "A mask is 1 number for each point of the surface: 0 means none, 1 means full, and values between give "
               "a soft edge. Masks decide where something appears, for example where a glow is visible.")
        .target("reshader.feature.mask_gradient")
        .focus("reshader.feature.mask_threshold")
        .missing("Gradient mask is in the group Blending and masks.");
    start_step(t, "Clear the search",
               "Empty the field to see every effect again. If an effect seems to be missing, check this field first.")
        .target("kit.search.##feature-filter")
        .missing("Search effects is at the top of the left side.")
        .action("Empty Search effects.")
        .on_state("reshader.filter_empty")
        .request("reshader.clear_filter");
    start_step(t, "Colour effects",
               "Color gives 1 colour. Tint multiplies a colour by another one. Color adjust changes brightness, "
               "contrast and saturation, which is how colourful it is.")
        .target("reshader.feature.color")
        .focus("reshader.feature.tint")
        .focus("reshader.feature.adjust")
        .missing("These are in the group Color.");
    start_step(t, "Texture and UV effects",
               "A texture is an image that the shader reads. UV is a pair of numbers that says which part of the image "
               "each point of the surface shows. UV transform scales, rotates and moves the image, and UV scroll keeps "
               "it moving.")
        .target("reshader.feature.texture_sample")
        .focus("reshader.feature.uv_transform")
        .focus("reshader.feature.uv_scroll")
        .missing("These are in the groups Textures, and UV and animation.");
    start_step(t, "Fresnel and Wave",
               "Fresnel is weak where the surface faces you and strong at the edges, where it turns away. Wave is a "
               "number that rises and falls over time. Both are mostly used to control other effects.")
        .target("reshader.feature.fresnel")
        .focus("reshader.feature.time_wave")
        .missing("Fresnel is in the group Lighting, and Wave is in UV and animation.");
    start_step(t, "Where a new effect goes",
               "A new effect is placed directly after the selected card. Its inputs are connected to the nearest effect "
               "on its left that gives the same kind of value.")
        .open("reshader.show", "all")
        .target("reshader.feature.color")
        .focus("reshader.layers")
        .missing("Color is in the group Color.")
        .action("Click Color.")
        .on_state("reshader.has_layers")
        .press("reshader.feature.color");
    start_step(t, "Reload the effects",
               "File, Reload effects reads the effects from disk again. You only need it after adding or editing effect "
               "files yourself in engine/res/designer/shader_features.")
        .target("kit.header_menu.File")
        .missing(FILE_MISSING);
}

// ------------------------------------------------------------------------------------------------------------ effects
RSR_TUTORIAL("reshader.work_layers", "reshader", "Work with effects", "Select, switch off, blend, reorder and remove "
                                                                      "effects.")
{
    begin(t);
    layers_step(t, "A chain of effects",
                "This shader has 4 effects. Color gives an orange, Tint and then Color adjust change it, and Surface "
                "values holds a few fixed numbers.")
        .open("reshader.show", "all")
        .target("reshader.layers")
        .focus("reshader.preview")
        .missing(CARDS_MISSING);
    layers_step(t, "Select an effect",
                "The selected card is highlighted, and its settings are on the right. New effects are placed after it.")
        .target("reshader.layer.tint")
        .missing(CARDS_MISSING)
        .action("Click Tint.")
        .on_click()
        .press("reshader.layer.tint");
    layers_step(t, "Switch an effect off",
                "The switch on a card turns the effect off without losing its settings. An effect that is off passes on "
                "the value it received. Use this to see what an effect contributes.")
        .target("reshader.layer_on.tint")
        .focus("reshader.preview")
        .missing(CARDS_MISSING)
        .action("Click the switch on the Tint card.")
        .on_state("reshader.layer_off")
        .press("reshader.layer_on.tint");
    layers_step(t, "Switch it on again", "You can compare the sphere with and without the effect as often as you like.")
        .target("reshader.layer_on.tint")
        .focus("reshader.preview")
        .missing(CARDS_MISSING)
        .action("Click the switch again.")
        .on_state("reshader.layers_all_on")
        .press("reshader.layer_on.tint");
    layers_step(t, "Blend mode",
                "The blend mode is the rule for combining the result of an effect with the value it received. Normal "
                "replaces the value, Multiply darkens it and Screen brightens it.")
        .open("reshader.select_layer", "tint")
        .target("reshader.layer_blend.tint")
        .focus("reshader.preview")
        .missing("Mode is on the right, under Blend mode, while the Tint card is selected.")
        .action("Open Mode and pick Multiply.")
        .on_state("reshader.has_blend")
        .press("reshader.layer_blend.tint")
        .wait(0.5f)
        .press("reshader.blend_option.multiply");
    layers_step(t, "Opacity",
                "Opacity sets how much of the blend you see: 0 is none, 1 is all of it. It appears when the blend mode "
                "is not Normal.")
        .need("reshader.has_blend", "Pick a blend mode for Tint first.")
        .open("reshader.select_layer", "tint")
        .target("reshader.blend_opacity")
        .focus("reshader.preview")
        .missing("Opacity is on the right, under Mode, while the Tint card is selected.")
        .action("Drag Opacity to about 0.5.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "blend_opacity=0.5");
    layers_step(t, "The order matters",
                "An effect can only use results from effects to its left. If you move an effect to the left of one it "
                "depends on, that connection no longer works.")
        .target("reshader.layers")
        .missing(CARDS_MISSING);
    layers_step(t, "Move an effect",
                "Surface values does not depend on another effect, so it can go anywhere. Move left and Move right move "
                "the selected effect 1 place at a time.")
        .open("reshader.select_layer", "surface_values")
        .target("reshader.layer_up.surface_values")
        .focus("reshader.layers")
        .missing("Move left is at the bottom of the right side while the Surface values card is selected.")
        .action("Click Move left.")
        .on_state("reshader.changed")
        .press("reshader.layer_up.surface_values");
    layers_step(t, "Ambient occlusion",
                "Ambient occlusion is the soft darkening in corners and folds, where less light arrives. Surface "
                "values gives 1 number for the whole surface, and it is connected to the AO output. 1 does not darken, "
                "0 darkens fully.")
        .open("reshader.select_layer", "surface_values")
        .target("reshader.param.ao")
        .focus("reshader.preview")
        .missing("Ambient occlusion is on the right while the Surface values card is selected.")
        .action("Drag Ambient occlusion to about 0.4.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "ao=0.4");
    layers_step(t, "Remove an effect",
                "Remove deletes the selected effect and every connection to it. ReShader has no undo, so if you are not "
                "sure, switch the effect off instead. This is only a practice file, so try it.")
        .open("reshader.select_layer", "surface_values")
        .target("reshader.layer_remove.surface_values")
        .missing("Remove is at the bottom of the right side while the Surface values card is selected.")
        .action("Click Remove.")
        .on_state("reshader.changed");
    layers_step(t, "The output is free again",
                "The AO output now says None, because its effect is gone. The material then uses the default value.")
        .open("reshader.show", "properties")
        .target("reshader.output.ao")
        .missing("AO is on the right, under Material outputs.");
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
        .missing("Saturation is on the right while the Color adjust card is selected.")
        .action("Drag Saturation all the way to the left.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "saturation=0");
    layers_step(t, "Type a number",
                "Hold Ctrl and click a number to type it. Use this when you need an exact value such as 1.5.")
        .open("reshader.select_layer", "adjust")
        .target("reshader.param.contrast")
        .focus("reshader.preview")
        .missing("Contrast is on the right while the Color adjust card is selected.")
        .action("Hold Ctrl, click Contrast, type 1.5 and press Enter.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "contrast=1.5");
    layers_step(t, "Back to the default",
                "Every value has a default, the number it had when you added the effect. Right click a value to restore "
                "it.")
        .open("reshader.select_layer", "adjust")
        .target("reshader.param.saturation")
        .focus("reshader.preview")
        .missing("Saturation is on the right while the Color adjust card is selected.")
        .action("Right click Saturation and pick Reset to default.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "saturation");
    layers_step(t, "Colours",
                "Click the square to open a colour picker, or drag the numbers. This tint is a light blue that is "
                "multiplied with the orange.")
        .open("reshader.select_layer", "tint")
        .target("reshader.param.tint")
        .focus("reshader.preview")
        .missing("Tint is on the right while the Tint card is selected.")
        .action("Change the tint to a green.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "tint=0.5,1,0.5");
    layers_step(t, "Strength",
                "Many effects have a Strength. 0 leaves the value as it was, and 1 applies the full effect.")
        .open("reshader.select_layer", "tint")
        .target("reshader.param.strength")
        .focus("reshader.preview")
        .missing("Strength is on the right while the Tint card is selected.")
        .action("Drag Strength to 1.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "strength=1");
}

// ------------------------------------------------------------------------------------------------------------- links
RSR_TUTORIAL("reshader.connect", "reshader", "Connect effects", "Use the result of 1 effect to control another.")
{
    begin(t);
    links_step(t, "What an input is",
               "An input is a value that an effect receives. Without a connection it uses its default value. In this "
               "shader the whole sphere glows. You will make only its edge glow.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.input.mask")
        .focus("reshader.input.color")
        .missing("Inputs are on the right while the Emissive card is selected.");
    links_step(t, "Look at Fresnel",
               "Fresnel compares the direction the surface faces with the direction you look from. The result is near "
               "0 in the middle of the sphere and near 1 at its edge.")
        .open("reshader.show", "properties")
        .target("reshader.layer.fresnel")
        .missing(CARDS_MISSING)
        .action("Click the Fresnel card.")
        .on_click()
        .press("reshader.layer.fresnel");
    links_step(t, "Connect it to the glow",
               "The Mask input of Emissive decides where it glows. Pick 2 Fresnel, value: the "
               "number of the card, its name, and the name of the result.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.input.mask")
        .focus("reshader.preview")
        .missing("The Mask input is on the right while the Emissive card is selected.")
        .action("Open Mask and pick 2 Fresnel, value.")
        .on_state("reshader.changed")
        .press("reshader.input.mask")
        .wait(0.5f)
        .press("reshader.link_option.fresnel.value");
    links_step(t, "A rim light",
               "The glow now appears only at the edge of the sphere. This is called a rim light and is often used for "
               "shields and highlighted items.")
        .target("reshader.preview")
        .missing(PREVIEW_MISSING);
    links_step(t, "Make the rim thinner",
               "Power sets how fast the effect fades towards the middle. A higher number gives a thinner rim.")
        .open("reshader.select_layer", "fresnel")
        .target("reshader.param.power")
        .focus("reshader.preview")
        .missing("Power is on the right while the Fresnel card is selected.")
        .action("Drag Power to about 8.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "power=8");
    links_step(t, "Bright and dim entries",
               "In these lists, bright entries give exactly the type of value the input expects. Dim entries are of "
               "another type. A float is 1 number, and a float3 is 3 numbers, such as a colour.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.input.mask")
        .missing("The Mask input is on the right while the Emissive card is selected.");
    links_step(t, "A fixed number instead",
               "Value gives the input a number that you set yourself. A slider then appears under the "
               "input. It starts at 0, so the glow disappears.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.input.mask")
        .focus("reshader.preview")
        .missing("The Mask input is on the right while the Emissive card is selected.")
        .action("Open Mask and pick Value.")
        .on_state("reshader.has_constant")
        .press("reshader.input.mask")
        .wait(0.5f)
        .press("reshader.link_option.constant");
    links_step(t, "Set the number", "0 is no glow and 1 is the full glow everywhere.")
        .need("reshader.has_constant", "Pick Value for the Mask input first.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.constant.mask")
        .focus("reshader.preview")
        .missing("The slider is on the right, directly under the Mask input.")
        .action("Drag the slider to about 0.3.")
        .on_state("reshader.changed")
        .request("reshader.set_constant", "mask=0.3");
    links_step(t, "Remove the connection",
               "None removes the connection. The input returns to its default value, which is 1 for this mask, so "
               "the whole sphere glows again.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.input.mask")
        .focus("reshader.preview")
        .missing("The Mask input is on the right while the Emissive card is selected.")
        .action("Open Mask and pick None.")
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
                 "This shader has 2 effects. Texture reads an image. UV transform changes which part of the image each "
                 "point shows. No image is chosen yet.")
        .open("reshader.show", "properties")
        .target("reshader.layers")
        .missing(CARDS_MISSING);
    texture_step(t, "Choose the image",
                 "Choose a texture asks for the image file. You can also drop a file on ReShader while the Texture "
                 "card is selected. A right click on the texture removes it.")
        .open("reshader.select_layer", "texture_sample")
        .target("reshader.texture.map")
        .focus("reshader.preview")
        .missing("Textures is on the right while the Texture card is selected.")
        .action("Click Do it for me, or click Choose a texture and pick the file below.")
        .path(PATTERN)
        .on_state("reshader.has_texture")
        .request("reshader.set_texture", PATTERN);
    texture_step(t, "Repeat it",
                 "Scale multiplies the UV numbers. A scale of 4 repeats the image 4 times in that direction, so each "
                 "copy is smaller. The first number is across, the second is down.")
        .open("reshader.select_layer", "uv_transform")
        .target("reshader.param.scale")
        .focus("reshader.preview")
        .missing("Scale is on the right while the UV transform card is selected.")
        .action("Set both numbers of Scale to 4.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "scale=4,4");
    texture_step(t, "Rotate it", "Rotation turns the image around its middle. The number is in degrees, so 45 is half of "
                               "a right angle.")
        .open("reshader.select_layer", "uv_transform")
        .target("reshader.param.rotation")
        .focus("reshader.preview")
        .missing("Rotation is on the right while the UV transform card is selected.")
        .action("Drag Rotation to about 45.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "rotation=45");
    texture_step(t, "The connection",
                 "The Texture effect takes its UV input from 1 UV transform, uv. Without that connection, the scale and "
                 "the rotation would have no effect.")
        .open("reshader.select_layer", "texture_sample")
        .target("reshader.input.uv")
        .missing("The UV input is on the right while the Texture card is selected.");
    texture_step(t, "Look at a flat side",
                 "A cube has flat sides, so it is easier to judge an image on it than on a sphere.")
        .target("reshader.view.shape")
        .focus("reshader.preview")
        .missing("Sphere and Cube are at the top left of the preview.")
        .action("Click Cube.")
        .on_state("reshader.cube");
}

// ---------------------------------------------------------------------------------------------------------- movement
RSR_TUTORIAL("reshader.motion", "reshader", "Make it move", "Make a glow pulse and an image slide.")
{
    begin(t);
    motion_step(t, "What Wave does",
                "Wave gives a number that rises and falls repeatedly. It draws nothing by itself. It becomes useful "
                "when it controls another effect.")
        .open("reshader.select_layer", "time_wave")
        .target("reshader.layer.time_wave")
        .focus("reshader.properties")
        .missing(CARDS_MISSING);
    motion_step(t, "Make the glow pulse",
                "Connect the wave to the Mask input of Emissive. The glow then follows the wave.")
        .open("reshader.select_layer", "emissive")
        .target("reshader.input.mask")
        .focus("reshader.preview")
        .missing("The Mask input is on the right while the Emissive card is selected.")
        .action("Open Mask and pick 2 Wave, value.")
        .on_state("reshader.changed")
        .press("reshader.input.mask")
        .wait(0.5f)
        .press("reshader.link_option.time_wave.value");
    motion_step(t, "Speed", "Speed sets how fast the wave repeats. A higher number makes the glow pulse faster.")
        .open("reshader.select_layer", "time_wave")
        .target("reshader.param.speed")
        .focus("reshader.preview")
        .missing("Speed is on the right while the Wave card is selected.")
        .action("Drag Speed to about 2.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "speed=2");
    motion_step(t, "Minimum and maximum",
                "The wave moves between these 2 numbers. With a minimum above 0, the glow never goes out completely.")
        .open("reshader.select_layer", "time_wave")
        .target("reshader.param.minimum")
        .focus("reshader.param.maximum")
        .focus("reshader.preview")
        .missing("Minimum is on the right while the Wave card is selected.")
        .action("Drag Minimum to about 0.3.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "minimum=0.3");
    motion_step(t, "The shape of the wave",
                "Sine is smooth, Triangle rises and falls at an even rate, Square jumps between low and high, and "
                "Sawtooth rises steadily and drops at once. Square looks like a warning light.")
        .open("reshader.select_layer", "time_wave")
        .target("reshader.param.wave")
        .focus("reshader.preview")
        .missing("Wave is the last setting on the right while the Wave card is selected.")
        .action("Open Wave and pick Square.")
        .on_state("reshader.changed")
        .request("reshader.set_param", "wave=2");
    motion_step(t, "Moving images",
                "UV scroll moves an image over time. Add it before a Texture effect to make the image slide. Its Speed "
                "has 2 numbers, across and down.")
        .open("reshader.show", "library")
        .target("reshader.feature.uv_scroll")
        .missing("UV scroll is in the list of effects on the left, in the group UV and animation. Empty Search "
                 "effects if you do not see it.");
    motion_step(t, "Which families can move",
                "A shader family is the base your shader is built on. Families with animated in their name can read "
                "the game clock. Pick 1 of those when your shader uses Wave or UV scroll.")
        .open("reshader.tab", "compile")
        .target("reshader.family")
        .missing("Shader family is in Shader details, on the Code panel.");
}

// ----------------------------------------------------------------------------------------------------------- preview
RSR_TUTORIAL("reshader.use_preview", "reshader", "Use the preview", "Turn, zoom, light and enlarge the preview.")
{
    begin(t);
    finished_step(t, "Look around",
                  "Hold the left mouse button on the sphere and move the mouse to turn the view. Use the mouse wheel to "
                  "move closer or further away. The O key turns the view by 30 degrees.")
        .open("reshader.show", "all")
        .target("reshader.preview")
        .missing(PREVIEW_MISSING)
        .action("Turn the sphere, then press Next.");
    finished_step(t, "Sphere or cube",
                  "A sphere shows how a shader looks on round shapes, and a cube shows it on flat sides and corners.")
        .target("reshader.view.shape")
        .focus("reshader.preview")
        .missing("Sphere and Cube are at the top left of the preview.")
        .action("Click Cube.")
        .on_state("reshader.cube");
    finished_step(t, "Move the light",
                  "The L key turns the light of the preview by 30 degrees. Dragging with the right mouse button does the "
                  "same.")
        .target("reshader.preview")
        .missing(PREVIEW_MISSING)
        .action("Press L.")
        .on_state("shaderworkspace.light_moved")
        .request("shaderworkspace.view", "light");
    finished_step(t, "Studio or flat",
                  "Studio light shows the shape. Flat shows only the base colour, without light, shadow or glow. In the "
                  "game, unlit shaders are not affected by lights.")
        .target("reshader.view.lighting")
        .focus("reshader.preview")
        .missing("Studio and Flat are at the top left of the preview.")
        .action("Click the other light.")
        .on_state("shaderworkspace.lighting_switched")
        .request("shaderworkspace.view", "lighting");
    finished_step(t, "The floor grid", "The grid shows where the ground is. File, Floor grid switches it.")
        .target("kit.header_menu.File")
        .focus("reshader.preview")
        .missing(FILE_MISSING)
        .action("Open File and click Floor grid.")
        .on_state("shaderworkspace.grid_switched")
        .request("shaderworkspace.view", "grid");
    finished_step(t, "Reset the view",
                  "If you lose sight of the sphere or turn it too far, the house button resets the view and the light. "
                  "The Home key does the same.")
        .target("reshader.view.home")
        .focus("reshader.preview")
        .missing("The house button is at the top right of the preview.")
        .action("Click the button.")
        .on_state("shaderworkspace.view_reset")
        .request("shaderworkspace.view", "frame");
    finished_step(t, "Make it large",
                  "This button hides everything except the preview. Click it again, or press Ctrl and Space, to bring "
                  "the rest back.")
        .target("reshader.view.full")
        .missing("The button is at the top right of the preview.")
        .action("Click the button.")
        .on_state("reshader.maximized")
        .request("shaderworkspace.view", "maximize");
    finished_step(t, "And back again", "Nothing was closed. The other parts were only hidden.")
        .target("reshader.view.full")
        .missing("The button is at the top right of the preview.")
        .action("Click the button again.")
        .on_state("reshader.not_maximized")
        .request("shaderworkspace.view", "maximize");
    finished_step(t, "When something is wrong",
                  "If the effects do not fit together, the bar at the bottom shows the first error in red. The checks "
                  "under the code list all of them.")
        .target("reshader.status")
        .focus("reshader.menu.code")
        .missing("The status bar is the thin strip at the bottom of ReShader.");
}

// ------------------------------------------------------------------------------------------------------------ window
RSR_TUTORIAL("reshader.window", "reshader", "Arrange the window", "Show and hide parts, and find any command.")
{
    begin(t);
    finished_step(t, "The File menu", "File holds the shader files and also shows and hides the parts of ReShader. Hide "
                                      "what you do not need to give the preview more room.")
        .open("reshader.show", "all")
        .target("kit.header_menu.File")
        .missing(FILE_MISSING)
        .action("Click File.")
        .on_click()
        .press("kit.header_menu.File");
    finished_step(t, "Hide the effects", "The T key does the same, so you can switch it quickly while you work.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.library")
        .missing(FILE_MISSING)
        .action("Click Effects in the File menu, or press T.")
        .on_state("reshader.library_hidden")
        .request("reshader.hide", "library");
    finished_step(t, "Bring them back", "Everything in the list is as you left it.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.library")
        .missing(FILE_MISSING)
        .action("Press T, or click Effects in the File menu.")
        .on_state("reshader.library_shown")
        .request("reshader.show", "library");
    finished_step(t, "The right side", "The N key hides and shows the settings on the right in the same way.")
        .open("reshader.show", "properties")
        .target("reshader.properties")
        .missing("The right side is hidden. Press N to bring it back.");
    finished_step(t, "Show the code", "Code takes the place of the effects and the settings, so that both the code and "
                                      "the preview have room.")
        .target("reshader.menu.code")
        .focus("reshader.code")
        .missing("Code is at the top right of ReShader.")
        .action("Click Code.")
        .on_state("reshader.code_shown")
        .request("reshader.show", "code");
    finished_step(t, "Hide the code again", "The same button brings the effects and the settings back.")
        .target("reshader.menu.code")
        .missing("Code is at the top right of ReShader.")
        .action("Click Code again.")
        .on_state("reshader.code_hidden")
        .request("reshader.hide", "code");
    finished_step(t, "Full view",
                  "This hides everything except the preview, so you can judge the look without distraction.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.maximize")
        .missing(FILE_MISSING)
        .action("Open File and click Full view.")
        .on_state("reshader.maximized")
        .press("kit.header_menu.File")
        .wait(0.5f)
        .press("reshader.menu.maximize");
    finished_step(t, "Leave the full view",
                  "Click this button on the preview, or press Ctrl and Space, to bring the other parts back.")
        .target("reshader.view.full")
        .missing("The button is at the top right of the preview.")
        .action("Click the button.")
        .on_state("reshader.not_maximized")
        .request("shaderworkspace.view", "maximize");
    finished_step(t, "Change the sizes",
                  "Drag the thin lines beside the preview to make the parts wider or narrower.")
        .open("reshader.show", "all")
        .target("pane.shaderdesigner.library")
        .focus("pane.shaderdesigner.props")
        .missing("Press T and N to show the parts on both sides of the preview.");
    finished_step(t, "Find any command",
                  "Press F3 or Ctrl F to open the command search. Type a few letters of what you want, such as "
                  "game material or export, and press Enter.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.search")
        .missing(FILE_MISSING);
    finished_step(t, "The menus of RUT",
                  "File, Application menus and ribbon shows or hides the menus and the row of modules at the top of "
                  "RUT.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.shell")
        .missing(FILE_MISSING);
}

// -------------------------------------------------------------------------------------------------------------- code
RSR_TUTORIAL("reshader.read_code", "reshader", "Read the code", "What the Code panel shows.")
{
    begin(t);
    finished_step(t, "HLSL",
                  "HLSL is the programming language these shaders are written in. ReShader writes the code from your "
                  "effects after every change. You cannot edit it here, but Copy takes all of it.")
        .open("reshader.tab", "hlsl")
        .target("reshader.code")
        .missing(CODE_MISSING);
    finished_step(t, "Pixel shader", "Pixel shader is the short part that comes from your effects. It is the best place "
                                     "to start reading, because each effect has its own lines.")
        .open("reshader.tab", "hlsl")
        .target("reshader.code_view")
        .focus("reshader.code")
        .missing(CODE_MISSING)
        .action("Click Pixel shader.")
        .on_state("reshader.code_surface");
    finished_step(t, "Compiled for the game",
                  "This is the complete pixel shader for the game. It runs for each pixel that the surface covers on "
                  "screen and calculates its colour. It contains your part plus everything the game needs around it.")
        .open("reshader.tab", "hlsl")
        .target("reshader.code_view")
        .focus("reshader.code")
        .missing(CODE_MISSING)
        .action("Click Compiled for the game.")
        .on_state("reshader.code_game");
    finished_step(t, "Preview only", "This is the version of the shader that draws the preview in ReShader. The game does "
                                     "not use it.")
        .open("reshader.tab", "hlsl")
        .target("reshader.code_view")
        .focus("reshader.code")
        .missing(CODE_MISSING)
        .action("Click Preview only.")
        .on_state("reshader.code_preview");
    finished_step(t, "The checks",
                  "The lines under the code say whether the preview compiles, whether all textures are assigned, and "
                  "whether the shader is compiled for the game. Click a line to see more about it.")
        .open("reshader.tab", "hlsl")
        .target("reshader.state")
        .missing(CODE_MISSING);
    finished_step(t, "Shader details",
                  "Shader details holds the shader family, the game material and the vertex shader, with the results of "
                  "the last compile under them.")
        .open("reshader.tab", "hlsl")
        .target("reshader.details")
        .focus("reshader.code")
        .missing("Shader details is at the bottom of the Code panel.")
        .action("Click Shader details.")
        .on_state("reshader.tab_compile")
        .press("reshader.details");
    finished_step(t, "Compile output",
                  "Compiling translates the HLSL code into the binary form that the game loads and the graphics driver "
                  "accepts. Errors, the files that were made and the log appear here.")
        .open("reshader.tab", "compile")
        .target("reshader.code")
        .missing(CODE_MISSING);
    finished_step(t, "Game check",
                  "The game passes textures and buffers to a shader, each in its own slot. This page shows whether "
                  "your shader reads them from the same slots as the one of the game material. Programmers call this "
                  "the ABI, short for application binary interface.")
        .open("reshader.tab", "compile")
        .target("kit.segment.bottom-tabs.Game check")
        .focus("reshader.code")
        .missing("The tabs are in Shader details, on the Code panel.")
        .action("Click Game check.")
        .on_state("reshader.tab_abi")
        .press("kit.segment.bottom-tabs.Game check");
    finished_step(t, "Uber layout",
                  "The uber buffer is a constant buffer, a block of numbers that a material passes to its shader. This "
                  "table has 1 row for each value in it.")
        .open("reshader.tab", "abi")
        .target("kit.segment.bottom-tabs.Uber layout")
        .focus("reshader.code")
        .missing("The tabs are in Shader details, on the Code panel.")
        .action("Click Uber layout.")
        .on_state("reshader.tab_uber")
        .press("kit.segment.bottom-tabs.Uber layout");
    finished_step(t, "The columns",
                  "Field is the name and Type is the data type, for example float3 for 3 numbers. Offset is the "
                  "position in the buffer and Size is the length, both in bytes. Source says whether the value belongs "
                  "to this shader or was already in the shader of the game material, where RUT keeps it in its place.")
        .open("reshader.tab", "uber")
        .target("reshader.code")
        .missing("The table is in Shader details, on the tab Uber layout.");
}

// ------------------------------------------------------------------------------------------------------------- files
RSR_TUTORIAL("reshader.files", "reshader", "Save, open and drop files", "Keep your shaders and bring files in.")
{
    begin(t);
    layers_step(t, "What a shader file is",
                "A shader is saved as a small text file ending in .json. It holds the family, the effects, their values "
                "and their connections. Images are not stored in it, only the paths to them.")
        .target("kit.header_menu.File")
        .missing(FILE_MISSING);
    layers_step(t, "Save",
                "Save writes to the file you opened. The first time you save a new shader, RUT asks where to "
                "put it. Ctrl and S does the same.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.save")
        .missing(FILE_MISSING)
        .action("Open File and click Save. It saves the practice file.")
        .on_state("reshader.saved");
    layers_step(t, "Save as",
                "This saves the shader under a new name. Use it before a large change, so that you can go back. RUT "
                "asks where to save it, so there is no need to click it now.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.save_as")
        .missing("Save as... is in the File menu.");
    layers_step(t, "New",
                "This closes the shader and its game material and opens the start page. When there are unsaved changes, "
                "it first asks whether to save them. There is no need to click it now.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.new")
        .missing("New is in the File menu.");
    layers_step(t, "Open another shader",
                "Open... asks for a file, and Ctrl and O does the same. You can also drag a shader file from "
                "Windows onto ReShader.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.open")
        .missing(FILE_MISSING)
        .action("Click Do it for me, or choose File, Open... and pick the file below.")
        .path(FINISHED)
        .on_state("reshader.example.finished")
        .wait_state("reshader.idle")
        .request("reshader.load_example", FINISHED);
    t.step("What you can drop on ReShader",
           "A .json file opens as a shader. A .msw file takes the place of the game material. An image goes to "
           "the selected effect if that effect uses one. A .hlsl file becomes the vertex shader, the program that calculates where "
           "each corner of a model appears.")
        .target("reshader.status")
        .missing("The status bar at the bottom of ReShader shows a short reminder of this.");
    t.step("The work folder",
           "Open work folder opens the folder where RUT keeps the files of this shader while it compiles. Each shader "
           "name has its own folder. It opens in Windows Explorer.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.work")
        .missing("Open work folder is in the File menu.");
}

// ------------------------------------------------------------------------------------------------------------- build
RSR_TUTORIAL("reshader.build", "reshader", "Compile and check a shader",
             "Start from a game material, compile, and read the result.")
{
    begin(t);
    t.step("From preview to game file",
           "The preview only needs your effects. A shader for the game also needs a game material of the same kind. RUT "
           "follows the input layout of its shader, so that yours receives its textures and values where it expects "
           "them.");
    finished_step(t, "Load a shader set",
                  "A shader set pairs the vertex shader and the pixel shader that a material uses. It is stored in a "
                  ".msw file. RUT made this one from its own code for this tutorial. Reading it can take a few seconds.")
        .open("reshader.tab", "compile")
        .target("reshader.reference")
        .focus("reshader.state")
        .missing("Game material is in Shader details, on the Code panel.")
        .action("Click Do it for me, or choose File, Start from a shader set file... and pick the file below.")
        .path(REFERENCE)
        .on_state("reshader.reference_loaded")
        .request("reshader.load_reference", REFERENCE)
        .wait_state("reshader.reference_loaded");
    reference_step(t, "Use a material of the game",
                   "For real work, choose File, Start from a game material... and pick one that is close to what you "
                   "want to make. It needs the game files on your computer. Your effects stay as they are.")
        .target("kit.header_menu.File")
        .focus("reshader.menu.open_reference")
        .missing(FILE_MISSING);
    reference_step(t, "Compile",
                   "From now on, RUT compiles for the game after each change. Compile does it at once, and so do Ctrl "
                   "and Enter. The files go to the work folder and do not touch the game.")
        .open("reshader.tab", "compile")
        .target("reshader.menu.compile")
        .focus("reshader.state")
        .focus("reshader.status")
        .missing("Compile is at the top right of the Code panel.")
        .action("Click Compile, or wait until it is done.")
        .on_state("reshader.build_done");
    reference_step(t, "Read the result",
                   "These are the files that were made. Shaderset is the finished shader set, and pixel is your pixel "
                   "shader. Click a name to open its folder.")
        .open("reshader.tab", "compile")
        .target("reshader.code")
        .missing(CODE_MISSING);
    reference_step(t, "Red lines",
                   "Red text is an error. Start with the first line, because later ones often follow from it.")
        .open("reshader.tab", "compile")
        .target("reshader.code")
        .focus("reshader.status")
        .missing(CODE_MISSING);
    reference_step(t, "The Game check",
                   "The first line says whether the game can use your shader. Below it, the report shows how each "
                   "input is matched with the shader of the game material. If something does not match, compiling "
                   "stops, because the game could show wrong colours or crash.")
        .open("reshader.tab", "abi")
        .target("reshader.code")
        .missing("The check is in Shader details, on the tab Game check.");
}

// ------------------------------------------------------------------------------------------------------------ export
RSR_TUTORIAL("reshader.export", "reshader", "Export and use the shader", "Write the shader file and learn where it goes next.")
{
    begin(t);
    reference_step(t, "When you can export",
                   "Export files stays grey until 3 things are true: the effects have no errors, the name is valid, and "
                   "a game material is chosen. All 3 are done here.")
        .open("reshader.show", "code")
        .target("reshader.export")
        .focus("reshader.state")
        .missing("Export files is at the bottom of the Code panel.");
    reference_step(t, "Export the shader",
                   "RUT asks for a folder and writes the shader there. Use the practice folder below. RUT never "
                   "replaces an older export. It adds a new number instead.")
        .open("reshader.show", "code")
        .target("reshader.export")
        .focus("reshader.status")
        .missing("Export files is at the bottom of the Code panel.")
        .action("Click Export files, pick the folder below, and wait until it is done.")
        .path("reshader/out")
        .on_state("reshader.exported");
    reference_step(t, "Your files",
                   "Click the name next to shaderset to see the file in Windows Explorer. This export is only for "
                   "learning. For the game, start from a game material instead of the practice one.")
        .open("reshader.tab", "compile")
        .target("reshader.code")
        .missing(CODE_MISSING);
    reference_step(t, "Use on a material",
                   "A shader has no effect in the game until a material uses it. A material combines a shader set with "
                   "textures and settings. Use on a material compiles your shader if needed and opens ReDesign with it "
                   "filled in. There is no need to click it now, because it would change what is open there.")
        .target("kit.header.primary")
        .focus("shell.ribbon.redesign")
        .missing("Use on a material is the coloured button at the top right of ReShader.");
    reference_step(t, "Pack into RPAKs",
                   "An RPAK is a package file that the game loads. Pack into RPAKs also needs the description of a game "
                   "material, which this practice shader does not have. There is no need to click it now.")
        .open("reshader.show", "code")
        .target("reshader.menu.pack")
        .missing("Pack into RPAKs is at the bottom of the Code panel.");
    reference_step(t, "Parameters",
                   "The Parameters tab changes the numbers a finished shader uses without compiling it again. It has its "
                   "own tutorials.")
        .target("reshader.tab.parameters")
        .missing("The tabs are at the top of ReShader.");
}

// ---------------------------------------------------------------------------------------------------------- messages
RSR_TUTORIAL("reshader.messages", "reshader", "Checks and messages", "What ReShader tells you, and what to do about it.")
{
    begin(t);
    finished_step(t, "The checks",
                  "The lines under the code answer 1 question: can this shader be used in the game? Green is good, gold "
                  "is something missing, and red needs your attention.")
        .open("reshader.tab", "hlsl")
        .target("reshader.state")
        .missing(CODE_MISSING);
    finished_step(t, "Make a mistake",
                  "A shader name can contain lower case letters, digits and _, but it cannot begin with a digit. Try it "
                  "and look at the checks.")
        .open("reshader.tab", "hlsl")
        .target("reshader.name")
        .focus("reshader.state")
        .missing("The name field is at the top of ReShader, after File.")
        .action("Type 1glow as the name.")
        .on_state("reshader.name_bad")
        .request("reshader.set_name", "1glow");
    finished_step(t, "The name must start with a lower case letter",
                  "The red line says what is wrong. While it is shown, the shader cannot be exported. Put a letter "
                  "first to clear it.")
        .open("reshader.tab", "hlsl")
        .target("reshader.name")
        .focus("reshader.state")
        .missing("The name field is at the top of ReShader, after File.")
        .action("Type glow1 as the name.")
        .on_state("reshader.name_ok")
        .request("reshader.set_name", "glow1");
    finished_step(t, "Reading the game shader",
                  "This line appears for a few seconds after you pick a game material. RUT is reading which textures "
                  "and values its shader expects. If that fails, the reason is shown in red. Your effects are safe: pick "
                  "another game material.")
        .open("reshader.tab", "compile")
        .target("reshader.state")
        .focus("reshader.reference")
        .missing(CODE_MISSING);
    finished_step(t, "Preview errors",
                  "A red line that starts with Preview means that the preview cannot be compiled. Click it to read the "
                  "whole error. Reverse your last change, or switch effects off until the line disappears.")
        .open("reshader.tab", "hlsl")
        .target("reshader.state")
        .missing(CODE_MISSING);
    start_step(t, "An empty preview",
               "When there is nothing to draw, the preview says what to do next. Add an effect to start means that the "
               "shader has no effects. Connect an effect to a material output to see it means that nothing reaches an "
               "output such as Albedo. The outputs are on the right.")
        .open("reshader.show", "all")
        .target("reshader.preview")
        .focus("reshader.library")
        .focus("reshader.properties")
        .missing(PREVIEW_MISSING);
    start_step(t, "No shader families found",
               "No shader families found in engine/res/designer means that the effect files of RUT are missing. Put the "
               "folder engine/res/designer back, then use File, Reload effects.")
        .target("reshader.preview")
        .focus("kit.header_menu.File")
        .missing(PREVIEW_MISSING);
    finished_step(t, "The status bar",
                  "The strip at the bottom says Compiling for the game while RUT works and Ready when it is done. If a "
                  "texture is missing it names the effect, and after a problem it shows the first line of the error in "
                  "red.")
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
        .missing(PREVIEW_MISSING);
    finished_step(t, "The effects", "T hides and shows the list of effects.")
        .target("reshader.preview")
        .focus("reshader.library")
        .missing(PREVIEW_MISSING)
        .action("Press T.")
        .on_state("reshader.library_hidden")
        .request("reshader.hide", "library");
    finished_step(t, "The effects again", "Press the same key to bring it back.")
        .target("reshader.preview")
        .missing(PREVIEW_MISSING)
        .action("Press T again.")
        .on_state("reshader.library_shown")
        .request("reshader.show", "library");
    finished_step(t, "Large preview", "Ctrl and Space hides everything except the preview.")
        .target("reshader.preview")
        .missing(PREVIEW_MISSING)
        .action("Press Ctrl and Space.")
        .on_state("reshader.maximized")
        .request("shaderworkspace.view", "maximize");
    finished_step(t, "Normal size", "The same keys bring everything else back.")
        .target("reshader.preview")
        .missing(PREVIEW_MISSING)
        .action("Press Ctrl and Space again.")
        .on_state("reshader.not_maximized")
        .request("shaderworkspace.view", "maximize");
    finished_step(t, "The rest",
                  "N hides the right side. O turns the view, L turns the light, and Home resets both. Ctrl and S "
                  "saves, Ctrl and O opens, and Ctrl and Enter compiles. Press F3 or Ctrl F to search for a command.")
        .target("kit.header_menu.File")
        .missing(FILE_MISSING);
}
} // namespace
