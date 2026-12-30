// RePaint tutorials. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/repaint.
// The repaint.* requests are handled by tutorial_requests in modules/ReDesign/camo/universal_repaint_ui.inl. Builds are always the user's
// own click; every field points into the tutorial workspace, so that is where the results go.
#include "../universal_internal.hpp"
#include "foundation/ui_tutorial.hpp"
#include <atomic>
#include <fstream>
#include <iterator>
#include <mutex>

#define SHOW_PALETTE "tab=palette;command=0"
#define SHOW_MODEL "tab=model;command=0"
#define SHOW_MATERIAL "tab=material;command=0"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

// The practice model is the ReMDL tutorial crate with its 2 skins, built on this PC; no game files are used.
struct ModelFolder
{
    std::filesystem::path path;
    ~ModelFolder()
    {
        std::error_code ec;
        if (!path.empty())
            std::filesystem::remove_all(path, ec);
    }
};
std::string read_first(const std::filesystem::path &folder, const char *extension)
{
    for (const auto &entry : std::filesystem::recursive_directory_iterator(folder))
        if (entry.is_regular_file() && entry.path().extension() == extension)
        {
            std::ifstream in(entry.path(), std::ios::binary);
            return {std::istreambuf_iterator<char>(in), {}};
        }
    return {};
}
bool make_model(const std::filesystem::path &out, std::string &error, bool vertices)
{
    namespace ui = rsr::universal_internal;
    static std::mutex mutex;
    static std::string model, vertexData;
    static std::atomic<unsigned> serial{0};
    std::scoped_lock lock(mutex);
    if (model.empty() || vertexData.empty())
    {
        ModelFolder folder;
        const auto path = std::filesystem::temp_directory_path() /
                          ("rut-repaint-tutorial-" + std::to_string(GetCurrentProcessId()) + "-" +
                           std::to_string(GetTickCount64()) + "-" + std::to_string(serial.fetch_add(1)));
        if (!std::filesystem::create_directory(path))
        {
            error = "Could not make a temporary folder for the practice model.";
            return false;
        }
        folder.path = path;
        std::string report;
        if (ui::process({"studio", "compile", "--target", "apex-s3", "--outputs", "rmdl", "--bvh", "render", "--out",
                         rsr::path_text(path, false),
                         rsr::path_text(ui::root() / "app/tutorials/examples/remdl/crate_full.qc", false)},
                        ui::state().python, &report, nullptr) != 0)
        {
            error = report.empty() ? "ReMDL could not build the practice model." : report;
            return false;
        }
        auto first = read_first(path, ".rmdl"), second = read_first(path, ".vg");
        if (first.empty() || second.empty())
        {
            error = "ReMDL did not write the practice model.";
            return false;
        }
        model = std::move(first);
        vertexData = std::move(second);
    }
    const auto &bytes = vertices ? vertexData : model;
    std::ofstream file(out, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), std::streamsize(bytes.size()));
    file.close();
    if (!file)
        error = "Could not write " + rsr::path_text(out, false);
    return bool(file);
}
bool make_model_rmdl(const std::filesystem::path &out, std::string &error)
{
    return make_model(out, error, false);
}
bool make_model_vg(const std::filesystem::path &out, std::string &error)
{
    return make_model(out, error, true);
}
RSR_TUTORIAL_EXAMPLE("repaint/model/practice_crate.rmdl", make_model_rmdl);
RSR_TUTORIAL_EXAMPLE("repaint/model/practice_crate.vg", make_model_vg);

void begin(Tutorial &t)
{
    t.examples("repaint");
}
Step load_step(Tutorial &t, const char *tab)
{
    return t.step("Load the practice files",
                  "This uses small camo textures, a crate and a material made for this tutorial. Your own fields come "
                  "back when the tutorial ends.")
        .target("repaint.work")
        .missing("The left side of the Camo tab shows the steps of the open tab.")
        .action("Click Do it for me.")
        .path("repaint")
        .on_state("repaint.example_open")
        .request("repaint.load_example", tab)
        .wait_state("repaint.example_open");
}
Step paint_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("repaint.example_open", "This step needs the practice files.");
}

RSR_TUTORIAL_LESSON("repaint.example_open", "Load the practice files")
{
    load_step(t, "palette");
}

// ------------------------------------------------------------------------------------------------------------ start here
RSR_TUTORIAL("repaint.start", "repaint", "Start here", "Turn 4 camo textures into a palette and see what comes next.")
{
    begin(t);
    t.step("What the Camo tab is for",
           "The Camo tab adds camos to a model. The work has 3 parts: pack camo textures into a palette, add skins to the "
           "model, and build a material for each camo.");
    load_step(t, "palette");
    paint_step(t, "The 3 tabs",
               "Create palette, Apply to model and Build material are the 3 parts, in the order you use them. This "
               "tutorial starts with the palette.")
        .target("repaint.tab.palette")
        .focus("repaint.tab.model")
        .focus("repaint.tab.material")
        .missing("The tabs are at the top of the Camo tab.")
        .action("Click Create palette.")
        .on_click()
        .press("repaint.tab.palette");
    paint_step(t, "The camo textures",
               "Each DDS file in this list becomes a layer of the palette, and each layer is 1 camo. The first one, "
               "layer 0, is the default look.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.sources")
        .missing("The list is on the left of the Create palette tab.");
    paint_step(t, "Look at a camo", "Every layer also has a tile under the preview. Click the forest camo.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.tile.practice_forest")
        .missing("The tiles are under the preview, in the middle of the Camo tab.")
        .action("Click the practice_forest tile.")
        .on_click()
        .press("repaint.tile.practice_forest");
    paint_step(t, "See it on a shape", "The preview shows the layer on a sphere. Drag left or right to turn it.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.scene")
        .sharp()
        .missing("The preview is in the middle of the Camo tab.")
        .action("Drag in the preview, or click Next.");
    paint_step(t, "Do the textures match?",
               "All layers must have the same size, format and number of mip levels. Matched means they do. Needs "
               "input means a file is missing or does not match.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.step.2")
        .missing("Check texture profiles is on the left, under the list.");
    paint_step(t, "Where the palette goes",
               "Save output is the file that will be written. The Camo tab suggests a name next to your first texture. In "
               "this tutorial it is in a practice folder.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.field.output")
        .missing("The path is under Save output, on the left.")
        .action("Look at the path, then click Next.");
    paint_step(t, "Build it",
               "Build palette packs the 4 textures into 1 file. Click it yourself to start the build. The practice "
               "textures are not changed.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.build")
        .missing("Build palette is at the bottom of the left side.")
        .action("Click Build palette and wait for Built.")
        .on_state("repaint.built_palette");
    paint_step(t, "What was written",
               "Expected files lists the palette and a JSON report. The report records the layer order, which you need "
               "for the model and the materials.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.files")
        .missing("Expected files is at the bottom of the right side.")
        .path("repaint/palette");
    paint_step(t, "What comes next",
               "Apply to model gives a model 1 new skin per camo. Build material makes the material that each new skin "
               "uses.")
        .target("repaint.tab.model")
        .focus("repaint.tab.material")
        .missing("The tabs are at the top of the Camo tab.");
    t.step("Well done",
           "You built a camo palette. The other tutorials cover the palette, the preview, the model, the material and "
           "the log in detail. Pick them from the Tutorials menu in the menu bar.");
}

// --------------------------------------------------------------------------------------------------------- palette
RSR_TUTORIAL_LESSON("repaint.mismatch", "Load a texture that does not fit")
{
    t.step("Load a texture that does not fit", "This list includes a 5th practice texture with a different size.")
        .target("repaint.work")
        .missing("The left side of the Camo tab shows the list of textures.")
        .action("Click Do it for me.")
        .on_state("repaint.mismatch")
        .request("repaint.load_example", "palette;practice_small")
        .wait_state("repaint.mismatch");
}
RSR_TUTORIAL("repaint.palette", "repaint", "Create a palette", "Order the camo textures, fix a file that does not "
                                                               "match and build.")
{
    begin(t);
    t.step("Load 5 textures", "4 of these practice textures match. The 5th does not, so you can see what happens.")
        .target("repaint.work")
        .missing("The left side of the Camo tab shows the list of textures.")
        .action("Click Do it for me.")
        .path("repaint/palette")
        .on_state("repaint.mismatch")
        .request("repaint.load_example", "palette;practice_small")
        .wait_state("repaint.mismatch");
    paint_step(t, "Add your own textures",
               "Add DDS files opens a file window where you can pick several files at once. They are added to the end "
               "of the list. You do not need it now.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.add")
        .missing("Add DDS files is under the list on the left.")
        .action("Click Next.");
    paint_step(t, "Which files work",
               "Each file must be a single 2D texture saved as DDS with a DX10 header. The Camo tab does not convert or "
               "resize textures.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.sources")
        .missing("The list is on the left of the Create palette tab.");
    t.step("Find the problem",
           "Check texture profiles says Needs input. The line under it names the file that does not match, "
           "practice_small.dds. It is 128 x 128, while the others are 256 x 256.")
        .need("repaint.mismatch", "This step needs the practice texture that does not match.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.step.2")
        .missing("Check texture profiles is on the left, under the list.");
    t.step("Remove the file",
           "The cross takes a file off the list. The file itself stays on your disk. Scroll the list down to see the last "
           "file.")
        .need("repaint.mismatch", "This step needs the practice texture that does not match.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.remove.practice_small")
        .missing("The cross is at the right end of practice_small.dds in the list.")
        .action("Click the cross next to practice_small.dds.")
        .on_state("repaint.matched")
        .press("repaint.remove.practice_small");
    paint_step(t, "Replace a file", "Click a file name to choose a different file for that place in the list. The "
                                    "order stays the same.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.source.practice_sand")
        .missing("The file names are in the list on the left.")
        .action("Click Next.");
    paint_step(t, "Change the order",
               "The arrow moves a file up. The place in the list is the layer number, counted from 0. Keep the default look "
               "first.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.up.practice_night")
        .missing("The arrow is next to practice_night.dds in the list.")
        .action("Click the arrow next to practice_night.dds.")
        .on_click()
        .press("repaint.up.practice_night");
    paint_step(t, "Texture profile",
               "The right side shows what the files have in common: the number of layers, the size, the format and the "
               "mip levels. Recompression is Off, so no quality is lost.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.details")
        .missing("Texture profile is on the right of the Camo tab.");
    paint_step(t, "Choose the output file",
               "Type a path or click the folder to choose a place. If the file already exists, the Camo tab replaces it "
               "without asking. Use a new name to keep an old palette.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.field.output")
        .focus("repaint.browse.output")
        .missing("The path is under Save output, on the left.")
        .action("Leave the practice path and click Next.");
    paint_step(t, "Build the palette", "The button is grey until every step on the left is ready.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.build")
        .missing("Build palette is at the bottom of the left side.")
        .action("Click Build palette and wait for Built.")
        .on_state("repaint.built_palette");
    paint_step(t, "Open the folder",
               "Open folder shows the results in Windows Explorer. The JSON file next to the palette lists each layer "
               "and the file it came from.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.open_folder")
        .missing("Open folder is on the right, beside Expected files.")
        .action("Click it if you want to look, or click Next.")
        .path("repaint/palette");
}

// --------------------------------------------------------------------------------------------------------- preview
RSR_TUTORIAL("repaint.preview", "repaint", "The preview", "View a camo on different shapes and in different light.")
{
    begin(t);
    load_step(t, "palette");
    paint_step(t, "Pick a layer", "The tiles show every layer with its number. The selected tile has a coloured edge.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.tile.practice_sand")
        .missing("The tiles are under the preview, in the middle of the Camo tab.")
        .action("Click the practice_sand tile.")
        .on_click()
        .press("repaint.tile.practice_sand");
    paint_step(t, "Change the shape", "The first box above the preview sets the shape. A cube shows the camo on flat sides.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.shape")
        .sharp()
        .missing("The shape box is above the preview.")
        .action("Pick Cube.")
        .on_edit()
        .set_int("repaint.shape", 1);
    paint_step(t, "Change the light",
               "The second box sets the light. Studio is even, Daylight resembles outdoor light, and Rim light shines "
               "from behind.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.light")
        .sharp()
        .missing("The light box is above the preview, beside the shape box.")
        .action("Pick Daylight.")
        .on_edit()
        .set_int("repaint.light", 1);
    paint_step(t, "Turn it", "Hold the left mouse button in the preview and move left or right.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.scene")
        .sharp()
        .missing("The preview is in the middle of the Camo tab.")
        .action("Drag in the preview.")
        .on_state("repaint.turned");
    paint_step(t, "Zoom", "Turn the mouse wheel to make the picture larger or smaller.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.scene")
        .sharp()
        .missing("The preview is in the middle of the Camo tab.")
        .action("Turn the mouse wheel over the preview.")
        .on_state("repaint.zoomed");
    paint_step(t, "Reset the view", "Reset view restores the original angle, zoom and light.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.reset_view")
        .missing("Reset view is the round arrow at the right end above the preview.")
        .action("Click the round arrow.")
        .on_click()
        .press("repaint.reset_view");
    paint_step(t, "See it on the model",
               "In Apply to model the shape box also has Model. It shows your model with its game materials. For that, "
               "The Camo tab needs an RPAK that holds those materials. There is none for the practice crate, so the preview "
               "stays empty.")
        .open("repaint.show", SHOW_MODEL)
        .target("repaint.shape")
        .missing("The shape box is above the preview.");
    paint_step(t, "See the game material",
               "In Build material the shape box has Source. It shows the original material with the game shaders. It needs "
               "an RPAK and a Source GUID, so it also stays empty here.")
        .open("repaint.show", SHOW_MATERIAL)
        .target("repaint.shape")
        .missing("The shape box is above the preview.");
}

// ----------------------------------------------------------------------------------------------------------- model
RSR_TUTORIAL("repaint.model", "repaint", "Apply to a model", "Give a model 1 new skin for each camo.")
{
    begin(t);
    load_step(t, "model");
    paint_step(t, "What this tab does",
               "A skin is a set of materials that a model can switch to. This tab adds a skin for every layer after "
               "layer 0. The shape of the model and its existing skins stay the same.")
        .open("repaint.show", SHOW_MODEL)
        .target("repaint.work")
        .missing("The left side of the Camo tab shows the steps of the open tab.");
    paint_step(t, "The model",
               "The model must be an RMDL for Apex Season 3, version 54. It must already have a 2nd skin that uses camo "
               "materials. The practice crate was made that way.")
        .open("repaint.show", SHOW_MODEL)
        .target("repaint.field.source")
        .focus("repaint.browse.source")
        .missing("The path is under Choose a model, on the left.");
    paint_step(t, "The material list",
               "The model identifies its materials only by numbers, called GUIDs. This JSON file says which material "
               "each GUID belongs to. If a file named materials_by_guid.json is next to the model, the Camo tab finds it by "
               "itself.")
        .open("repaint.show", SHOW_MODEL)
        .target("repaint.field.metadata")
        .focus("repaint.browse.metadata")
        .missing("The path is under Match material slots, on the left.");
    paint_step(t, "Layer count",
               "This is the number of layers in the palette. The Camo tab reads it from the palette report, or counts your "
               "textures if there is no report yet.")
        .open("repaint.show", SHOW_MODEL)
        .target("repaint.field.layers")
        .missing("Layer count is on the right, under Detected values.");
    paint_step(t, "Palette report",
               "If you built your palette earlier, choose its JSON report here. The layer count then comes from that "
               "file. You can leave this empty.")
        .open("repaint.show", SHOW_MODEL)
        .target("repaint.field.report")
        .focus("repaint.browse.report")
        .missing("Palette report (optional) is on the right, under Detected values.");
    paint_step(t, "Namespace",
               "This name becomes part of the path of the new materials. Use the same name here and in Build material, or "
               "the model will not find them.")
        .open("repaint.show", SHOW_MODEL)
        .target("repaint.field.namespace")
        .missing("Namespace is on the right, under Detected values.");
    paint_step(t, "Where the new model goes",
               "The new model gets its own name ending in .camo.rmdl, and your original is not changed. An older file "
               "with the same name is replaced without asking.")
        .open("repaint.show", SHOW_MODEL)
        .target("repaint.field.output")
        .missing("The path is under Save output, on the left.")
        .action("Leave the practice path and click Next.");
    paint_step(t, "Apply the palette", "This writes the new model to the practice folder. Click the button yourself to "
                                       "start.")
        .open("repaint.show", SHOW_MODEL)
        .target("repaint.build")
        .missing("The Apply to model button is at the bottom of the left side.")
        .action("Click Apply to model at the bottom left and wait for Built.")
        .on_state("repaint.built_model");
    paint_step(t, "Read the skin mapping",
               "Skin mapping shows which skin each layer became. The crate had skins 0 and 1, so the new skins start at 2. "
               "Layer 0 keeps skin 0.")
        .open("repaint.show", SHOW_MODEL)
        .target("repaint.skins")
        .focus("repaint.details")
        .missing("Skin mapping is on the right. The list appears after a build.")
        .path("repaint/model");
    paint_step(t, "Now the materials",
               "Each new skin points to a material that does not exist yet. You make these in Build material, 1 for "
               "each layer after layer 0.")
        .target("repaint.tab.material")
        .missing("Build material is a tab at the top of the Camo tab.");
}

// -------------------------------------------------------------------------------------------------------- material
RSR_TUTORIAL("repaint.material", "repaint", "Build a material", "Make the material that shows a camo on the model.")
{
    begin(t);
    load_step(t, "material");
    paint_step(t, "What this tab does",
               "This tab copies a camo material and ties the copy to 1 layer of the palette. Repeat it for each layer "
               "your model uses.")
        .open("repaint.show", SHOW_MATERIAL)
        .target("repaint.work")
        .missing("The left side of the Camo tab shows the steps of the open tab.");
    paint_step(t, "The material file",
               "This is the JSON file of an exported material. The material must have its camo override turned on. The "
               "practice file was written for this tutorial with made up numbers, so it will not work in a game.")
        .open("repaint.show", SHOW_MATERIAL)
        .target("repaint.field.metadata")
        .focus("repaint.browse.metadata")
        .missing("The path is under Choose a material, on the left.");
    paint_step(t, "Pick the layer",
               "Click a tile to choose the camo. The box on the left changes with it.")
        .open("repaint.show", SHOW_MATERIAL)
        .target("repaint.tile.practice_forest")
        .focus("repaint.layer_box")
        .missing("The tiles are under the preview, in the middle of the Camo tab.")
        .action("Click the practice_forest tile.")
        .on_click()
        .press("repaint.tile.practice_forest");
    paint_step(t, "Or use the box",
               "The box lists the same layers. If the Create palette tab has no textures, you type the layer number here "
               "instead, from 0 to 254.")
        .open("repaint.show", SHOW_MATERIAL)
        .target("repaint.layer_box")
        .missing("The box is under Select a palette layer, on the left.");
    paint_step(t, "Uber data",
               "This file holds the settings of the material, such as its colours. The Camo tab looks for a .uber file with the "
               "same name as the material.")
        .open("repaint.show", SHOW_MATERIAL)
        .target("repaint.field.uber")
        .focus("repaint.browse.uber")
        .missing("Uber data is on the right, under Detected values.");
    paint_step(t, "Shader profile",
               "This JSON file describes the modified shader that can read a palette. The Camo tab looks for "
               "camo_patched.json next to the material.")
        .open("repaint.show", SHOW_MATERIAL)
        .target("repaint.field.shader")
        .focus("repaint.browse.shader")
        .missing("Shader profile is on the right, under Detected values.");
    paint_step(t, "The 2 GUIDs",
               "Palette GUID identifies your palette texture in the game. Source GUID identifies the original "
               "material. Both are filled in when the material file contains them.")
        .open("repaint.show", SHOW_MATERIAL)
        .target("repaint.field.palette_guid")
        .focus("repaint.field.source_guid")
        .missing("Palette GUID and Source GUID are on the right, under Detected values.");
    paint_step(t, "Namespace",
               "Use the same name as in Apply to model. It is part of the path where the model looks for the material.")
        .open("repaint.show", SHOW_MATERIAL)
        .target("repaint.field.namespace")
        .missing("Namespace is on the right, under Detected values.");
    paint_step(t, "Build the material",
               "The file names include the layer number, so each layer gets its own files. If they already exist, they "
               "are replaced without asking.")
        .need("repaint.layer_chosen", "Choose a layer first.")
        .open("repaint.show", SHOW_MATERIAL)
        .target("repaint.build")
        .focus("repaint.field.output")
        .missing("The Build material button is at the bottom of the left side.")
        .action("Click Build material at the bottom left and wait for Built.")
        .on_state("repaint.built_material");
    paint_step(t, "What was written",
               "There are 3 files: the material, its uber data and a report. The report has a route, the path the "
               "material must have when you pack it into an RPAK.")
        .open("repaint.show", SHOW_MATERIAL)
        .target("repaint.files")
        .missing("Expected files is at the bottom of the right side.")
        .path("repaint/material");
    t.step("The last step",
           "The Camo tab makes the files but does not install them. To see the camos in the game, pack the palette, the "
           "model and the materials into an RPAK, for example with RePackage.");
}
RSR_TUTORIAL_LESSON("repaint.layer_chosen", "Choose a layer")
{
    paint_step(t, "Choose a layer", "The material needs a palette layer. Click a tile under the preview.")
        .open("repaint.show", SHOW_MATERIAL)
        .target("repaint.tile.practice_forest")
        .missing("The tiles are under the preview, in the middle of the Camo tab.")
        .action("Click the practice_forest tile.")
        .on_state("repaint.layer_chosen")
        .press("repaint.tile.practice_forest");
}

// -------------------------------------------------------------------------------------------------------- advanced
RSR_TUTORIAL("repaint.advanced", "repaint", "Advanced options", "Find every field in 1 place, the preview package and "
                                                                "more.")
{
    begin(t);
    load_step(t, "material");
    paint_step(t, "Open Advanced", "Most work never needs this window. It has every field of the open tab and a few extras.")
        .open("repaint.show", SHOW_MATERIAL)
        .target("repaint.advanced")
        .missing("Advanced is at the bottom of the left side.")
        .action("Click Advanced.")
        .on_click()
        .press("repaint.advanced");
    paint_step(t, "Switch the tab here",
               "The 3 buttons at the top switch between the 3 steps. They also close this window.")
        .open("repaint.show", SHOW_MATERIAL ";advanced=1")
        .target("repaint.advanced_tab.palette")
        .focus("repaint.advanced_tab.model")
        .focus("repaint.advanced_tab.material")
        .missing("The buttons are at the top of the Advanced window.");
    paint_step(t, "All fields",
               "These are the same values as on the page, and changing one here changes it there too. Hover over a "
               "long value to read all of it.")
        .open("repaint.show", SHOW_MATERIAL ";advanced=1")
        .target("systems.field.metadata")
        .missing("The fields are in the Advanced window, under the 3 buttons.");
    paint_step(t, "A field found only here",
               "Some materials have a second material linked to them, called the colpass material. This optional JSON "
               "file lists those by GUID, so that they are copied for the layer too.")
        .open("repaint.show", SHOW_MATERIAL ";advanced=1")
        .target("systems.field.colpass_metadata")
        .missing("The colpass field is in the Advanced window. Scroll down to see it.");
    paint_step(t, "Additional arguments",
               "Text here is added to the end of the command. It is meant for people who know the command line. Leave "
               "it empty if you are not sure.")
        .open("repaint.show", SHOW_MATERIAL ";advanced=1")
        .target("repaint.extra")
        .missing("Additional arguments is in the Advanced window, under the fields.");
    paint_step(t, "Preview package",
               "Choose an RPAK from your game here to use its materials in the Model and Source previews. The package "
               "is only read. There is no practice package, so leave this empty.")
        .open("repaint.show", SHOW_MATERIAL ";advanced=1")
        .target("repaint.field.package")
        .focus("repaint.browse.package")
        .missing("Preview package (optional) is in the Advanced window. Scroll down to see it.");
    paint_step(t, "Copy buttons",
               "Copy command puts the full command on the clipboard. Copy log does the same with the messages of "
               "recent jobs. Both are useful when you ask someone for help.")
        .open("repaint.show", SHOW_MATERIAL ";advanced=1")
        .target("repaint.copy_command")
        .focus("repaint.copy_log")
        .missing("The copy buttons are near the bottom of the Advanced window.");
    paint_step(t, "Job queue",
               "This row shows whether RUT is working, how many jobs are waiting and how many are finished. The "
               "buttons cancel the job, clear the log and save the log. Cancel stops every waiting job, not only those "
               "from the Camo tab.")
        .open("repaint.show", SHOW_MATERIAL ";advanced=1")
        .target("repaint.jobs")
        .missing("Job queue is near the bottom of the Advanced window.");
    paint_step(t, "Close it", "Done closes the window. Your values are kept.")
        .open("repaint.show", SHOW_MATERIAL ";advanced=1")
        .target("repaint.advanced_done")
        .missing("Done is at the very bottom of the Advanced window.")
        .action("Click Done.")
        .on_click()
        .press("repaint.advanced_done");
}

// ------------------------------------------------------------------------------------------------------------- log
RSR_TUTORIAL("repaint.log", "repaint", "The log and the command", "See what a build did and what to check afterwards.")
{
    begin(t);
    load_step(t, "palette");
    paint_step(t, "Run a build", "To have a job to look at, build the practice palette.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.build")
        .missing("Build palette is at the bottom of the left side.")
        .action("Click Build palette and wait for Built.")
        .on_state("repaint.built_palette");
    paint_step(t, "Live log",
               "Each job adds lines with the time, the part of the tab and what happened. If a build fails, the reason "
               "is shown here.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.events")
        .missing("The log is at the bottom of the Camo tab.");
    paint_step(t, "After the build", "This tells you what to check in the files that were written. The advice depends "
                                     "on the open tab.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.after_build")
        .missing("After the build is at the bottom right, beside the log. It is hidden while Command is open.");
    paint_step(t, "See the command", "Command shows the exact command the button runs, with your values in it.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.log_tab.command")
        .missing("Command is above the log, beside Live log.")
        .action("Click Command.")
        .on_click()
        .press("repaint.log_tab.command");
    paint_step(t, "Back to the log", "Live log shows the messages again.")
        .open("repaint.show", "tab=palette;command=1")
        .target("repaint.log_tab.log")
        .missing("Live log is above the log, at the left.")
        .action("Click Live log.")
        .on_click()
        .press("repaint.log_tab.log");
    paint_step(t, "Clear the log",
               "Reset log removes all messages of the Camo tab, including those of your own earlier jobs. The files stay. You "
               "do not need to click it now.")
        .open("repaint.show", SHOW_PALETTE)
        .target("repaint.reset_log")
        .missing("Reset log is at the right end above the log.")
        .action("Click Next.");
    paint_step(t, "The bottom bar",
               "The bar shows whether a job is running and which tab is open. When a required field is empty, it also "
               "names that field.")
        .target("repaint.footer")
        .focus("repaint.project")
        .missing("The bar is at the very bottom of the Camo tab.");
}
} // namespace
