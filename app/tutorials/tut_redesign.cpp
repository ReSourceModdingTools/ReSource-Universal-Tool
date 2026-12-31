// ReDesign tutorials. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/redesign.
#include "foundation/ui_tutorial.hpp"

#include <fstream>
#include <iterator>

namespace
{
/* The practice design stores where its pictures are, so the shipped template gets the folder it was copied to. */
bool make_practice_design(const std::filesystem::path &out, std::string &error)
{
    const auto folder = out.parent_path();
    std::ifstream in(folder / "practice_design.template.json", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.empty())
    {
        error = "the practice design template is missing from app/tutorials/examples/redesign";
        return false;
    }
    const auto generic = folder.generic_u8string();
    const std::string place(reinterpret_cast<const char *>(generic.c_str()), generic.size()), mark = "{folder}";
    for (std::size_t at = 0; (at = text.find(mark, at)) != std::string::npos; at += place.size())
        text.replace(at, mark.size(), place);
    std::ofstream file(out, std::ios::binary | std::ios::trunc);
    file << text;
    file.close();
    if (!file)
        error = "the practice design could not be written";
    return bool(file);
}
RSR_TUTORIAL_EXAMPLE("redesign/practice_design.json", make_practice_design);

RSR_TUTORIAL_LESSON("redesign.slots_known", "Read the slots from the shader")
{
    t.step("Ask the shader for its slots",
           "ReDesign does not know yet which slots this shader needs. \"Read slots from shader\" reads the shader "
           "file and lists them. It does not change the file.")
        .open("redesign.prepare", "design;tab=textures")
        .target("kit.button.Read slots from shader")
        .focus("redesign.settings")
        .action("Click \"Read slots from shader\" and wait a moment.")
        .missing("Press N to show the settings, then click the \"Textures\" tab.")
        .on_state("redesign.slots_known")
        .request("redesign.set", "command=reflect")
        .wait_state("redesign.slots_known");
}
RSR_TUTORIAL_LESSON("redesign.fields_loaded", "Load the parameters")
{
    t.step("Load the fields",
           "This step needs the settings of the practice shader. The refresh icon beside \"Parameters\" reads their "
           "names and values from the \"Shaderset\" and \"Uber\" files.")
        .open("redesign.prepare", "design;tab=material")
        .target("kit.section.Parameters")
        .focus("redesign.settings")
        .action("Click the refresh icon and wait a moment.")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.")
        .on_state("redesign.fields_loaded")
        .request("redesign.set", "command=uber")
        .wait_state("redesign.fields_loaded");
}
RSR_TUTORIAL_LESSON("redesign.particle_ready", "Fill in the practice particle")
{
    t.step("Fill in the practice particle",
           "To save a particle you need a material name, a package name, a new folder and 1 picture. We can fill in "
           "all 4 with practice values. The folder is inside the tutorial workspace.")
        .open("redesign.prepare", "particle;tab=material")
        .target("redesign.settings")
        .action("Click \"Do it for me\", or fill in the 4 values yourself.")
        .missing("Press N to show the settings on the right.")
        .path("redesign/tut_glow_col.dds")
        .on_state("redesign.particle_ready")
        .request("redesign.set", "material=tutorial/practice_glow;package=tutorial_glow;output=practice_glow;picture=tut_glow_col.dds");
}
RSR_TUTORIAL("redesign.start", "redesign", "Start here: a tour of ReDesign",
             "See every part of the page and what it does.")
{
    t.examples("redesign").unsaved("redesign.unsaved");
    t.step("What ReDesign does",
           "Welcome to ReDesign, where you make materials. A material tells the game how to draw a surface: which "
           "pictures to use, how shiny it is and which shader draws it. This tour uses a practice material. Your own "
           "work comes back when you leave.")
        .open("redesign.prepare", "design;fresh;tab=material;library=1;mesh=0;slot=0;view");
    t.step("The 4 parts of the screen",
           "Your reference materials are on the left and the preview is in the middle. The texture slots are along the "
           "bottom and the settings are on the right. You will visit each part in turn.")
        .open("redesign.prepare", "design;library=1;settings=1")
        .target("redesign.preview")
        .focus("redesign.library")
        .focus("redesign.strip")
        .focus("redesign.settings")
        .missing("The preview is in the middle of ReDesign.");
    t.step("Reference materials",
           "This list is called \"Materials\". Each row is a reference, a finished material you can start from. "
           "ReDesign copies its settings, so you do not have to know every value yourself.")
        .open("redesign.prepare", "design;library=1")
        .target("redesign.library")
        .missing("Press T to show the reference list on the left.");
    t.step("The preview",
           "This ball shows your material, so you can judge its colour, bumps and shine.")
        .open("redesign.prepare", "design;mesh=0;view")
        .target("redesign.preview")
        .action("Hold the left mouse button on the ball and drag to turn it.")
        .missing("The preview is in the middle of ReDesign.")
        .on_state("redesign.view_turned")
        .request("redesign.set", "turn");
    t.step("Texture slots",
           "A texture is a picture that is applied to a surface. A slot is a numbered place where the shader looks for "
           "a texture. The small label shows how many slots are filled.")
        .open("redesign.prepare", "design")
        .target("redesign.strip")
        .missing("The texture slots are along the bottom of ReDesign.");
    t.step("Look at 1 texture",
           "A filled slot shows a small copy of its picture. Click it to open the picture in the inspector and check "
           "it closely.")
        .open("redesign.prepare", "design;slot=0")
        .target("redesign.strip")
        .focus("redesign.inspect")
        .action("Click the slot named \"Normal\".")
        .missing("The texture slots are along the bottom of ReDesign.")
        .on_state("redesign.slot_chosen")
        .press("redesign.card.1");
    t.step("Settings",
           "The settings have 4 tabs: \"Material and parameters\", \"Render states\", \"Textures\" and \"Advanced "
           "and log\". Hover over an icon to read its name.")
        .open("redesign.prepare", "design;tab=material")
        .target("kit.proptab.##tabs.Textures")
        .focus("redesign.settings")
        .action("Click the \"Textures\" tab.")
        .missing("Press N to show the settings on the right.")
        .on_state("redesign.tab_textures")
        .request("redesign.set", "tab=textures");
    t.step("3 kinds of material",
           "\"Material\" is the full editor for every type. \"Particle\" makes a simple glowing effect material from "
           "1 picture. \"Opaque\" makes a solid surface for rigid models from a shader you already have.")
        .open("redesign.prepare", "design;flow=material")
        .target("kit.segmented.workflow")
        .focus("redesign.settings")
        .focus("redesign.strip")
        .action("Click \"Particle\" to see the page change.")
        .missing("It is in the top bar of ReDesign. Make the window wider if you cannot see it.")
        .on_state("redesign.flow_particle")
        .press("kit.segment.workflow.Particle");
    t.step("Check and save",
           "\"Validate\" looks for mistakes without making a project. \"Pack into RPAKs\" makes the project and then "
           "an RPAK, the package file the game loads. You do not need to click either one now.")
        .open("redesign.prepare", "design;flow=material;output=practice_tour")
        .target("kit.header.primary")
        .focus("kit.button.Validate")
        .missing("It is in the top bar of ReDesign. Make the window wider if you cannot see it.");
    t.step("Where to go next",
           "For the easiest first result, open the particle tutorial, which needs only 1 picture. To learn the full "
           "editor, start with references and then texture slots.");
}
RSR_TUTORIAL("redesign.references", "redesign", "Start from a reference",
             "Find, load and reset a reference material.")
{
    t.examples("redesign").unsaved("redesign.unsaved");
    t.step("Why start from a reference",
           "A material holds many technical values. A reference gives you a working set to copy, so you only change "
           "what you need.")
        .open("redesign.prepare", "design;fresh;library=1;filter=;tab=material")
        .target("redesign.library")
        .missing("Press T to show the reference list on the left.");
    t.step("Find a material",
           "\"Filter\" keeps only the rows whose name or type contains your text. \"ptcu\" is one of the particle "
           "types.")
        .open("redesign.prepare", "design;library=1;filter=")
        .target("kit.search.##filter")
        .focus("redesign.library")
        .action("Type \"ptcu\" in \"Filter\".")
        .missing("Press T to show the reference list on the left.")
        .on_state("redesign.filtered")
        .request("redesign.set", "filter=ptcu");
    t.step("Read the types",
           "Every material has a 4 letter type. The first 3 letters say what it is drawn on: \"rgd\" for rigid models, "
           "\"skn\" for skinned models that bend, \"wld\" for the world and \"ptc\" for particles. The type must suit "
           "the shader and the object you use it on.")
        .open("redesign.prepare", "design;tab=material")
        .target("redesign.field.type")
        .focus("redesign.library")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.");
    t.step("Clear the filter",
           "An active filter hides rows, so a material can seem to be missing. Clear the text to see the whole list "
           "again.")
        .open("redesign.prepare", "design;library=1;filter=ptcu")
        .target("kit.search.##filter")
        .focus("redesign.library")
        .action("Delete the text in \"Filter\".")
        .missing("Press T to show the reference list on the left.")
        .on_state("redesign.filter_empty")
        .request("redesign.set", "filter=");
    t.step("Load from the list",
           "Click a row to load it. ReDesign copies its name, type, drawing settings and slot layout. Pictures you "
           "already chose for a slot stay there. The small row pictures come from the game packages, so they can be "
           "missing without a game install.")
        .open("redesign.prepare", "design;library=1")
        .target("redesign.library")
        .missing("Press T to show the reference list on the left.");
    t.step("Load from a file",
           "The folder icon, \"Open material file\", loads a reference from a JSON file. JSON is plain text that "
           "stores named values. You can choose the file yourself in the file window, or let us load the practice "
           "file for you.")
        .open("redesign.prepare", "design;library=1;type=ptcu;reference_name=")
        .target("kit.section.Materials")
        .focus("redesign.library")
        .action("Click \"Do it for me\", or click the folder icon and choose the file below.")
        .missing("Press T to show the reference list on the left.")
        .path("redesign/tutorial_reference.json")
        .on_state("redesign.reference_loaded")
        .request("redesign.set", "reference;fresh");
    t.step("Load from the settings",
           "The \"Render states\" tab also has a \"Open material file\" button. It opens the same file window, which "
           "helps when the reference list is hidden or says \"No material has this name\".")
        .open("redesign.prepare", "design;tab=state;type=ptcu;reference_name=")
        .target("kit.button.Open material file")
        .focus("redesign.settings")
        .action("Click \"Do it for me\", or click \"Open material file\" and choose the file below.")
        .missing("Press N to show the settings, then click the \"Render states\" tab.")
        .path("redesign/tutorial_reference.json")
        .on_state("redesign.reference_loaded")
        .request("redesign.set", "reference;fresh");
    t.step("Load from the menu",
           "\"Open material file...\" in the \"Material\" menu does the same. It works even when both side panels "
           "are hidden.")
        .open("redesign.prepare", "design;type=ptcu;reference_name=")
        .target("redesign.menu.load_material")
        .focus("kit.header_menu.Material")
        .focus("redesign.settings")
        .action("Click \"Do it for me\", or click \"Open material file...\" and choose the file below.")
        .missing("Click \"Material\" at the top left, then look for \"Open material file...\".")
        .path("redesign/tutorial_reference.json")
        .on_state("redesign.reference_loaded")
        .request("redesign.set", "reference;fresh");
    t.step("See what changed",
           "The settings now hold the values from the reference. You can edit them freely, because the reference file "
           "itself never changes.")
        .open("redesign.prepare", "reference;tab=material")
        .target("kit.proptab.##tabs.Render states")
        .focus("redesign.settings")
        .action("Click the \"Render states\" tab.")
        .missing("Press N to show the settings on the right.")
        .on_state("redesign.tab_state")
        .request("redesign.set", "tab=state");
    t.step("Go back to the reference",
           "We changed 1 practice value so there is something to undo. \"Reset to the game material\" returns the "
           "render states to the loaded values. It does not touch names or textures.")
        .open("redesign.prepare", "reference;tab=state;surface=metal")
        .target("kit.button.Reset to the game material")
        .focus("redesign.settings")
        .action("Click \"Reset to the game material\".")
        .missing("Press N to show the settings, then click the \"Render states\" tab.")
        .on_state("redesign.state_reset")
        .request("redesign.set", "command=reset");
}
RSR_TUTORIAL("redesign.slots", "redesign", "Fill texture slots",
             "Learn the roles and put your pictures in the right slots.")
{
    t.examples("redesign").unsaved("redesign.unsaved");
    t.step("What a slot is",
           "The material's shader is the program that runs on the graphics card and draws this surface. It finds its "
           "pictures by slot number: slot 0, slot 1 and so on. Each picture must therefore be in the right slot.")
        .open("redesign.prepare", "reference;fresh;tab=material")
        .target("redesign.strip")
        .missing("The texture slots are along the bottom of ReDesign.");
    t.step("What the roles mean",
           "\"albedo\" is the plain colour. \"normal\" stores surface directions, so small bumps catch the light. "
           "\"gloss\" says how smooth the surface is, and \"specular\" how strongly it reflects. \"ao\" darkens "
           "creases where little light arrives.")
        .open("redesign.prepare", "reference")
        .target("redesign.strip")
        .missing("The texture slots are along the bottom of ReDesign.");
    t.step("Use DDS pictures",
           "DDS is a picture format made for graphics cards. It can hold mips, smaller copies that are used when the "
           "surface is far away. A saved material needs DDS files, so convert a PNG first.")
        .open("redesign.prepare", "reference")
        .target("redesign.strip")
        .missing("The texture slots are along the bottom of ReDesign.");
    t.step("Fill a slot",
           "Drop a DDS file on an empty slot, or click the slot to choose a file. This first slot is for the colour "
           "picture.")
        .open("redesign.prepare", "reference;fresh")
        .target("redesign.empty.0")
        .focus("redesign.strip")
        .focus("redesign.preview")
        .action("Click \"Do it for me\", or click the first slot and choose the file below.")
        .missing("The texture slots are along the bottom of ReDesign.")
        .path("redesign/tut_plate_col.dds")
        .on_state("redesign.first_filled")
        .request("redesign.set", "dds=0:tut_plate_col.dds");
    t.step("Fill many at once",
           "You can drop several files together. ReDesign uses the end of each file name to find the slot: \"_col\" "
           "goes to albedo, \"_nml\" to normal, \"_gls\" to gloss, \"_spc\" to specular and \"_ao\" to ao.")
        .open("redesign.prepare", "reference;fresh")
        .target("redesign.strip")
        .focus("redesign.preview")
        .action("Click \"Do it for me\", or drop the 5 \"tut_plate\" files from the folder below on the page.")
        .missing("The texture slots are along the bottom of ReDesign.")
        .path("redesign")
        .on_state("redesign.all_filled")
        .request("redesign.set", "drop=tut_plate_col.dds,tut_plate_nml.dds,tut_plate_gls.dds,tut_plate_spc.dds,tut_plate_ao.dds")
        .wait_state("redesign.all_filled");
    t.step("Slot menu",
           "\"Replace texture...\" picks another file. \"Clear slot\" empties the slot but keeps your picture file. "
           "Close the menu when you are ready.")
        .open("redesign.prepare", "design;fresh;slot=1")
        .target("redesign.strip")
        .action("Right-click a filled slot.")
        .missing("The texture slots are along the bottom of ReDesign.")
        .on_state("redesign.slot_menu_open")
        .request("redesign.open_slot_menu");
    t.step("Add a slot",
           "\"Add slot\" makes 1 more numbered slot. Add one only when the shader really has it, because "
           "\"Validate\" reports an extra filled slot as a mistake.")
        .open("redesign.prepare", "design;fresh")
        .target("redesign.strip.add")
        .focus("redesign.strip")
        .action("Click \"Add slot\".")
        .missing("\"Add slot\" is above the slots when the window is wide enough. It is also in the \"Textures\" "
                 "menu as \"Add texture slot\".")
        .on_state("redesign.slot_added")
        .press("redesign.strip.add");
    t.step("Ask the shader",
           "\"Read slots from shader\" lists the slots the shader uses. They come from its compiled file. The "
           "practice shader is already chosen, so this also removes the extra slot.")
        .open("redesign.prepare", "design;fresh;spare")
        .target("redesign.strip.reflect")
        .focus("redesign.strip")
        .action("Click \"Read slots from shader\" and wait a moment.")
        .missing("\"Read slots from shader\" is above the slots when the window is wide enough. It is also in the "
                 "\"Textures\" menu.")
        .on_state("redesign.slots_known")
        .request("redesign.set", "command=reflect")
        .wait_state("redesign.slots_known");
}
RSR_TUTORIAL("redesign.inspect", "redesign", "Inspect a texture",
             "Zoom, look at single channels and read a picture's details.")
{
    t.examples("redesign").unsaved("redesign.unsaved");
    t.step("Open the inspector",
           "The inspector shows the exact picture the material will use.")
        .open("redesign.prepare", "design;fresh;slot=2")
        .target("redesign.strip")
        .focus("redesign.inspect")
        .action("Click the slot named \"Albedo\".")
        .missing("The texture slots are along the bottom of ReDesign.")
        .on_state("redesign.slot_chosen")
        .press("redesign.card.0");
    t.step("Zoom and move",
           "Turn the mouse wheel over the picture to zoom, and drag with the left button to move it. Press F to fit "
           "the picture to the view, or 1 for full size.")
        .open("redesign.prepare", "design;slot=0")
        .target("textureinspector.canvas")
        .focus("redesign.inspect")
        .action("Zoom in on the picture with the mouse wheel.")
        .missing("Click a filled slot to open the inspector.")
        .on_state("textureinspector.zoomed");
    t.step("Look at 1 channel",
           "A picture can have red, green, blue and alpha channels. Alpha often stores how see-through each part is. "
           "Each letter shows 1 channel alone, and \"RGBA\" shows them together.")
        .open("redesign.prepare", "design;slot=0")
        .target("kit.segmented.ch")
        .focus("redesign.inspect")
        .action("Click \"R\" to see only the red channel.")
        .missing("Click a filled slot to open the inspector.")
        .on_click("kit.segment.ch.R")
        .press("kit.segment.ch.R");
    t.step("View options",
           "This button has \"Alpha\", \"Invert alpha\", \"Checkerboard\" and \"Pixel grid\". They only change how the "
           "picture is shown here. The file stays the same.")
        .open("redesign.prepare", "design;slot=0")
        .target("kit.icon_button.view")
        .focus("redesign.inspect")
        .action("Click the \"View options\" icon, look at the list, then click \"Next\".")
        .missing("Click a filled slot to open the inspector.");
    t.step("Read the details",
           "\"Size\" is the width and height in pixels. \"Mips\" lists the smaller copies. Click one to show it. "
           "\"Pixel\" shows the value under your mouse.")
        .open("redesign.prepare", "design;slot=0")
        .target("textureinspector.facts")
        .focus("redesign.inspect")
        .missing("The details are under the picture. Make the window taller if you cannot see them.");
    t.step("An empty slot",
           "An empty slot has no picture to inspect, so you see a box instead. It says \"Drop or choose a texture "
           "for\" and the name of the slot, or only \"Drop\" when space is small. Drop a DDS file on it, or click it "
           "to choose one.")
        .open("redesign.prepare", "design;slot=1;dds=1:")
        .target("redesign.inspect.empty")
        .focus("redesign.inspect")
        .focus("redesign.strip")
        .action("Click \"Do it for me\", or drop the file below on the box.")
        .missing("Click the slot named \"Normal\" at the bottom of ReDesign.")
        .path("redesign/tut_plate_nml.dds")
        .on_state("redesign.chosen_filled")
        .request("redesign.set", "dds=1:tut_plate_nml.dds");
    t.step("Export",
           "The \"Export\" icon saves a copy as PNG or DDS in a place you choose. It writes a real file, so this "
           "tutorial does not use it.")
        .open("redesign.prepare", "design;slot=0")
        .target("kit.icon_button.export")
        .focus("redesign.inspect")
        .missing("Click a filled slot to open the inspector.");
}
RSR_TUTORIAL("redesign.preview", "redesign", "Use the preview",
             "Turn, light and reset the preview, and learn its limits.")
{
    t.examples("redesign").unsaved("redesign.unsaved");
    t.step("Turn the object",
           "A surface can look right from 1 side and wrong from another, so check it from several sides.")
        .open("redesign.prepare", "design;fresh;mesh=0;view")
        .target("redesign.preview")
        .action("Hold the left mouse button on the preview and drag.")
        .missing("The preview is in the middle of ReDesign.")
        .on_state("redesign.view_turned")
        .request("redesign.set", "turn");
    t.step("Move the light",
           "A moving light reveals bumps and shine that a still view can hide.")
        .open("redesign.prepare", "design;view")
        .target("redesign.preview")
        .action("Hold the right mouse button on the preview and drag.")
        .missing("The preview is in the middle of ReDesign.")
        .on_state("redesign.light_moved")
        .request("redesign.set", "light");
    t.step("Zoom and reset",
           "The mouse wheel zooms. Double-click to return to the starting view.")
        .open("redesign.prepare", "design;view")
        .target("redesign.preview")
        .action("Turn the mouse wheel over the preview.")
        .missing("The preview is in the middle of ReDesign.")
        .on_state("redesign.zoomed")
        .request("redesign.set", "zoom");
    t.step("Sphere or Cube",
           "\"Sphere\" shows how the surface shines on a curve. \"Cube\" shows the picture on flat faces.")
        .open("redesign.prepare", "design;mesh=0")
        .target("kit.segmented.mesh")
        .focus("redesign.preview")
        .action("Click \"Cube\".")
        .missing("The preview is in the middle of ReDesign.")
        .on_state("redesign.cube")
        .press("kit.segment.mesh.Cube");
    t.step("What the preview can show",
           "With your own pictures, the preview uses the albedo, normal, gloss, specular and ao slots, found by role "
           "name. A game reference without your pictures can be drawn with its game shader, if its packages are "
           "available. Always check the finished material in the game too.")
        .open("redesign.prepare", "design")
        .target("redesign.preview")
        .missing("The preview is in the middle of ReDesign.");
    t.step("The name chip",
           "This small label shows the material name, or \"Unnamed material\" when it has none. Click it to jump to "
           "the \"Render states\" tab. The label beside it counts the textures.")
        .open("redesign.prepare", "design;tab=material")
        .target("redesign.name_chip")
        .focus("redesign.preview")
        .focus("redesign.settings")
        .action("Click the material name.")
        .missing("The material name is at the bottom left of the preview.")
        .on_state("redesign.tab_state")
        .press("redesign.name_chip");
}
RSR_TUTORIAL("redesign.names", "redesign", "Name the material and choose its shader",
             "Fill in the names, the folder and the shader files.")
{
    t.examples("redesign").unsaved("redesign.unsaved");
    t.step("Type",
           "\"Type\" tells the game what the material is drawn on. Choose the type your shader was made for. Fields "
           "marked with * are required.")
        .open("redesign.prepare", "design;fresh;tab=material")
        .target("redesign.field.type")
        .focus("redesign.settings")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.");
    t.step("Material name",
           "\"Material\" is the name the game uses. Use lowercase letters, numbers and underscores, and start with a "
           "letter. You may use / to make groups.")
        .open("redesign.prepare", "design;tab=material;material=")
        .target("redesign.field.material")
        .focus("redesign.settings")
        .action("Type a name in \"Material\", such as tutorial/practice_plate, then press Tab.")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.")
        .on_state("redesign.named")
        .request("redesign.set", "material=tutorial/practice_plate");
    t.step("Package name",
           "\"Package\" is the name of the RPAK that will hold the material. Use at most 48 lowercase letters, numbers "
           "or underscores, and no /. This length limit comes from the material writer.")
        .open("redesign.prepare", "design;tab=material;package=")
        .target("redesign.field.package")
        .focus("redesign.settings")
        .action("Type a name in \"Package\", such as tutorial_pack, then press Tab.")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.")
        .on_state("redesign.packaged")
        .request("redesign.set", "package=tutorial_pack");
    t.step("Output location",
           "\"Output location\" is the new folder for the project. It must not exist yet, because ReDesign never "
           "overwrites an existing folder. Filling in this text does not create anything.")
        .open("redesign.prepare", "design;tab=material;output=")
        .target("redesign.field.output")
        .focus("redesign.settings")
        .action("Click \"Do it for me\" to use the folder below.")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.")
        .path("redesign/practice_project")
        .on_state("redesign.output_set")
        .request("redesign.set", "output=practice_project");
    t.step("Where the shader comes from",
           "\"Game\" keeps the shader, parameters and textures of the game material, which is named on the line below. RUT "
           "reads them from the game files, so there is nothing to export first. \"File\" uses a shader file of your own. "
           "\"Designed\" uses one made in ReShader, the shader module.")
        .open("redesign.prepare", "design;tab=material;kind=game")
        .target("kit.segmented.shader-kind")
        .focus("redesign.settings")
        .action("Click \"File\".")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.")
        .on_state("redesign.kind_file")
        .press("kit.segment.shader-kind.File");
    t.step("Shaderset",
           "A shaderset is a file ending in .msw. It holds the vertex shader, which places the surface on screen, and "
           "the pixel shader, which works out its colour. The file name is a GUID, a long number that identifies 1 "
           "asset. Do not rename the file.")
        .open("redesign.prepare", "design;tab=material;kind=file;shaderset=")
        .target("redesign.field.shaderset")
        .focus("redesign.settings")
        .action("Click \"Do it for me\", or paste the path below in \"Shaderset\".")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab. Click \"File\" "
                 "beside \"Shader\".")
        .path("redesign/0xC81A227831DAE215.msw")
        .on_state("redesign.shaderset_set")
        .request("redesign.set", "shaderset=0xC81A227831DAE215.msw");
    t.step("Uber file",
           "\"Uber\" is the file with the shader's settings, such as tint and brightness. It "
           "must match the shaderset, because the shader reads each setting from a fixed place.")
        .open("redesign.prepare", "design;tab=material;kind=file;uber=")
        .target("redesign.field.uber")
        .focus("redesign.settings")
        .action("Click \"Do it for me\", or paste the path below in \"Uber\".")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.")
        .path("redesign/practice.uber")
        .on_state("redesign.uber_set")
        .request("redesign.set", "uber=practice.uber");
    t.step("Make your own shader",
           "\"Designed\" shows this button. It opens ReShader, where you can build a shader. Once you have made one, "
           "the button says \"Edit in ReShader\". ReShader has its own tutorials, so stay here for now.")
        .open("redesign.prepare", "design;tab=material;kind=design")
        .target("kit.button.Design a shader")
        .focus("redesign.settings")
        .missing("Click \"Designed\" beside \"Shader\" to see this button.");
}
RSR_TUTORIAL("redesign.uber", "redesign", "Change the parameters",
             "Load a shader's settings and try new values.")
{
    t.examples("redesign").unsaved("redesign.unsaved");
    t.step("Settings of the shader",
           "A shader has named values you can change without rewriting it. They are its parameters, stored in an "
           ".uber file. A small change here can alter the colour, glow or strength.")
        .open("redesign.prepare", "design;fresh;tab=material")
        .target("redesign.uber")
        .focus("redesign.settings")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.");
    t.step("Load the fields",
           "ReDesign reads the names and values from your \"Shaderset\" and \"Uber\" files. Loading them again "
           "discards any changes you made to the fields.")
        .open("redesign.prepare", "design;fresh;tab=material")
        .target("kit.section.Parameters")
        .focus("redesign.settings")
        .action("Click the refresh icon, \"Load parameters\", beside \"Parameters\" and wait a moment.")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.")
        .on_state("redesign.fields_loaded")
        .request("redesign.set", "command=uber")
        .wait_state("redesign.fields_loaded");
    t.step("Change a value",
           "Drag a number, tick a box or pick a colour. Longer lists of numbers are typed as text. Press Enter to keep "
           "them. The names depend on the shader.")
        .need("redesign.fields_loaded", "The parameters must be loaded first.")
        .open("redesign.prepare", "design;tab=material")
        .target("redesign.uber")
        .focus("redesign.settings")
        .focus("redesign.preview")
        .action("Click the colour box beside \"c_albedoTint\" and pick a colour.")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.")
        .on_state("redesign.field_changed")
        .request("redesign.set", "field=c_albedoTint:0.4, 0.8, 1");
    t.step("Watch the preview",
           "Changes to the albedo tint and gloss values also show in the preview. Other values may show no change there.")
        .need("redesign.fields_loaded", "The parameters must be loaded first.")
        .open("redesign.prepare", "design;tab=material")
        .target("redesign.preview")
        .focus("redesign.settings")
        .missing("The preview is in the middle of ReDesign.");
    t.step("Keep your values",
           "The values you change here are only a trial. Saving the material still uses the \"Uber\" file as it is. To "
           "keep new values, open the Parameters tab of ReShader, use \"Save parameters\" to write a new file, and choose that file "
           "in \"Uber\".")
        .open("redesign.prepare", "design;tab=material")
        .target("redesign.field.uber")
        .focus("redesign.settings")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.");
    t.step("Show more fields",
           "Only the first 6 fields are shown at first. The practice shader has 8, so a link under the list shows the "
           "rest.")
        .need("redesign.fields_loaded", "The parameters must be loaded first.")
        .open("redesign.prepare", "design;tab=material;fields=few")
        .target("redesign.uber")
        .focus("redesign.settings")
        .action("Click \"More fields 2\" under the list.")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.")
        .on_state("redesign.all_fields")
        .request("redesign.set", "fields=all");
    t.step("The full buffer editor",
           "\"Edit parameters\" opens the Parameters tab of ReShader, which has more tools for working on the whole file. It "
           "leaves this page, so stay here for now.")
        .open("redesign.prepare", "design;tab=material")
        .target("kit.button.Edit parameters")
        .focus("redesign.settings")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.");
}
RSR_TUTORIAL("redesign.state", "redesign", "Render states",
             "Understand the drawing rules and change them safely.")
{
    t.examples("redesign").unsaved("redesign.unsaved");
    t.step("What render state is",
           "Render state is a set of rules for drawing. It decides whether a surface is solid or see-through, and "
           "whether objects in front hide it. Wrong values can make a material invisible, so start from a reference.")
        .open("redesign.prepare", "reference;fresh;tab=state;json=1")
        .target("redesign.settings")
        .missing("Press N to show the settings on the right.");
    t.step("Choose a game material here",
           "\"Game materials\" lists the materials of the game that have the current type, which is a quick way to "
           "try another working set. \"Choose a material\" means none is picked yet.")
        .open("redesign.prepare", "reference;tab=state")
        .target("redesign.state.library")
        .focus("redesign.settings")
        .missing("Press N to show the settings, then click the \"Render states\" tab.");
    t.step("The advanced text",
           "This box shows every rule as JSON. \"blendStates\" has 8 values that control how colours mix with what "
           "is behind. \"depthStencilFlags\" controls what hides what. \"rasterizerFlags\" controls which sides are "
           "drawn.")
        .open("redesign.prepare", "reference;tab=state;json=1")
        .target("redesign.state.json")
        .focus("redesign.settings")
        .missing("Press N to show the settings, then click the \"Render states\" tab. Tick \"Show as text (JSON)\".");
    t.step("The simple list",
           "The same values can be shown as a list, where you cannot break the text by missing a comma.")
        .open("redesign.prepare", "reference;tab=state;json=1")
        .target("redesign.state.advanced")
        .focus("redesign.settings")
        .action("Clear \"Show as text (JSON)\".")
        .missing("Press N to show the settings, then click the \"Render states\" tab.")
        .on_state("redesign.simple_list")
        .request("redesign.set", "json=0");
    t.step("Change 1 value",
           "\"surfaceProp\" names the kind of surface. The practice reference uses \"default\". If you edit a number "
           "in this list, press Enter to keep it.")
        .open("redesign.prepare", "reference;tab=state;json=0;command=reset")
        .target("redesign.state.list")
        .focus("redesign.settings")
        .action("Change the text beside \"surfaceProp\" to metal.")
        .missing("Press N to show the settings, then click the \"Render states\" tab. Clear \"Show as text (JSON)\".")
        .on_state("redesign.state_changed")
        .request("redesign.set", "surface=metal");
    t.step("A larger window",
           "The pop-out icon opens the same settings in a larger window named \"Render states as text (JSON)\". "
           "Close that window when you are done.")
        .open("redesign.prepare", "reference;tab=state;popout=0")
        .target("kit.icon_button.popout")
        .focus("redesign.settings")
        .focus("redesign.popout")
        .action("Click the pop-out icon.")
        .missing("Press N to show the settings, then click the \"Render states\" tab.")
        .on_state("redesign.popout_open")
        .request("redesign.set", "popout=1");
    t.step("The same window from the menu",
           "\"Open in a larger window\" in the \"Material\" menu opens the same larger window. Use it when the "
           "settings are hidden.")
        .open("redesign.prepare", "reference;popout=0")
        .target("redesign.menu.popout")
        .focus("kit.header_menu.Material")
        .focus("redesign.popout")
        .action("Click \"Material\", then click \"Open in a larger window\".")
        .missing("Click \"Material\" at the top left, then look for \"Open in a larger window\".")
        .on_state("redesign.popout_open")
        .press("kit.header_menu.Material")
        .press("redesign.menu.popout");
    t.step("A third place for the text",
           "The \"Advanced and log\" tab holds the same text under \"Render states as text (JSON)\". Click the "
           "heading to fold or unfold it. All 3 places edit the same rules, so a change in one shows in the others.")
        .open("redesign.prepare", "reference;popout=0;tab=log")
        .target("kit.section.Render states as text (JSON)")
        .focus("redesign.settings")
        .action("Click \"Render states as text (JSON)\".")
        .missing("Press N to show the settings, then click the \"Advanced and log\" tab.")
        .on_click("kit.section.Render states as text (JSON)")
        .press("kit.section.Render states as text (JSON)");
    t.step("Undo your changes",
           "1 click returns all the rules to the loaded reference values. This is the safest fix when a material looks "
           "wrong.")
        .open("redesign.prepare", "reference;tab=state;popout=0;surface=metal")
        .target("kit.button.Reset to the game material")
        .focus("redesign.settings")
        .action("Click \"Reset to the game material\".")
        .missing("Press N to show the settings, then click the \"Render states\" tab.")
        .on_state("redesign.state_reset")
        .request("redesign.set", "command=reset");
}
RSR_TUTORIAL("redesign.textures", "redesign", "The Textures tab",
             "Control every slot in detail.")
{
    t.examples("redesign").unsaved("redesign.unsaved");
    t.step("Every slot in detail",
           "This tab lists the same slots as the bottom strip, with more settings. A change in one place shows in the "
           "other.")
        .open("redesign.prepare", "design;fresh;tab=material")
        .target("kit.proptab.##tabs.Textures")
        .focus("redesign.settings")
        .focus("redesign.strip")
        .action("Click the \"Textures\" tab.")
        .missing("Press N to show the settings on the right.")
        .on_state("redesign.tab_textures")
        .request("redesign.set", "tab=textures");
    t.step("Slot status",
           "\"Required\" slots must have a picture. \"Optional\" slots may stay empty. \"Variant-dependent\" slots are "
           "used only by some versions of the shader. \"Unknown\" means the shader gave no answer.")
        .need("redesign.slots_known", "The slots have not been read from the shader yet.")
        .open("redesign.prepare", "design;tab=textures")
        .target("redesign.settings")
        .missing("Press N to show the settings, then click the \"Textures\" tab.");
    t.step("Use this slot",
           "The box turns a slot on or off. Turning it off keeps the file path. A required slot cannot be turned off, "
           "so we added a spare slot for practice.")
        .open("redesign.prepare", "design;tab=textures;spare;enabled=1")
        .target("redesign.row.use")
        .focus("redesign.settings")
        .action("Clear the box of the spare slot.")
        .missing("Press N to show the settings, then click the \"Textures\" tab. Scroll down to the last slot.")
        .on_state("redesign.slot_off")
        .request("redesign.set", "enabled=0");
    t.step("Role",
           "\"Role\" says what the picture is for. The preview uses it to decide which picture is colour, bumps or "
           "shine. Make sure it matches the slot.")
        .open("redesign.prepare", "design;tab=textures;slot=1")
        .target("redesign.row.role")
        .focus("redesign.settings")
        .missing("Press N to show the settings, then click the \"Textures\" tab.");
    t.step("Choose the picture",
           "Paste a file path in \"DDS\", or click the folder icon to choose a file.")
        .open("redesign.prepare", "design;tab=textures;slot=1;dds=1:")
        .target("redesign.row.dds")
        .focus("redesign.settings")
        .focus("redesign.strip")
        .action("Click \"Do it for me\", or paste the path below in the empty \"DDS\" field.")
        .missing("Press N to show the settings, then click the \"Textures\" tab.")
        .path("redesign/tut_plate_nml.dds")
        .on_state("redesign.chosen_filled")
        .request("redesign.set", "dds=1:tut_plate_nml.dds");
    t.step("Warnings",
           "The number on the \"Textures\" tab counts required slots with no DDS. The same warning appears under the "
           "slot. We emptied slot 1 to show it. Fill such slots before you save.")
        .need("redesign.slots_known", "The slots have not been read from the shader yet.")
        .open("redesign.prepare", "design;tab=textures;slot=1;dds=1:")
        .target("kit.proptab.##tabs.Textures")
        .focus("redesign.settings")
        .missing("Press N to show the settings on the right.");
    t.step("File or Game",
           "A slot from a game reference can show \"Source\" here. \"Game\" keeps the game's picture, and \"File\" "
           "uses yours. The practice material has no game pictures, so you do not see this choice now.")
        .open("redesign.prepare", "design;tab=textures;dds=1:tut_plate_nml.dds")
        .target("redesign.settings")
        .missing("Press N to show the settings, then click the \"Textures\" tab.");
    t.step("Remove a slot",
           "The bin icon removes the slot from this material but does not delete the picture file. This page has no "
           "undo button, so check first. This spare slot is safe to remove.")
        .open("redesign.prepare", "design;tab=textures;spare")
        .target("redesign.row.remove")
        .focus("redesign.settings")
        .action("Click the bin icon of the spare slot.")
        .missing("Press N to show the settings, then click the \"Textures\" tab. Scroll down to the last slot.")
        .on_state("redesign.slot_removed")
        .request("redesign.set", "command=remove");
}
RSR_TUTORIAL("redesign.particle", "redesign", "Make a particle material from start to finish",
             "Go from 1 picture to a finished package.")
{
    t.examples("redesign").unsaved("redesign.unsaved");
    t.step("1 picture is enough",
           "A particle is a small flat picture used for smoke, sparks and glow. This workflow makes the shader and "
           "settings for you, so you need only 1 DDS picture.")
        .open("redesign.prepare", "design;fresh;flow=material")
        .target("kit.segmented.workflow")
        .action("Click \"Particle\".")
        .missing("It is in the top bar of ReDesign. Make the window wider if you cannot see it.")
        .on_state("redesign.flow_particle")
        .press("kit.segment.workflow.Particle");
    t.step("Name it",
           "Every material needs a name in \"Material\" and a package in \"Package\". Use lowercase letters, numbers "
           "and underscores.")
        .open("redesign.prepare", "particle;fresh;tab=material")
        .target("redesign.field.material")
        .focus("redesign.field.package")
        .focus("redesign.settings")
        .action("Fill in both names, or click \"Do it for me\".")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.")
        .on_state("redesign.both_names")
        .request("redesign.set", "material=tutorial/practice_glow;package=tutorial_glow");
    t.step("Choose a new folder",
           "\"Output location\" is the folder for the project. When you leave it empty, RUT makes a new one. We can "
           "fill in one inside the tutorial folder.")
        .open("redesign.prepare", "particle;tab=material;output=")
        .target("redesign.field.output")
        .focus("redesign.settings")
        .action("Click \"Do it for me\" to use the folder below.")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.")
        .path("redesign/practice_glow")
        .on_state("redesign.output_set")
        .request("redesign.set", "output=practice_glow");
    t.step("Add the picture",
           "\"Albedo DDS\" holds the picture. This workflow accepts 1 format: DX10 BC1 sRGB. BC1 is a compressed "
           "picture format, and sRGB is the usual way to store colour.")
        .open("redesign.prepare", "particle;tab=textures;picture=")
        .target("redesign.particle_dds")
        .focus("redesign.settings")
        .focus("redesign.strip")
        .action("Click \"Do it for me\", or paste the path below in \"Albedo DDS\".")
        .missing("Press N to show the settings, then click the \"Textures\" tab.")
        .path("redesign/tut_glow_col.dds")
        .on_state("redesign.particle_picture")
        .request("redesign.set", "picture=tut_glow_col.dds");
    t.step("Tint",
           "\"Tint\" multiplies the colour of the picture. Values above 1 make it brighter. The last value is alpha "
           "and must be from 0 to 1.")
        .open("redesign.prepare", "particle;tab=material;tint=1,1,1,1")
        .target("redesign.tint")
        .focus("redesign.settings")
        .focus("redesign.preview")
        .action("Change a tint value and watch the preview.")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.")
        .on_state("redesign.tinted")
        .request("redesign.set", "tint=1,0.55,0.15,1");
    t.step("Fog",
           "\"Fog\" chooses how fog in the map affects the particle: \"height\" or \"vector\". \"height\" is the default.")
        .open("redesign.prepare", "particle;tab=state")
        .target("kit.segmented.fog")
        .focus("redesign.settings")
        .missing("Press N to show the settings, then click the \"Render states\" tab.");
    t.step("Clip distance",
           "\"Clip distance\" makes a vertex shader that lets the game cut the particle off at a clipping plane, a "
           "flat boundary set by the game. Leave it off unless you need it.")
        .open("redesign.prepare", "particle;tab=state")
        .target("redesign.clip")
        .focus("redesign.settings")
        .missing("Press N to show the settings, then click the \"Render states\" tab.");
    t.step("Pack into RPAKs",
           "This button makes the project folder, then asks RePackage, the tool that builds game packages, to make the "
           "RPAK. The folder is inside the tutorial workspace, so your own files are safe.")
        .need("redesign.particle_ready", "The practice particle is not filled in yet.")
        .open("redesign.prepare", "particle;tab=log")
        .target("kit.header.primary")
        .focus("redesign.settings")
        .action("Click \"Pack into RPAKs\" and wait for the RPAK, or skip this step.")
        .missing("It is in the top bar of ReDesign. Make the window wider if you cannot see it.")
        .on_state("redesign.packed");
    t.step("Your result",
           "The project folder has \"assets\" with the source files, \"build.json\" with the build list and "
           "\"output\" with the RPAK. If something failed, the log here says why.")
        .open("redesign.prepare", "particle;tab=log")
        .target("redesign.log")
        .focus("redesign.settings")
        .missing("Press N to show the settings, then click the \"Advanced and log\" tab.")
        .path("redesign/practice_glow");
}
RSR_TUTORIAL("redesign.opaque", "redesign", "Opaque materials",
             "Make a solid surface for rigid models.")
{
    t.examples("redesign").unsaved("redesign.unsaved");
    t.step("When to use Opaque",
           "Opaque means solid, not see-through. This workflow makes a material for rigid models, which do not bend. "
           "It needs a shaderset and an uber file that match.")
        .open("redesign.prepare", "design;fresh;flow=material")
        .target("kit.segmented.workflow")
        .action("Click \"Opaque\".")
        .missing("It is in the top bar of ReDesign. Make the window wider if you cannot see it.")
        .on_state("redesign.flow_opaque")
        .press("kit.segment.workflow.Opaque");
    t.step("Its own slot list",
           "Opaque keeps its own texture list, separate from the \"Material\" workflow. Switching between them does "
           "not mix your slots.")
        .open("redesign.prepare", "opaque;fresh;tab=material")
        .target("redesign.strip")
        .missing("The texture slots are along the bottom of ReDesign.");
    t.step("Before there are slots",
           "A new opaque material has no slots. The strip then shows 1 box named \"Drop\", and the space beside the "
           "preview says \"No texture slots yet\". The slots appear after you choose a shaderset.")
        .open("redesign.prepare", "opaque;fresh;tab=material")
        .target("redesign.strip")
        .focus("redesign.inspect")
        .missing("The texture slots are along the bottom of ReDesign.");
    t.step("Add the shader files",
           "Fill in \"Shaderset\" and \"Uber\". When you choose a shaderset, ReDesign reads its slots for you. A real "
           "opaque material needs a shaderset made for rigid models. That comes from the game, so we do not include "
           "one.")
        .open("redesign.prepare", "opaque;tab=material;kind=file")
        .target("redesign.field.shaderset")
        .focus("redesign.settings")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab. Click \"File\" "
                 "beside \"Shader\".");
    t.step("Extra passes",
           "A pass is 1 round of drawing. The game can draw a model again, for example for shadows or depth. These "
           "optional fields name the materials for those passes. Leave them empty if you do not have any.")
        .open("redesign.prepare", "opaque;tab=state")
        .target("redesign.passes")
        .focus("redesign.settings")
        .missing("Press N to show the settings, then click the \"Render states\" tab.");
    t.step("What each pass is for",
           "\"Depth shadow\", \"Variance shadow map\" and \"Tight shadow\" are used for shadows. \"Depth prepass\" "
           "stores how far away things are before colour is drawn. \"Color pass\" draws the normal view. Click "
           "\"External passes (optional)\" to fold or unfold this list.")
        .open("redesign.prepare", "opaque;tab=state")
        .target("redesign.passes")
        .focus("redesign.settings")
        .missing("Press N to show the settings, then click the \"Render states\" tab.");
    t.step("How to fill a pass",
           "Each field takes a GUID with 16 digits, such as 0x0123456789ABCDEF. It identifies the material to use for "
           "that pass.")
        .open("redesign.prepare", "opaque;tab=state;pass0=")
        .target("redesign.passes")
        .focus("redesign.settings")
        .action("Type a practice GUID in \"Depth shadow\", or click \"Do it for me\".")
        .missing("Press N to show the settings, then click the \"Render states\" tab. Open \"External passes "
                 "(optional)\".")
        .on_state("redesign.pass_set")
        .request("redesign.set", "pass0=0x0123456789ABCDEF");
    t.step("Finish",
           "Fill in the names and the folder as in the other workflows, then use \"Pack into RPAKs\". ReDesign "
           "refuses a texture list that does not match the shader. There is nothing to save in this practice.")
        .open("redesign.prepare", "opaque;tab=material;pass0=;output=practice_opaque")
        .target("kit.header.primary")
        .focus("redesign.settings")
        .missing("It is in the top bar of ReDesign. Make the window wider if you cannot see it.");
}
RSR_TUTORIAL("redesign.save", "redesign", "Validate, save and pack into RPAKs",
             "Check a material, save its project and build the package.")
{
    t.examples("redesign").unsaved("redesign.unsaved");
    t.step("Check first",
           "\"Validate\" checks names, files, slots and render state without making the project. Use it before every "
           "save in the \"Material\" workflow.")
        .open("redesign.prepare", "design;fresh;tab=log")
        .target("kit.button.Validate")
        .focus("redesign.settings")
        .action("Click \"Validate\" and wait a moment.")
        .missing("\"Validate\" is in the top bar when the window is wide enough. It is also in the \"Material\" menu "
                 "as \"Validate material\".")
        .on_state("redesign.validated");
    t.step("Read the answer",
           "The log shows what the check found. A material that passes shows \"valid\": true. If not, the message "
           "names the problem, such as an empty required slot.")
        .open("redesign.prepare", "design;tab=log")
        .target("redesign.log")
        .focus("redesign.settings")
        .missing("Press N to show the settings, then click the \"Advanced and log\" tab.");
    t.step("The last result",
           "\"Last result / selected asset inventory\" under the log shows the full answer from the last job. Click "
           "the heading to fold or unfold it.")
        .open("redesign.prepare", "design;tab=log")
        .target("redesign.result")
        .focus("redesign.settings")
        .missing("This part appears after a job such as \"Validate\" has finished. Scroll down in the \"Advanced "
                 "and log\" tab.");
    t.step("Open the Material menu",
           "\"Save\" in this menu makes the project without an RPAK. Use it when you want to check or edit the files "
           "first.")
        .open("redesign.prepare", "design;output=practice_project")
        .target("kit.header_menu.Material")
        .action("Click \"Material\".")
        .missing("\"Material\" is in the menu row at the top left of ReDesign.")
        .on_click("kit.header_menu.Material")
        .press("kit.header_menu.Material");
    t.step("Save only",
           "The output folder is set to a new folder inside the tutorial workspace. Saving copies the practice files "
           "there and writes the build list.")
        .open("redesign.prepare", "design;output=practice_project")
        .target("redesign.menu.save_project")
        .focus("kit.header_menu.Material")
        .action("Click \"Save\" and wait a moment, or skip this step.")
        .missing("Click \"Material\" at the top left, then look for \"Save\".")
        .path("redesign/practice_project")
        .on_state("redesign.saved");
    t.step("If the folder exists",
           "Each save goes into a new folder, which protects your earlier project. When the folder is there already, "
           "RUT adds a number to its name. You can also change \"Output location\" yourself.")
        .open("redesign.prepare", "design;tab=material;output=practice_project")
        .target("redesign.field.output")
        .focus("redesign.settings")
        .action("Type a new folder name, or click \"Do it for me\".")
        .missing("Press N to show the settings, then click the \"Material and parameters\" tab.")
        .path("redesign/practice_project_2")
        .on_state("redesign.output_changed")
        .request("redesign.set", "output=practice_project_2");
    t.step("Pack into RPAKs",
           "\"Pack into RPAKs\" makes the project and the RPAK. The new RPAK goes in the project's \"output\" "
           "folder. It is not installed in the game for you.")
        .open("redesign.prepare", "design;tab=log;output=practice_project_2")
        .target("kit.header.primary")
        .focus("redesign.settings")
        .action("Click \"Pack into RPAKs\" and wait for the RPAK, or skip this step.")
        .missing("It is in the top bar of ReDesign, and also in the \"Material\" menu as \"Pack into RPAKs\".")
        .path("redesign/practice_project_2")
        .on_state("redesign.packed");
    t.step("RePackage",
           "\"Found\" means the packing tool is ready. \"Missing\" means you can save but not pack.")
        .open("redesign.prepare", "design;tab=log")
        .target("redesign.repackage")
        .focus("redesign.settings")
        .missing("Press N to show the settings, then click the \"Advanced and log\" tab.");
    t.step("RePackage executable",
           "This field holds the path of the packing tool on your computer. Other modules use the same path, so a "
           "wrong one stops packing there too. Change it only if you know where your own copy is.")
        .open("redesign.prepare", "design;tab=log")
        .target("redesign.repackage")
        .focus("redesign.settings")
        .missing("Press N to show the settings, then click the \"Advanced and log\" tab.");
}
RSR_TUTORIAL("redesign.designs", "redesign", "Keep work as a design",
             "Save a working file and open it again later.")
{
    t.examples("redesign").unsaved("redesign.unsaved");
    t.step("Design or project",
           "A project is finished output for the packer. A design is your working file. It remembers the workflow, "
           "names, shader choice, slots and render state so you can carry on later.")
        .open("redesign.prepare", "design;fresh")
        .target("kit.header_menu.Material")
        .missing("\"Material\" is in the menu row at the top left of ReDesign.");
    t.step("What a design does not hold",
           "A design stores where your pictures are, not the pictures themselves. If you move a DDS file, choose it "
           "again. \"Output location\" is not stored either.")
        .open("redesign.prepare", "design")
        .target("redesign.strip")
        .missing("The texture slots are along the bottom of ReDesign.");
    t.step("Open the Material menu",
           "\"Open design...\" and \"Save design...\" are both in this menu.")
        .open("redesign.prepare", "design")
        .target("kit.header_menu.Material")
        .action("Click \"Material\".")
        .missing("\"Material\" is in the menu row at the top left of ReDesign.")
        .on_click("kit.header_menu.Material")
        .press("kit.header_menu.Material");
    t.step("Save design",
           "\"Save design...\" asks where to save. If you choose an existing file, it is replaced. Click it only if "
           "you want to save a real file.")
        .open("redesign.prepare", "design")
        .target("redesign.menu.save_design")
        .focus("kit.header_menu.Material")
        .missing("Click \"Material\" at the top left, then look for \"Save design...\".");
    t.step("Open design",
           "\"Open design...\" replaces what is on this page. You can also drop a design file on ReDesign. We "
           "emptied the slots so you can see them come back.")
        .open("redesign.prepare", "reference;fresh")
        .target("redesign.menu.open_design")
        .focus("kit.header_menu.Material")
        .focus("redesign.strip")
        .focus("redesign.preview")
        .action("Click \"Do it for me\", or click \"Open design...\" and choose the file below.")
        .missing("Click \"Material\" at the top left, then look for \"Open design...\".")
        .path("redesign/practice_design.json")
        .on_state("redesign.all_filled")
        .request("redesign.set", "design;fresh");
    t.step("What you can drop",
           "Drop pictures to fill slots, or drop a reference or design JSON to open it. Other files go to the "
           "Materials lane in RePort, the module that converts assets.")
        .open("redesign.prepare", "design")
        .target("redesign.preview")
        .focus("redesign.strip")
        .focus("redesign.library")
        .missing("The preview is in the middle of ReDesign.");
}
RSR_TUTORIAL("redesign.tools", "redesign", "Menus, log and shortcuts",
             "Find every command and work faster.")
{
    t.examples("redesign").unsaved("redesign.unsaved");
    t.step("The Textures menu",
           "This menu can read the slots from the shader, add a slot or open the full texture list.")
        .open("redesign.prepare", "design;fresh")
        .target("kit.header_menu.Textures")
        .action("Click \"Textures\" to look.")
        .missing("\"Textures\" is in the menu row at the top left of ReDesign.")
        .on_click("kit.header_menu.Textures")
        .press("kit.header_menu.Textures");
    t.step("Texture list",
           "\"Texture list\" opens the \"Textures\" tab in the settings. If the settings are hidden, they are shown "
           "first.")
        .open("redesign.prepare", "design;tab=material")
        .target("redesign.menu.texture_list")
        .focus("kit.header_menu.Textures")
        .focus("redesign.settings")
        .action("Click \"Textures\" at the top left, then click \"Texture list\".")
        .missing("Click \"Textures\" at the top left, then look for \"Texture list\".")
        .on_state("redesign.tab_textures")
        .press("kit.header_menu.Textures")
        .press("redesign.menu.texture_list");
    t.step("The Parameters menu",
           "\"Load parameters\" reads the shader's settings. \"Edit parameters\" opens the Parameters tab of "
           "ReShader.")
        .open("redesign.prepare", "design")
        .target("kit.header_menu.Parameters")
        .action("Click \"Parameters\" to look.")
        .missing("\"Parameters\" is in the menu row at the top left of ReDesign.")
        .on_click("kit.header_menu.Parameters")
        .press("kit.header_menu.Parameters");
    t.step("Make more room",
           "Press T to hide or show the reference list, and N to hide or show the settings. The \"View\" menu has the "
           "same commands.")
        .open("redesign.prepare", "design;library=1")
        .target("redesign.preview")
        .focus("redesign.library")
        .focus("kit.header_menu.View")
        .action("Click an empty part of the page, then press T.")
        .missing("The preview is in the middle of ReDesign.")
        .on_state("redesign.library_hidden")
        .request("redesign.set", "library=0");
    t.step("Library in the View menu",
           "\"Library\" shows or hides the reference list on the left. A tick beside a name means that part is shown.")
        .open("redesign.prepare", "design;library=1")
        .target("redesign.menu.library")
        .focus("kit.header_menu.View")
        .focus("redesign.library")
        .action("Click \"View\", then click \"Library\".")
        .missing("Click \"View\" at the top left, then look for \"Library\".")
        .on_state("redesign.library_hidden")
        .press("kit.header_menu.View")
        .press("redesign.menu.library");
    t.step("Properties in the View menu",
           "\"Properties\" shows or hides the settings on the right. When they are hidden, the preview uses the space.")
        .open("redesign.prepare", "design;library=1;settings=1")
        .target("redesign.menu.properties")
        .focus("kit.header_menu.View")
        .focus("redesign.settings")
        .action("Click \"View\", then click \"Properties\".")
        .missing("Click \"View\" at the top left, then look for \"Properties\".")
        .on_state("redesign.settings_hidden")
        .press("kit.header_menu.View")
        .press("redesign.menu.properties");
    t.step("Cube preview",
           "\"Cube preview\" switches the preview between a cube and a sphere. A tick means the cube is on. It does "
           "the same as \"Sphere\" and \"Cube\" in the preview.")
        .open("redesign.prepare", "design;settings=1;mesh=0")
        .target("redesign.menu.cube")
        .focus("kit.header_menu.View")
        .focus("redesign.preview")
        .action("Click \"View\", then click \"Cube preview\".")
        .missing("Click \"View\" at the top left, then look for \"Cube preview\".")
        .on_state("redesign.cube")
        .press("kit.header_menu.View")
        .press("redesign.menu.cube");
    t.step("Change the size of a part",
           "Drag the edge between 2 parts to resize them. This works for the reference list, the preview, the slots "
           "and the settings. Double-click an edge to return to the automatic size.")
        .open("redesign.prepare", "design;library=1;settings=1;mesh=0")
        .target("pane.redesign.library")
        .focus("redesign.library")
        .focus("redesign.preview")
        .missing("Press T to show the reference list on the left. The edge is on its right side.");
    t.step("Preview keys",
           "Press O to turn the preview a step, L to move the light a step, and Home to reset the view.")
        .open("redesign.prepare", "design;library=1;view")
        .target("redesign.preview")
        .action("Press O or L.")
        .missing("The preview is in the middle of ReDesign.")
        .on_state("redesign.stepped")
        .request("redesign.set", "step");
    t.step("Find any command",
           "F3 or Ctrl F opens the command search, a box that finds commands. Type \"material\" to see actions such "
           "as \"Validate material\". Press Esc to close it.")
        .open("redesign.prepare", "design")
        .target("redesign.preview")
        .action("Press F3 or Ctrl F.")
        .missing("The preview is in the middle of ReDesign.")
        .on_state("redesign.palette_open");
    t.step("Read the log",
           "\"Log\" opens the messages from the last job. Read the last lines first. \"Exit code: 0\" means the job "
           "finished without an error.")
        .open("redesign.prepare", "design;tab=material")
        .target("kit.header.log")
        .focus("redesign.settings")
        .action("Click \"Log\" in the top bar.")
        .missing("It is in the top bar of ReDesign. Make the window wider if you cannot see it.")
        .on_state("redesign.tab_log")
        .press("kit.header.log");
    t.step("The bottom line",
           "The status bar shows mouse hints and tells you whether RePackage is ready. Look here when you forget a "
           "control.")
        .open("redesign.prepare", "design")
        .target("redesign.status")
        .missing("The status bar is the thin line at the bottom of ReDesign.");
}
} // namespace
