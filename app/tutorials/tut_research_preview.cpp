// ReSearch tutorials, second part: every kind of preview. The example files and lessons are in tut_research.cpp.
#include "foundation/ui_tutorial.hpp"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

void begin(Tutorial &t)
{
    t.examples("research");
    t.unsaved("research.unsaved");
}
// Each step selects its asset by itself, so a reader can jump to any step.
Step texture_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .need("research.open.pack", "This step uses the example package.")
        .open("research.select", "txtr:texture/tutorial/crate_col.rpak");
}
Step material_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .need("research.open.pack", "This step uses the example package.")
        .open("research.select", "matl:material/tutorial/plate.rpak");
}
Step crate_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .need("research.open.models", "This step uses the example models.")
        .open("research.select", "mdl_:mdl/tutorial/crate.rmdl");
}
Step arm_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .need("research.open.models", "This step uses the example models.")
        .open("research.select", "mdl_:mdl/tutorial/arm.rmdl");
}
Step table_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .need("research.open.pack", "This step uses the example package.")
        .open("research.select", "dtbl:datatable/tutorial/supplies.rpak");
}
Step sound_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .need("research.open.sound", "This step uses the example sound.")
        .open("research.select", "wav:tutorial_tone");
}
Step effect_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .need("research.open.effects", "This step uses the example effect.")
        .open("research.select", "efct:tutorial_fountain");
}

// =================================================================================================== 5. textures
RSR_TUTORIAL("research.textures", "research", "Look at textures",
             "Zoom, view single colour channels and smaller sizes, and use the classic view.")
{
    begin(t);

    t.step("What a texture is",
           "A texture is an image the game applies to a surface. Some textures hold the visible colours. Others store "
           "data about the surface, for example how rough it is or which way its small details face.");

    t.step("Select a texture", "This is the texture on the sides of a wooden crate.")
        .need("research.open.pack", "This step uses the example package.")
        .target("research.asset.5dbcb7fd68b6c0a6")
        .focus("research.panel.preview")
        .action("Click the marked row.")
        .missing("The row is in the list on the left. Clear the search box if you cannot see it.")
        .open("research.table", "off")
        .open("research.show", "txtr:texture/tutorial/crate_col.rpak")
        .on_state("research.selected.texture")
        .press("research.asset.5dbcb7fd68b6c0a6");

    texture_step(t, "Zoom and move",
                 "Turn the mouse wheel over the picture to zoom, and drag to move it. Zoom in far enough to see single "
                 "pixels.")
        .target("textureinspector.canvas")
        .action("Turn the mouse wheel over the picture.")
        .missing("The picture is in the middle of ReSearch. Click \"Texture inspector\" if you see the classic view.")
        .on_state("textureinspector.zoomed");

    texture_step(t, "View 1 channel",
                 "An image is made of channels: R is red, G is green, B is blue and A is alpha, which often means how "
                 "opaque a pixel is. You can view each channel on its own.")
        .target("textureinspector.channel.R")
        .focus("textureinspector.canvas")
        .action("Click R.")
        .missing("The channel buttons are above the picture.")
        .on_click()
        .press("textureinspector.channel.R");

    texture_step(t, "All channels again", "RGBA shows all channels together.")
        .target("textureinspector.channel.RGBA")
        .focus("textureinspector.canvas")
        .action("Click RGBA.")
        .missing("The channel buttons are above the picture.")
        .on_click()
        .press("textureinspector.channel.RGBA");

    texture_step(t, "Smaller copies",
                 "A texture usually also holds smaller copies of itself, called mips. The game uses a smaller copy "
                 "when the surface is far away. Click a copy to view it.")
        .target("textureinspector.mips")
        .focus("textureinspector.canvas")
        .missing("The copies are beside or below the picture. They are hidden when there is little room.");

    texture_step(t, "Facts about the texture", "Here you see the size, the format and other facts about the texture.")
        .target("textureinspector.facts")
        .focus("textureinspector.canvas")
        .missing("The facts are near the picture. They are hidden when there is little room.");

    texture_step(t, "Classic view",
                 "The classic view is a simpler way to view a texture. It can also step through layers. A texture with "
                 "several layers opens in it automatically.")
        .target("research.texture_view")
        .focus("research.panel.preview")
        .action("Click \"Classic view (layers)\".")
        .missing("The link is above the picture.")
        .on_state("research.classic_view")
        .press("research.texture_view");

    texture_step(t, "Alpha in the classic view",
                 "This check box shows or ignores transparency. The checker pattern behind the picture makes the "
                 "transparent parts easy to see.")
        .target("research.texture_alpha")
        .focus("research.texture_checker")
        .action("Click the check box.")
        .missing("The check box is only in the classic view.")
        .on_edit();

    texture_step(t, "Back to the inspector", "The inspector is the better choice for most textures.")
        .target("research.texture_view")
        .focus("research.panel.preview")
        .action("Click \"Texture inspector\".")
        .missing("The link is above the picture.")
        .on_state("research.inspector_view")
        .press("research.texture_view");

    t.step("Where to go next", "Materials combine textures to describe a surface. They are the subject of the next "
                               "tutorial.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}

// ================================================================================================== 6. materials
RSR_TUTORIAL("research.materials", "research", "Materials and shaders",
             "View a material on a ball or a cube, find its textures and learn what shaders are.")
{
    begin(t);

    t.step("What a material is",
           "A material tells the game how a surface looks. It names its shaders and the textures they use. A shader is "
           "a program that runs on the graphics card. One kind, the pixel shader, works out the colour of each pixel.");

    t.step("Select the plate", "This material looks like a metal plate.")
        .need("research.open.pack", "This step uses the example package.")
        .target("research.asset.d742a896921af8ef")
        .focus("research.panel.preview")
        .action("Click the plate row.")
        .missing("The row is in the list on the left. Clear the search box if you cannot see it.")
        .open("research.table", "off")
        .open("research.show", "matl:material/tutorial/plate.rpak")
        .on_state("research.selected.material")
        .press("research.asset.d742a896921af8ef");

    material_step(t, "Change the shape",
                  "The material is shown on a ball or a cube. The link names the shape you get next.")
        .target("research.material_shape")
        .focus("research.panel.preview")
        .action("Click the link to change the shape.")
        .missing("The link says Cube or Sphere and is above the preview.")
        .on_click()
        .press("research.material_shape");

    material_step(t, "Change it back", "A ball is good for judging shine. A cube is good for flat sides and corners.")
        .target("research.material_shape")
        .focus("research.panel.preview")
        .action("Click the link again.")
        .missing("The link says Cube or Sphere and is above the preview.")
        .on_click()
        .press("research.material_shape");

    material_step(t, "What it is made of",
                  "The Details tab has \"Dependencies\", the assets this material needs, such as its textures and its "
                  "shader set. \"Used by\" is the reverse: the assets that need this one.")
        .target("research.panel.info")
        .action("Click Details, or click Do it for me.")
        .missing("The Details tab is in the info panel on the right.")
        .on_state("research.tab.details")
        .request("research.info_tab", "details");

    t.step("Find the shader set",
           "A shader set ties together the 2 main shaders of a material. The vertex shader works out where the corner "
           "points of the model go on screen. The pixel shader works out the colours.")
        .need("research.open.pack", "This step uses the example package.")
        .target("research.asset.a015938f70a7f535")
        .focus("research.panel.preview")
        .action("Click the marked row.")
        .missing("The row is in the list on the left. Clear the search box if you cannot see it.")
        .open("research.table", "off")
        .open("research.show", "shds:shaderset/tutorial/plate.rpak")
        .on_state("research.selected.shader")
        .press("research.asset.a015938f70a7f535");

    t.step("Reading shaders",
           "A package holds shaders in compiled form, so the text you see is made from that compiled code and is not "
           "the original source. To change or build shaders, use the ReShader module.")
        .need("research.open.pack", "This step uses the example package.")
        .target("research.panel.preview")
        .missing("The preview is the large area in the middle of ReSearch.")
        .open("research.select", "shds:shaderset/tutorial/plate.rpak");

    t.step("Where to go next", "Next, look at models, which use these materials.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}

// ===================================================================================================== 7. models
RSR_TUTORIAL("research.models", "research", "Look at 3D models",
             "Turn a model around, change how it is drawn, and see its bones, collision and facts.")
{
    begin(t);

    t.step("Select the crate", "A model is a 3D shape, usually made of many small triangles.")
        .need("research.open.models", "This step uses the example models.")
        .target("research.asset.b7ed9a2c31c4e13e")
        .focus("research.panel.preview")
        .action("Click the crate row.")
        .missing("The row is in the list on the left. Clear the search box if you cannot see it.")
        .open("research.table", "off")
        .open("research.show", "mdl_:mdl/tutorial/crate.rmdl")
        .on_state("research.selected.model")
        .press("research.asset.b7ed9a2c31c4e13e");

    crate_step(t, "Look around", "Drag in the preview to turn the view. Turn the mouse wheel to move closer or further "
                                 "away.")
        .target("research.canvas")
        .action("Drag in the preview, then click Next.")
        .missing("The model is in the middle of ReSearch.");

    crate_step(t, "Frame", "If you get lost, this button brings the whole model back into view.")
        .target("kit.icon_button.reset-cam")
        .focus("research.canvas")
        .action("Click the Frame button.")
        .missing("The button is in the bar at the top. It is hidden when the window is narrow.")
        .on_click();

    crate_step(t, "Wireframe", "Wireframe draws only the edges of the triangles. It shows how detailed a model is.")
        .target("kit.icon_button.Wireframe")
        .focus("research.canvas")
        .action("Click the Wireframe button.")
        .missing("The button is in the bar at the top. If the window is narrow, use the Shading menu.")
        .on_click();

    crate_step(t, "Textured", "Textured is the normal look with all materials. Solid shows the shape without them.")
        .target("kit.icon_button.Textured")
        .focus("research.canvas")
        .action("Click the Textured button.")
        .missing("The button is in the bar at the top. If the window is narrow, use the Shading menu.")
        .on_click();

    crate_step(t, "Collision",
               "Collision geometry is a simpler, invisible shape. The game uses it to stop players and bullets.")
        .target("kit.icon_toggle.collision")
        .focus("research.canvas")
        .action("Click the \"Collision geometry\" button.")
        .missing("The button is in the bar at the top. It is hidden when the window is narrow.")
        .on_edit()
        .set_bool("kit.icon_toggle.collision", true);

    crate_step(t, "Collision off", "Turn it off to see the normal model again.")
        .target("kit.icon_toggle.collision")
        .focus("research.canvas")
        .action("Click the \"Collision geometry\" button again.")
        .missing("The button is in the bar at the top. It is hidden when the window is narrow.")
        .on_edit()
        .set_bool("kit.icon_toggle.collision", false);

    crate_step(t, "Model facts",
               "This tab counts triangles, bones, materials, skins and more. If a model has body groups, which are parts "
               "you can swap, you choose them here.")
        .target("research.panel.info")
        .focus("research.canvas")
        .missing("The info panel is on the right of ReSearch.")
        .open("research.info_tab", "asset");

    crate_step(t, "Its materials", "The Materials tab lists the materials the model uses.")
        .target("research.panel.info")
        .action("Click Materials, or click Do it for me.")
        .missing("The Materials tab is in the info panel on the right.")
        .on_state("research.tab.materials")
        .request("research.info_tab", "materials");

    crate_step(t, "Missing materials",
               "If a model looks plain or grey, its materials are often in another package. Open that package too, and "
               "the model can find them. The example materials are in tutorial_pack.rpak.")
        .target("research.canvas")
        .path("research/tutorial_pack.rpak")
        .missing("The model is in the middle of ReSearch.")
        .action("Click Do it for me to open the package with the materials.")
        .on_state("research.open.pack")
        .request("research.open", "research/tutorial_pack.rpak");

    crate_step(t, "Save a picture", "\"Save PNG\" saves the preview as an image. RUT asks where to put it.")
        .target("kit.icon_button.save-preview")
        .focus("research.canvas")
        .missing("The button is on the preview.");

    t.step("Where to go next", "The next tutorial uses a model that moves.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}

// ================================================================================================= 8. animations
RSR_TUTORIAL("research.animation", "research", "Play animations",
             "Bones, sequences, the timeline and playback speed.")
{
    begin(t);

    t.step("Select the arm",
           "This model has bones. A bone moves the part of the model attached to it. All the bones together are called "
           "a skeleton or rig.")
        .need("research.open.models", "This step uses the example models.")
        .target("research.panel.list")
        .focus("research.panel.preview")
        .action("Click the arm model, or click Do it for me.")
        .missing("The row is in the list on the left. Clear the search box if you cannot see it.")
        .open("research.table", "off")
        .open("research.show", "mdl_:mdl/tutorial/arm.rmdl")
        .on_state("research.selected.model")
        .request("research.select", "mdl_:mdl/tutorial/arm.rmdl");

    arm_step(t, "Show the bones", "The bones are drawn as lines on top of the model.")
        .target("kit.icon_toggle.bones")
        .focus("research.canvas")
        .action("Click the Bones button.")
        .missing("The button is in the bar at the top. It is hidden when the window is narrow.")
        .on_edit()
        .set_bool("kit.icon_toggle.bones", true);

    arm_step(t, "Open the sequences", "A sequence is an animation the model can play, such as standing, walking or "
                                      "waving.")
        .target("research.panel.info")
        .action("Click Sequences, or click Do it for me.")
        .missing("The Sequences tab is in the info panel on the right.")
        .on_state("research.tab.sequences")
        .request("research.info_tab", "sequences");

    arm_step(t, "Play a sequence", "Click a row to play that sequence on the model.")
        .target("research.sequence.0")
        .focus("research.canvas")
        .action("Click the first sequence.")
        .missing("The rows are in the Sequences tab on the right. Clear the filter box there if the list is empty.")
        .open("research.info_tab", "sequences")
        .on_state("research.sequence_on")
        .press("research.sequence.0");

    arm_step(t, "Find a sequence", "Large models can have hundreds of sequences. Type part of a name here to narrow "
                                   "the list.")
        .target("research.sequence_filter")
        .focus("research.panel.info")
        .action("Type idle.")
        .missing("The box says \"Filter sequences\" and is in the Sequences tab on the right.")
        .open("research.info_tab", "sequences")
        .on_edit()
        .type("research.sequence_filter", "idle");

    arm_step(t, "Pause", "The bar under the model works like a video player. The Space key also plays and pauses.")
        .need("research.sequence_on", "Click a sequence in the Sequences tab first.")
        .target("kit.icon_button.play")
        .focus("research.canvas")
        .action("Click the pause button.")
        .missing("The bar is under the model. It appears when a sequence is selected.")
        .on_state("research.paused");

    arm_step(t, "Move through time", "Drag this bar to view any moment. The time and the frame number are beside it.")
        .need("research.sequence_on", "Click a sequence in the Sequences tab first.")
        .target("research.seek")
        .focus("research.canvas")
        .action("Drag the bar, then click Next.")
        .missing("The bar is under the model. It appears when a sequence is selected.");

    arm_step(t, "Slow motion", "Speed 1 is normal. Smaller numbers are slower.")
        .need("research.sequence_on", "Click a sequence in the Sequences tab first.")
        .target("research.speed")
        .focus("research.canvas")
        .action("Change the speed.")
        .missing("Speed is in the bar under the model.")
        .on_edit()
        .set_float("research.speed", 0.5f);

    arm_step(t, "Bind pose",
             "The bind pose is the pose the model was built in, before any animation. \"Bind pose\" in the bar turns "
             "the animation off.")
        .target("research.panel.preview")
        .action("Click \"Bind pose\" under the model.")
        .missing("The button is in the bar under the model.")
        .on_state("research.bind_pose");

    t.step("Send to Blender",
           "Blender is a free 3D program. \"Send to Blender\" sends the model with the sequences you mark in the "
           "Sequences tab. Blender must be installed, but you do not need it for this tutorial.")
        .target("research.panel.info")
        .missing("The info panel is on the right of ReSearch.");

    t.step("Where to go next", "To build or change models and animations, use the ReMDL module.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}

// ===================================================================================================== 9. tables
RSR_TUTORIAL("research.tables", "research", "Tables, text and small edits",
             "Read a data table, change a value as a draft, and read text from a VPK.")
{
    begin(t);

    t.step("Select the table",
           "A data table is a list of values the game reads, like a small spreadsheet. This example lists supplies.")
        .need("research.open.pack", "This step uses the example package.")
        .target("research.asset.74db0018930f66f6")
        .focus("research.panel.preview")
        .action("Click the marked row.")
        .missing("The row is in the list on the left. Clear the search box if you cannot see it.")
        .open("research.table", "off")
        .open("research.show", "dtbl:datatable/tutorial/supplies.rpak")
        .on_state("research.selected.table")
        .press("research.asset.74db0018930f66f6");

    table_step(t, "Read the table", "Each row is 1 supply. The columns are its name, count, weight and whether it is "
                                    "fragile.")
        .target("research.values")
        .missing("The table is in the middle of ReSearch.");

    table_step(t, "Change a value",
               "You can change values here. The change is only a draft, and the package on your disk stays as it is "
               "until you save.")
        .target("research.cell.0.1")
        .focus("research.values")
        .action("Change the count of crate_small to 12.")
        .missing("The box is in the first row of the table, under count.")
        .on_state("research.draft")
        .type("research.cell.0.1", "12");

    table_step(t, "Pending changes", "This button counts your drafts. Click it to open a small window with the ways to "
                                     "save them.")
        .need("research.draft", "Change a value in the table first.")
        .target("research.pending")
        .focus("research.values")
        .action("Click the button to see the choices.")
        .missing("The button is in the bar at the top. It only appears when there is a draft.")
        .on_click()
        .press("research.pending");

    table_step(t, "How to save",
               "\"Save patched RPak\" can write a new copy, which is the safe choice. \"Overwrite original\" changes the "
               "package you opened. Never overwrite the files of a game without a backup.")
        .target("research.save_patched")
        .focus("research.values")
        .missing("The button is above the table.");

    table_step(t, "Undo a draft",
               "\"Reset draft\" restores the value from the package. The info panel lists every draft under \"Patch "
               "drafts\".")
        .need("research.draft", "Change a value in the table first.")
        .target("research.reset_draft")
        .focus("research.panel.info")
        .action("Click \"Reset draft\".")
        .missing("The button is in the info panel on the right, under \"Patch drafts\".")
        .open("research.info_tab", "asset")
        .on_state("research.no_draft")
        .press("research.reset_draft");

    t.step("Read a text file",
           "Packages also hold text, such as scripts and settings. This VPK has a VMT, which is a material written as "
           "text.")
        .need("research.open.vpk", "This step uses the example VPK.")
        .target("research.panel.list")
        .focus("research.panel.preview")
        .action("Click the file crate.vmt in the list, or click Do it for me.")
        .missing("The list is the panel on the left of ReSearch.")
        .open("research.table", "off")
        .open("research.show", "vmt:crate")
        .on_state("research.selected.text")
        .request("research.select", "vmt:crate");

    t.step("Search in the text",
           "Open the Edit menu at the top and choose \"Find text\". A search box opens for the text you are reading. "
           "Upper and lower case do not matter.")
        .need("research.open.vpk", "This step uses the example VPK.")
        .target("research.panel.preview")
        .missing("The text is in the middle of ReSearch.")
        .open("research.select", "vmt:crate");

    t.step("Where to go next", "To build new packages, use the RePackage module.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}

// ===================================================================================================== 10. sound
RSR_TUTORIAL("research.sound", "research", "Listen to sounds", "Play a sound and learn about sound banks.")
{
    begin(t);

    t.step("Select the sound", "A sound plays as soon as you select it, so check your volume first.")
        .need("research.open.sound", "This step uses the example sound.")
        .target("research.panel.list")
        .focus("research.panel.preview")
        .action("Click tutorial_tone in the list, or click Do it for me.")
        .missing("The list is the panel on the left of ReSearch.")
        .open("research.table", "off")
        .open("research.show", "wav:tutorial_tone")
        .on_state("research.selected.sound")
        .request("research.select", "wav:tutorial_tone");

    sound_step(t, "The player",
               "Use Play and Pause to listen again. Stop returns to the start.")
        .target("research.panel.preview")
        .action("Play the sound again, then click Next.")
        .missing("The player is in the middle of ReSearch.");

    sound_step(t, "Volume and Loop", "Volume only changes what you hear in RUT, not the file. Loop repeats the sound.")
        .target("research.panel.preview")
        .missing("The player is in the middle of ReSearch.");

    t.step("Sound banks",
           "Games keep their sounds in banks. A bank file ends in .mbnk, and the sound data is in .mstr files beside "
           "it. Open the .mbnk with the plus, and each sound event becomes a row. There is no example bank, because "
           "that needs files from a game.")
        .target("research.open_packages")
        .focus("research.panel.list")
        .missing("The plus icon is beside PACKAGES in the panel on the left.");

    t.step("Silent events",
           "Some events in a bank make no sound of their own. To hide them, use \"Hide silent events\" under Options "
           "in the details table.")
        .target("research.table_options")
        .missing("Options is above the details table.")
        .open("research.table", "on");

    t.step("Where to go next", "To change sounds or build banks, use the ReAudition module.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}

// =================================================================================================== 11. effects
RSR_TUTORIAL("research.effects", "research", "Effects and game menus",
             "Play a particle effect, and learn how to open a RUI, the game's menu format.")
{
    begin(t);

    t.step("Select the effect",
           "A particle effect draws many small images to create water, fire or smoke. This one is a small fountain.")
        .need("research.open.effects", "This step uses the example effect.")
        .target("research.asset.4d7dd860dcc3efb4")
        .focus("research.panel.preview")
        .action("Click the row tutorial_fountain.")
        .missing("The row is in the list on the left. Clear the search box if you cannot see it.")
        .open("research.table", "off")
        .open("research.show", "efct:tutorial_fountain")
        .on_state("research.selected.effect")
        .press("research.asset.4d7dd860dcc3efb4");

    effect_step(t, "Watch it", "The effect plays in the middle. Drag to turn the view.")
        .target("research.panel.preview")
        .missing("The preview is the large area in the middle of ReSearch.");

    effect_step(t, "Pause it", "The bar under the effect has controls to play, pause, restart and repeat it.")
        .target("kit.icon_button.play")
        .focus("research.panel.preview")
        .action("Click the pause button.")
        .missing("The bar is under the effect.")
        .on_state("research.paused");

    effect_step(t, "Play it again", "Click play to continue. The restart button beside it starts the effect from the "
                                    "beginning.")
        .target("kit.icon_button.play")
        .focus("research.panel.preview")
        .action("Click the play button.")
        .missing("The bar is under the effect.")
        .on_state("research.playing");

    effect_step(t, "Effect facts",
                "The info panel shows facts under \"Particle effect\". An effect can start other effects, which are "
                "listed under \"Child hierarchy\".")
        .target("research.panel.info")
        .missing("The info panel is on the right of ReSearch.")
        .open("research.info_tab", "asset");

    effect_step(t, "Edit in ReIgnite",
                "\"Edit in ReIgnite\" opens the effect in the module that can change it. Do not click it now, because "
                "it leaves this module.")
        .target("kit.button.Edit in ReIgnite")
        .focus("research.panel.info")
        .missing("The button is in the info panel on the right.")
        .open("research.info_tab", "asset");

    t.step("What a RUI is",
           "A RUI is a menu, a sign or part of the game's on-screen display. In a package, it is an asset of the type "
           "ui. It is stored as compiled code and data, not as a picture.");

    t.step("Decompile & Preview RUI",
           "Select a ui asset from a game package, and the info panel shows \"Decompile & Preview RUI\". It turns the "
           "compiled RUI back into parts you can read and opens the preview. There is no example, because that needs a "
           "package from a game.")
        .target("research.panel.info")
        .missing("The info panel is on the right of ReSearch.");

    t.step("RUI copies",
           "The same RUI can be in several packages, and the list hides these copies. To see them, use \"Show RUI "
           "package copies\" in the \"...\" menu.")
        .target("research.chip_more")
        .focus("research.types_popup")
        .missing("The \"...\" button is the last small button above the list.")
        .open("research.table", "off");

    t.step("Where to go next", "The export tutorial shows how to save any of these assets.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}
} // namespace
