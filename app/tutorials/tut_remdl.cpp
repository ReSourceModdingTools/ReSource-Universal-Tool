// ReMDL tutorials. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/remdl.
// The arguments of remdl.prepare are read by studio_tutorial_prepare in modules/ReMDL/universal_studio_ui.inl.
#include "../universal_internal.hpp"
#include "foundation/ui_tutorial.hpp"

#include <atomic>
#include <fstream>
#include <iterator>
#include <mutex>

// Panel layout most steps start from; a later entry in the same argument wins.
#define PANELS "qc=0;log=0;props=1;maximized=0;command=0;more=0"
#define EMPTY "task=compile;input=;" PANELS
#define CRATE "task=compile;input=remdl/crate.qc;" PANELS
#define APEX CRATE ";field.target=apex-s3;outputs=rmdl"
#define RECIPE CRATE ";qc=1"
#define PARTS CRATE ";more=1"
#define FULL "task=compile;input=remdl/crate_full.qc;" PANELS
#define MESH "task=qc;input=remdl/crate.smd;" PANELS
#define ARM "task=compile;input=remdl/arm.qc;" PANELS
#define MOVE "task=compile-animation;input=remdl/arm.qc;" PANELS

namespace
{
using rsr::ui::tutorial::Tutorial;

// ------------------------------------------------------------------------------------------------ built example files
// Finished models for the tutorials that take one apart. ReMDL builds them from the shipped practice sources; each
// source is built once per run of RUT and kept in memory, so restarting a tutorial does not wait again.
struct BuildFolder
{
    std::filesystem::path path;
    ~BuildFolder()
    {
        std::error_code ec;
        if (!path.empty())
            std::filesystem::remove_all(path, ec);
    }
};
struct BuiltPair
{
    std::string first, second;
};
std::string read_built(const std::filesystem::path &folder, const char *extension)
{
    for (const auto &entry : std::filesystem::recursive_directory_iterator(folder))
        if (entry.is_regular_file() && entry.path().extension() == extension)
        {
            std::ifstream in(entry.path(), std::ios::binary);
            return {std::istreambuf_iterator<char>(in), {}};
        }
    return {};
}
bool build_pair(BuiltPair &pair, std::vector<std::string> args, const char *source, const char *first,
                const char *second, std::string &error)
{
    namespace ui = rsr::universal_internal;
    if (!pair.first.empty() && !pair.second.empty())
        return true;
    static std::atomic<unsigned> serial{0};
    BuildFolder folder;
    const auto path = std::filesystem::temp_directory_path() /
                      ("rut-remdl-tutorial-" + std::to_string(GetCurrentProcessId()) + "-" +
                       std::to_string(GetTickCount64()) + "-" + std::to_string(serial.fetch_add(1)));
    if (!std::filesystem::create_directory(path))
    {
        error = "Could not make a temporary folder for the practice model.";
        return false;
    }
    folder.path = path;
    args.push_back("--out");
    args.push_back(rsr::path_text(path, false));
    args.push_back(rsr::path_text(ui::root() / "app/tutorials/examples/remdl" / source, false));
    std::string report;
    if (ui::process(args, ui::state().python, &report, nullptr) != 0)
    {
        error = report.empty() ? "ReMDL could not build the practice model." : report;
        return false;
    }
    BuiltPair built{read_built(path, first), read_built(path, second)};
    if (built.first.empty() || built.second.empty())
    {
        error = std::string("ReMDL made no ") + (built.first.empty() ? first : second) + " file for the practice model.";
        return false;
    }
    pair = std::move(built);
    return true;
}
bool write_built(const std::filesystem::path &out, const std::string &bytes, std::string &error)
{
    std::ofstream file(out, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), std::streamsize(bytes.size()));
    file.close();
    if (!file)
        error = "Could not write " + rsr::path_text(out, false);
    return bool(file);
}
bool make_crate(const std::filesystem::path &out, std::string &error, bool vertices)
{
    static std::mutex mutex;
    static BuiltPair pair;
    std::scoped_lock lock(mutex);
    return build_pair(pair, {"studio", "compile", "--target", "apex-s3", "--outputs", "rmdl", "--bvh", "render"},
                      "crate.qc", ".rmdl", ".vg", error) &&
           write_built(out, vertices ? pair.second : pair.first, error);
}
bool make_arm(const std::filesystem::path &out, std::string &error, bool rig)
{
    static std::mutex mutex;
    static BuiltPair pair;
    std::scoped_lock lock(mutex);
    return build_pair(pair, {"studio", "compile-animation"}, "arm.qc", ".rseq", ".rrig", error) &&
           write_built(out, rig ? pair.second : pair.first, error);
}
bool make_crate_rmdl(const std::filesystem::path &out, std::string &error)
{
    return make_crate(out, error, false);
}
bool make_crate_vg(const std::filesystem::path &out, std::string &error)
{
    return make_crate(out, error, true);
}
bool make_arm_rseq(const std::filesystem::path &out, std::string &error)
{
    return make_arm(out, error, false);
}
bool make_arm_rrig(const std::filesystem::path &out, std::string &error)
{
    return make_arm(out, error, true);
}
RSR_TUTORIAL_EXAMPLE("remdl-built/crate.rmdl", make_crate_rmdl);
RSR_TUTORIAL_EXAMPLE("remdl-built/crate.vg", make_crate_vg);
RSR_TUTORIAL_EXAMPLE("remdl-built/arm.rseq", make_arm_rseq);
RSR_TUTORIAL_EXAMPLE("remdl-built/arm.rrig", make_arm_rrig);

// ------------------------------------------------------------------------------------------------------------ lessons
RSR_TUTORIAL_LESSON("remdl.has_model", "Wait for the preview")
{
    t.step("Wait for the preview",
           "ReMDL is building a preview of the practice model. This can take a few seconds. The tutorial continues by "
           "itself when the model appears.")
        .open("remdl.prepare", "input?=remdl/crate.qc;maximized=0")
        .target("remdl.viewport")
        .missing("The preview is the large area in the middle of ReMDL.")
        .on_state("remdl.has_model");
}
RSR_TUTORIAL_LESSON("remdl.sequence_on", "Choose an animation")
{
    t.step("Choose an animation",
           "The animation controls only appear once an animation is chosen. The Sequence menu lists every animation in "
           "the model.")
        .open("remdl.prepare", MOVE)
        .target("kit.header_menu.Sequence")
        .focus("remdl.viewport")
        .action("Click Sequence, then idle.")
        .missing("The menu is at the top left of the preview.")
        .need("remdl.has_model", "This step needs a model in the preview.")
        .on_state("remdl.sequence_on")
        .press("kit.header_menu.Sequence")
        .wait(0.6f)
        .press("remdl.sequence.0");
}
RSR_TUTORIAL_LESSON("remdl.qc_unsaved", "Make a small change")
{
    t.step("Make a small change",
           "Add any note to the practice recipe. A note starts with // and has no effect on the model.")
        .open("remdl.prepare", RECIPE)
        .target("remdl.qc.editor")
        .focus("remdl.qc")
        .action("Add a note on a new line, then click outside the text.")
        .missing("The text is in the QC source panel on the left. Press T to show it.")
        .on_state("remdl.qc_dirty")
        .request("remdl.prepare", "append_text=// my first edit");
}

// ---------------------------------------------------------------------------------------------------------- Start here
RSR_TUTORIAL("remdl.basics", "remdl", "Start here", "Learn what each area of the ReMDL screen does.")
{
    t.examples("remdl").unsaved("remdl.unsaved");

    t.step("Welcome to ReMDL",
           "ReMDL builds 3D models for games and turns finished game models back into editable files. A 3D model is a "
           "surface made of small triangles. This tour explains each part of the screen. It only opens small practice "
           "files, and nothing in it changes your own files.")
        .open("remdl.prepare", EMPTY)
        .target("remdl.viewport")
        .missing("The preview is the large area in the middle of ReMDL.");

    t.step("Files in, model out",
           "You start with source files. An SMD or DMX file holds the triangles, the bones or the movement. A QC file "
           "is a short text recipe that lists which of those files belong to 1 model. ReMDL reads the recipe and "
           "writes a finished model file that the game can load. This is called compiling.")
        .open("remdl.prepare", EMPTY)
        .target("remdl.welcome")
        .missing("The welcome screen is in the middle. It only appears while no file is open.");

    t.step("The welcome screen",
           "\"Drop a model to start\" appears when no file is open. \"Open file\" lets you choose a file. \"New QC\" "
           "takes you to the task that writes a first recipe for you. \"RECENT\" lists files you opened before, so you "
           "can reopen them with 1 click.")
        .open("remdl.prepare", EMPTY)
        .target("remdl.welcome")
        .missing("The welcome screen is in the middle. It only appears while no file is open.");

    t.step("Drop a file",
           "You can drag a file from a Windows folder onto ReMDL. When you see \"Drop to open in ReMDL\", release the "
           "mouse button. ReMDL opens the file and picks a task that suits it.")
        .open("remdl.prepare", EMPTY)
        .target("remdl.welcome")
        .focus("remdl.viewport")
        .focus("remdl.props")
        .action("Drag the file below onto the preview, or let the tutorial open it.")
        .missing("The welcome screen is in the middle. It only appears while no file is open.")
        .path("remdl/crate.qc")
        .on_state("remdl.has_input")
        .request("remdl.prepare", "input=remdl/crate.qc");

    t.step("The preview",
           "This large area shows your model in 3D once a file is open. You can turn it, zoom in and check it before "
           "you compile anything. The tutorial has opened a practice crate for you.")
        .open("remdl.prepare", CRATE)
        .target("remdl.viewport")
        .missing("The preview is the large area in the middle of ReMDL.");

    t.step("Preview tools",
           "These 4 buttons control the preview. The first 2 choose how the camera moves. The third lets you click "
           "bones, the joints that move parts of a model. The last one brings the whole model back into view if you "
           "lose it.")
        .open("remdl.prepare", CRATE)
        .target("remdl.ribbon")
        .focus("remdl.viewport")
        .missing("The 4 buttons are at the left edge of the preview.");

    t.step("Preview options",
           "This row changes how the model is shown, for example with a floor grid or as a wireframe. It only affects "
           "the view, not the model itself.")
        .open("remdl.prepare", CRATE)
        .target("remdl.pvhead")
        .focus("remdl.viewport")
        .missing("The row is at the top of the preview.");

    t.step("The task column",
           "Everything ReMDL can do is listed as a task in this column. Pick a task, fill in its boxes, then press the "
           "button below them.")
        .open("remdl.prepare", CRATE)
        .target("remdl.props")
        .missing("The task column is on the right. Press N to show it.");

    t.step("Task groups",
           "These tabs sort the tasks. \"Models\" builds and unpacks models. \"QC\" writes parts of a recipe. "
           "\"Physics\" makes collision, the simple shape a game uses to decide what the model bumps into. \"Inspect\" "
           "only reads files. \"Advanced\" is for special collision data. \"Custom CLI\" is for typed commands.")
        .open("remdl.prepare", CRATE)
        .target("kit.proptab.props.Inspect")
        .focus("remdl.props")
        .action("Click the Inspect tab.")
        .missing("The tabs are at the edge of the task column on the right. Press N to show the column.")
        .on_click()
        .press("kit.proptab.props.Inspect");

    t.step("Choose a task",
           "Each card is 1 task. The chosen card shows a short description. Hold the mouse over another card to read "
           "what it does. \"Compile model\" is the one you will use most.")
        .open("remdl.prepare", CRATE ";tab=0")
        .target("remdl.card.compile")
        .focus("remdl.props")
        .action("Click Compile model.")
        .missing("The task cards are at the top of the task column on the right.")
        .on_click()
        .press("remdl.card.compile");

    t.step("The QC source panel",
           "You can read and edit the recipe here, without another program. Open the panel with \"QC source\" under "
           "the run button, or press T.")
        .open("remdl.prepare", CRATE)
        .target("remdl.qc_link")
        .focus("remdl.props")
        .action("Click QC source, or press T.")
        .missing("QC source is in the task column on the right, under the run button.")
        .on_state("remdl.qc_open")
        .press("remdl.qc_link");

    t.step("The recipe is open",
           "This is the text of the practice crate recipe. A later tutorial explains each line. For now, just remember "
           "that this is where you edit it.")
        .open("remdl.prepare", CRATE ";qc=1")
        .target("remdl.qc")
        .missing("The QC source panel is on the left. Press T to show it.");

    t.step("The summary bar",
           "After a task runs, this line tells you in plain words whether it worked, how long it took and whether "
           "there were warnings. Before the first run it says \"No runs yet\".")
        .open("remdl.prepare", CRATE)
        .target("remdl.summary")
        .missing("The summary bar is the line under the preview.");

    t.step("The log",
           "The log holds every message from the last run. If something fails, the reason is here. Click \"Show log\" "
           "to open it.")
        .open("remdl.prepare", CRATE)
        .target("remdl.show_log")
        .focus("remdl.summary")
        .action("Click Show log.")
        .missing("Show log is at the right end of the summary bar, under the preview.")
        .on_state("remdl.log_open")
        .press("remdl.show_log");

    t.step("The status bar",
           "The bottom line shows whether ReMDL is \"Ready\" or \"Running\". It also shows \"ReMDL CLI ready\". CLI "
           "means command line interface, here the small program that does the work behind these buttons. If it says "
           "\"ReMDL CLI missing\", no task can run until that program is found.")
        .open("remdl.prepare", CRATE ";log=1;dock=0")
        .target("remdl.status")
        .missing("The status bar is the last line of the window.");

    t.step("Resize the areas",
           "Drag the thin lines between areas to make them wider or taller. This only changes the layout, not your model.")
        .open("remdl.prepare", CRATE ";qc=1;log=1;dock=0")
        .target("remdl.splitter.props")
        .focus("remdl.splitter.qc")
        .focus("remdl.splitter.log")
        .action("Drag a line if you want, then press Next.")
        .missing("The line is between the preview and the task column on the right.")
        .sharp();

    t.step("More room for the model",
           "Press Ctrl Space to hide the side areas and see only the preview. Press it again to bring them back. The "
           "next step of this tutorial also brings them back.")
        .open("remdl.prepare", CRATE ";qc=1")
        .target("remdl.viewport")
        .action("Press Ctrl Space.")
        .missing("The preview is the large area in the middle of ReMDL.")
        .sharp()
        .on_state("remdl.maximized")
        .request("remdl.prepare", "maximized=1");

    t.step("You know the screen",
           "Next, try \"Your first recipe\". It creates the recipe for a model from a plain mesh file, 1 step at a time.")
        .open("remdl.prepare", CRATE)
        .target("remdl.menubar")
        .missing("The menus are at the top left of ReMDL.");
}

// --------------------------------------------------------------------------------------------------- Your first recipe
RSR_TUTORIAL("remdl.recipe", "remdl", "Your first recipe", "Turn a plain mesh file into a QC recipe.")
{
    t.examples("remdl").unsaved("remdl.unsaved");

    t.step("From a shape to a recipe",
           "3D programs such as Blender can save a shape as an SMD file. A game model also needs a name and some "
           "settings, and those go in a QC file. You do not have to write it by hand, because ReMDL can create it.")
        .open("remdl.prepare", "task=compile;input=;" PANELS)
        .target("remdl.props")
        .focus("remdl.welcome")
        .missing("The task column is on the right. Press N to show it.");

    t.step("Pick Generate QC",
           "\"New QC\" in the \"File\" menu and on the welcome screen both lead to this task. It reads your shape and "
           "writes a matching recipe.")
        .open("remdl.prepare", "task=compile;input=;" PANELS)
        .target("remdl.card.qc")
        .focus("remdl.props")
        .action("Click Generate QC.")
        .missing("The task cards are at the top of the task column on the right.")
        .on_state("remdl.task_is.qc")
        .press("remdl.card.qc");

    t.step("Choose the mesh",
           "A mesh is the set of triangles that forms a shape. Drop an SMD or DMX file on \"Input file\", or press its "
           "folder button to browse. \"Do it for me\" fills in the practice crate.")
        .open("remdl.prepare", "task=qc;input=;" PANELS)
        .target("remdl.field.input")
        .focus("remdl.props")
        .focus("remdl.viewport")
        .action("Click the folder button and choose the file below, or drop the file on the box.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .path("remdl/crate.smd")
        .on_state("remdl.has_input")
        .request("remdl.prepare", "input=remdl/crate.smd");

    t.step("Look before you build",
           "The preview now shows your shape. ReMDL built it in a temporary folder that it deletes afterwards, so "
           "nothing was added to your project. If the shape looks wrong here, fix it in your 3D program first.")
        .open("remdl.prepare", MESH)
        .target("remdl.viewport")
        .missing("The preview is the large area in the middle of ReMDL.")
        .need("remdl.has_model", "This step needs a model in the preview.");

    t.step("Where results go",
           "\"Output\" is the folder for the results. If you leave it blank, ReMDL uses a folder called remdl-output "
           "beside your input file. A separate folder keeps finished files apart from your sources.")
        .open("remdl.prepare", MESH ";out=")
        .target("remdl.field.out")
        .focus("remdl.props")
        .action("Choose a folder, or let the tutorial fill the box.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .on_state("remdl.has_out")
        .request("remdl.prepare", "out=remdl/first-recipe");

    t.step("The model name",
           "\"Modelname\" is under \"More options\". It is the path the game uses to find the model, for example "
           "props/my_crate.mdl. If you leave it blank, the name comes from your file.")
        .open("remdl.prepare", MESH ";more=1;field.modelname=")
        .target("remdl.field.modelname")
        .focus("remdl.props")
        .action("Type a model name, then press Enter.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .on_state("remdl.has_modelname")
        .request("remdl.prepare", "type.modelname=props/my_crate.mdl");

    t.step("Other recipe options",
           "\"Collision\" takes a second, simpler SMD that the game uses for collisions. \"Mass\" is the weight, and "
           "it only works together with \"Collision\". \"Definebone\" writes the bones into the recipe as text. For a "
           "crate you can leave all 3 alone.")
        .open("remdl.prepare", MESH ";more=1")
        .target("remdl.field.collision")
        .focus("remdl.field.mass")
        .focus("remdl.field.definebone")
        .missing("This box is in the task column on the right. Optional boxes are under More options.");

    t.step("Write the recipe",
           "Press the button to run the task. It writes 1 small QC file to the output folder and leaves your mesh "
           "unchanged. If a file with that name already exists, ReMDL stops instead of replacing it.")
        .open("remdl.prepare", MESH ";out?=remdl/first-recipe")
        .target("remdl.run")
        .focus("remdl.props")
        .focus("remdl.summary")
        .action("Press the run button.")
        .missing("The run button is in the task column on the right, under the boxes. Scroll the column down if you do "
                 "not see it.")
        .on_state("remdl.run_finished");

    t.step("Did it work?",
           "The summary bar says whether the task finished or failed. The new file is in the \"Last output\" list. "
           "Click a file in that list to show it in Windows Explorer.")
        .open("remdl.prepare", "props=1;maximized=0")
        .target("remdl.last_output")
        .focus("remdl.props")
        .focus("remdl.summary")
        .missing("Last output is at the bottom of the task column on the right. It appears after a task has made files.");

    t.step("Send it to Compile",
           "\"Generated assets\" lists files that another task can use. \"Send to Compile\" opens your new recipe in "
           "the \"Compile model\" task, so you do not have to look for it.")
        .open("remdl.prepare", "task=qc;props=1;maximized=0;made=qc:remdl/crate.qc")
        .target("remdl.generated.send")
        .focus("remdl.generated")
        .action("Click Send to Compile.")
        .missing("Generated assets is at the bottom of the task column on the right. It appears after a task has made "
                 "a file.")
        .on_state("remdl.task_is.compile")
        .press("remdl.generated.send");

    t.step("Ready to compile",
           "Your recipe is now the input of \"Compile model\". The next tutorial builds the finished model from it.")
        .open("remdl.prepare", "task=compile;input?=remdl/crate.qc;" PANELS)
        .target("remdl.field.input")
        .focus("remdl.props")
        .missing("This box is in the task column on the right. Optional boxes are under More options.");
}

// ----------------------------------------------------------------------------------------------------- Compile a model
RSR_TUTORIAL("remdl.compile", "remdl", "Compile a model", "Build a finished model from a recipe.")
{
    t.examples("remdl").unsaved("remdl.unsaved");

    t.step("What compiling does",
           "Compiling turns your text recipe and its source files into the compact files a game reads. Compile again "
           "each time you change a source file.")
        .open("remdl.prepare", CRATE)
        .target("remdl.title")
        .focus("remdl.props")
        .missing("The task name is in the task column on the right, under the task cards.");

    t.step("The input",
           "\"QC / SMD\" takes the recipe. It also accepts an SMD or DMX on its own. A recipe is better, because it "
           "can also define names, skins, collision and animations.")
        .open("remdl.prepare", CRATE)
        .target("remdl.field.input")
        .focus("remdl.props")
        .missing("This box is in the task column on the right. Optional boxes are under More options.");

    t.step("Choose the game",
           "These buttons choose which game the result is for. TF|2 and Apex Legends Season 3 store models in "
           "different formats, so a file built for one will not load in the other. The last choice builds both.")
        .open("remdl.prepare", CRATE)
        .target("remdl.targets")
        .action("Choose the Apex button for this lesson, then press Next.")
        .missing("The game buttons are in the task column on the right, under the task name.")
        .press("remdl.target.tf2")
        .wait(0.8f)
        .press("remdl.target.apex-s3");

    t.step("Choose the files",
           "For Apex you can choose which files to make. RMDL is the model. RRIG is the skeleton, the set of bones "
           "that moves it. RSEQ is an animation, a recorded movement. A crate that never moves only needs RMDL. Click "
           "a name to turn it on or off.")
        .open("remdl.prepare", APEX)
        .target("remdl.output.rmdl")
        .focus("remdl.targets")
        .action("Try a button, then press Next.")
        .missing("The file buttons are beside the game buttons in the task column. They appear when Apex is chosen.")
        .press("remdl.output.rrig")
        .wait(0.8f)
        .press("remdl.output.rrig");

    t.step("The extra VG file",
           "An Apex model consists of an RMDL file and a VG file. The VG holds the triangles. Always keep the 2 files "
           "together, because without its VG the model shows nothing.")
        .open("remdl.prepare", APEX)
        .target("remdl.output.rmdl")
        .focus("remdl.props")
        .missing("The file buttons are beside the game buttons in the task column. They appear when Apex is chosen.");

    t.step("Output folder",
           "Type a folder name, or leave \"Output\" blank to use remdl-output beside your recipe. ReMDL never replaces "
           "an old result. To build again, use a new folder name or move the old files first.")
        .open("remdl.prepare", APEX ";out=")
        .target("remdl.field.out")
        .focus("remdl.props")
        .action("Choose a folder, or let the tutorial fill the box.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .on_state("remdl.has_out")
        .request("remdl.prepare", "out=remdl/crate-build-1");

    t.step("Optional settings",
           "\"Jobs\" is the number of processor threads to use. The default suits most computers. \"Working folder\" "
           "is the folder that relative file paths start from, normally the folder of your input. You rarely need to "
           "change either.")
        .open("remdl.prepare", APEX ";more=1")
        .target("remdl.field.jobs")
        .focus("remdl.local.working")
        .missing("This box is in the task column on the right. Optional boxes are under More options.");

    t.step("See the real command",
           "Each task in ReMDL runs a command. \"Show command\" displays it and \"Copy command\" copies it, which is "
           "useful when you ask someone for help. If a required box is still empty, this area tells you what is "
           "missing.")
        .open("remdl.prepare", APEX)
        .target("remdl.show_command")
        .focus("remdl.command_box")
        .action("Click Show command.")
        .missing("Show command is in the task column on the right, under the run button.")
        .on_state("remdl.command_shown")
        .press("remdl.show_command");

    t.step("Compile",
           "Press \"Compile\", or Ctrl Enter. If you edited the recipe here, ReMDL saves it first, so the build always "
           "uses the text you see.")
        .open("remdl.prepare", APEX ";out?=remdl/crate-build-1")
        .target("remdl.run")
        .focus("remdl.props")
        .focus("remdl.summary")
        .focus("remdl.viewport")
        .action("Press Compile.")
        .missing("The run button is in the task column on the right, under the boxes. Scroll the column down if you do "
                 "not see it.")
        .on_state("remdl.run_finished");

    t.step("While it runs",
           "The button turns into \"Cancel\" and the summary bar counts the seconds. Press \"Cancel\" or Escape to "
           "stop early. A stopped build is incomplete, so do not use its files.")
        .open("remdl.prepare", "props=1;maximized=0")
        .target("remdl.summary")
        .focus("remdl.props")
        .missing("The summary bar is the line under the preview.");

    t.step("Read the result",
           "\"Compiled\" and a file name means success. \"failed with exit code\" means it stopped because of a "
           "problem. The coloured counts are warnings and errors. Click a count to read its messages.")
        .open("remdl.prepare", "props=1;maximized=0")
        .target("remdl.summary")
        .missing("The summary bar is the line under the preview.");

    t.step("The result in the log",
           "The log shows the same result beside its tabs. \"Succeeded\" means the last run worked. \"Failed\" means "
           "it stopped on an error, and the lines below say why.")
        .open("remdl.prepare", "props=1;maximized=0;log=1;dock=0")
        .target("remdl.log.result")
        .focus("remdl.log")
        .missing("The result is at the top of the log, beside the tabs. It appears after a task has run.");

    t.step("The preview shows the build",
           "After a successful compile, the preview shows the finished model instead of the source, so you see exactly "
           "what was built.")
        .open("remdl.prepare", "props=1;maximized=0")
        .target("remdl.viewport")
        .missing("The preview is the large area in the middle of ReMDL.");

    t.step("Find your files",
           "\"Last output\" lists each new file. \"Open output folder\" opens the folder in Windows Explorer. To use "
           "the model in a mod, pack it with RePackage.")
        .open("remdl.prepare", "props=1;maximized=0")
        .target("remdl.open_output")
        .focus("remdl.last_output")
        .missing("Open output folder is at the bottom of the task column on the right. It appears after a task has "
                 "made files.");

    t.step("If it fails",
           "Start with the first error, not the last, because later errors are often caused by it. A common one is "
           "\"Output already exists\". It means the folder holds an older build, so choose a new \"Output\" name. "
           "Another is a file name in the recipe that does not match a real file.")
        .open("remdl.prepare", "props=1;maximized=0;log=1;dock=0")
        .target("remdl.log")
        .focus("remdl.props")
        .missing("The log is under the preview. Click Show log to open it.");
}

// -------------------------------------------------------------------------------------------------- Read and edit a QC
RSR_TUTORIAL("remdl.qc", "remdl", "Read and edit a QC", "Understand each line of a recipe, then edit and save it.")
{
    t.examples("remdl").unsaved("remdl.unsaved");

    t.step("A recipe in plain text",
           "Each command starts with a $ word, and the rest of the line is what that command needs. Names go inside "
           "quotation marks. Text after // is a note for people, and ReMDL skips it.")
        .open("remdl.prepare", RECIPE)
        .target("remdl.qc.editor")
        .focus("remdl.qc")
        .missing("The text is in the QC source panel on the left. Press T to show it.");

    t.step("The name line",
           "$modelname sets the path and name of the finished model. The game finds the model by this path, so choose "
           "it with care and do not change it later.")
        .open("remdl.prepare", RECIPE)
        .target("remdl.qc.editor")
        .focus("remdl.qc")
        .missing("The text is in the QC source panel on the left. Press T to show it.");

    t.step("The shape line",
           "$body names a part of the model and points to the SMD that holds its shape. The path is relative to the "
           "folder of the QC. If you move the SMD, update this line too.")
        .open("remdl.prepare", RECIPE)
        .target("remdl.qc.editor")
        .focus("remdl.qc")
        .missing("The text is in the QC source panel on the left. Press T to show it.");

    t.step("A prop without moving parts",
           "$staticprop says that no part of the model bends or moves on its own. Use it for crates, walls and lamps. "
           "Leave it out for anything with moving bones.")
        .open("remdl.prepare", RECIPE)
        .target("remdl.qc.editor")
        .focus("remdl.qc")
        .missing("The text is in the QC source panel on the left. Press T to show it.");

    t.step("The collision line",
           "$collisionmodel points to a very simple SMD. The game uses it to decide what bumps into the model. "
           "Checking a few flat sides is much faster than checking every triangle.")
        .open("remdl.prepare", RECIPE)
        .target("remdl.qc.editor")
        .focus("remdl.qc")
        .missing("The text is in the QC source panel on the left. Press T to show it.");

    t.step("Change something",
           "Click in the text, add a note on a new line, such as // my first edit, then click outside the text. \"Do "
           "it for me\" adds it for you. The file on disk does not change yet.")
        .open("remdl.prepare", RECIPE)
        .target("remdl.qc.editor")
        .focus("remdl.qc")
        .action("Add a note on a new line, then click outside the text.")
        .missing("The text is in the QC source panel on the left. Press T to show it.")
        .on_state("remdl.qc_dirty")
        .request("remdl.prepare", "append_text=// my first edit");

    t.step("Unsaved edits",
           "A star on the tab and the words \"Unsaved edits\" mean that your change is not in the file yet.")
        .open("remdl.prepare", RECIPE)
        .target("remdl.qc.tab")
        .focus("remdl.qc")
        .missing("The tabs are at the top of the QC source panel on the left. Press T to show it.")
        .need("remdl.qc_unsaved", "This step needs a recipe with an unsaved change.");

    t.step("Save",
           "\"Save\" writes your text over the old file. \"Save As...\" writes a new file and leaves the old one "
           "unchanged, which is safer when you want to experiment. You are editing a practice copy, so both are fine "
           "here.")
        .open("remdl.prepare", RECIPE)
        .target("remdl.qc.save")
        .focus("remdl.qc")
        .action("Click Save.")
        .missing("The button is at the top of the QC source panel on the left. Press T to show it.")
        .need("remdl.qc_unsaved", "This step needs a recipe with an unsaved change.")
        .on_state("remdl.qc_clean");

    t.step("Discard all edits",
           "\"Reload\" reads the file from disk again. If you have unsaved edits, it first asks \"Discard QC edits?\", "
           "because they would be lost.")
        .open("remdl.prepare", RECIPE)
        .target("remdl.qc.reload")
        .focus("remdl.qc")
        .missing("The button is at the top of the QC source panel on the left. Press T to show it.");

    t.step("Confirm the reload",
           "\"Reload from disk\" discards your unsaved edits and reads the saved file again. Use it when an edit went "
           "wrong. To keep your edits, click outside the question instead. Only the practice copy is affected here.")
        .open("remdl.prepare", RECIPE)
        .target("remdl.qc.reload")
        .focus("remdl.qc")
        .focus("remdl.qc.reload_disk")
        .action("Click Reload, then Reload from disk.")
        .missing("The button is at the top of the QC source panel on the left. Press T to show it.")
        .need("remdl.qc_unsaved", "This step needs a recipe with an unsaved change.")
        .on_state("remdl.qc_clean");

    t.step("If another program changed it",
           "ReMDL checks the file before it saves. If another program changed it, you see \"QC changed on disk.\" Use "
           "\"Reload\" to load that version, or \"Save As...\" to keep yours.")
        .open("remdl.prepare", RECIPE)
        .target("remdl.qc")
        .missing("The QC source panel is on the left. Press T to show it.");

    t.step("Several recipes",
           "A model can use more than 1 recipe file, and each gets its own tab here. A QCI file is a small recipe "
           "piece that a QC can include. \"Authored QC\" marks a recipe that a ReMDL task made since RUT was opened. "
           "Every other file shows \"Imported QC\".")
        .open("remdl.prepare", RECIPE)
        .target("remdl.qc.tab")
        .focus("remdl.qc")
        .missing("The tabs are at the top of the QC source panel on the left. Press T to show it.");

    t.step("When no recipe is open",
           "This task now uses a mesh, which is not a recipe, so the panel is empty. \"Open QC file\" lets you choose "
           "a recipe. ReMDL then switches to \"Compile model\" and shows the text here.")
        .open("remdl.prepare", MESH ";qc=1")
        .target("kit.button.Open QC file")
        .focus("remdl.qc")
        .focus("remdl.props")
        .action("Click Open QC file and choose the file below.")
        .missing("The button is in the QC source panel on the left. It only appears while no recipe is open.")
        .path("remdl/crate.qc")
        .on_state("remdl.task_is.compile")
        .request("remdl.prepare", CRATE ";qc=1");

    t.step("Close the panel",
           "Press T, or click \"QC source\" under the run button again, to hide the panel. Your edits are kept. If you "
           "close RUT with unsaved edits, it asks you to save them.")
        .open("remdl.prepare", RECIPE)
        .target("remdl.qc_link")
        .focus("remdl.qc")
        .action("Press T, or click QC source.")
        .missing("QC source is in the task column on the right, under the run button.")
        .on_state("remdl.qc_closed")
        .press("remdl.qc_link");
}

// -------------------------------------------------------------------------------------------------- Look at your model
RSR_TUTORIAL("remdl.preview", "remdl", "Look at your model", "Turn, measure and check a model in the preview.")
{
    t.examples("remdl").unsaved("remdl.unsaved");

    t.step("Turn the model",
           "\"Orbit\" moves the camera around the model. Hold the mouse button on the preview and drag. Use the wheel "
           "to move closer or further away.")
        .open("remdl.prepare", FULL)
        .target("remdl.tool.orbit")
        .focus("remdl.ribbon")
        .focus("remdl.viewport")
        .action("Click the Orbit button, then drag in the preview.")
        .missing("The 4 buttons are at the left edge of the preview.")
        .need("remdl.has_model", "This step needs a model in the preview.")
        .on_click()
        .press("remdl.tool.orbit");

    t.step("Fly through it",
           "\"Fly\" lets you move around as in a game. Drag to look, use W A S D to move, Q and E to go down and up, "
           "and the wheel to change speed. It is useful for large models.")
        .open("remdl.prepare", FULL ";orbit=1")
        .target("remdl.tool.fly")
        .focus("remdl.ribbon")
        .focus("remdl.viewport")
        .action("Click the Fly button.")
        .missing("The 4 buttons are at the left edge of the preview.")
        .need("remdl.has_model", "This step needs a model in the preview.")
        .on_state("remdl.flying")
        .press("remdl.tool.fly");

    t.step("Find the model again",
           "If you lose sight of the model, press \"Frame model\" or the Home key. The camera moves so that the whole "
           "model fits.")
        .open("remdl.prepare", FULL ";orbit=1")
        .target("remdl.tool.frame")
        .focus("remdl.ribbon")
        .focus("remdl.viewport")
        .action("Click the Frame model button.")
        .missing("The 4 buttons are at the left edge of the preview.")
        .need("remdl.has_model", "This step needs a model in the preview.")
        .on_click()
        .press("remdl.tool.frame");

    t.step("Triangles and size",
           "This readout shows the number of triangles, called tris, and the number of bones. X, Y and Z give the size "
           "of the model in each direction. More triangles can show smoother shapes, but they take the game longer to "
           "draw.")
        .open("remdl.prepare", FULL)
        .target("remdl.readout")
        .focus("remdl.viewport")
        .missing("The readout is at the top right of the preview. It appears when a model is loaded.")
        .need("remdl.has_model", "This step needs a model in the preview.");

    t.step("The grid",
           "The grid is a floor for reference. If your model floats above it or sinks through it, its origin may be in "
           "the wrong place. Click to turn the grid on or off.")
        .open("remdl.prepare", FULL)
        .target("remdl.tool.grid")
        .focus("remdl.pvhead")
        .focus("remdl.viewport")
        .action("Click the Grid button.")
        .missing("The button is at the top right of the preview.")
        .need("remdl.has_model", "This step needs a model in the preview.")
        .on_click()
        .press("remdl.tool.grid");

    t.step("The axes",
           "The axes are 3 coloured lines for the X, Y and Z directions. Use them to check that the model faces the "
           "right way.")
        .open("remdl.prepare", FULL ";axes=0")
        .target("remdl.tool.axes")
        .focus("remdl.pvhead")
        .focus("remdl.viewport")
        .action("Click the Axes button.")
        .missing("The button is at the top right of the preview.")
        .need("remdl.has_model", "This step needs a model in the preview.")
        .on_click()
        .press("remdl.tool.axes");

    t.step("How it is drawn",
           "\"Solid\" shows the plain shape. \"Wire\" shows the edges of all triangles, so you can spot holes and "
           "crowded areas. \"Textured\" shows the model with its materials and textures.")
        .open("remdl.prepare", FULL ";shading=1")
        .target("remdl.shading.Wire")
        .focus("remdl.pvhead")
        .focus("remdl.viewport")
        .action("Click the Wire button.")
        .missing("The button is at the top right of the preview.")
        .need("remdl.has_model", "This step needs a model in the preview.")
        .on_click()
        .press("remdl.shading.Wire");

    t.step("When textures stay plain",
           "\"Textured\" needs the materials of the model. A material tells the game which textures to use and how to "
           "draw them. ReMDL takes them from game packages that are loaded in ReSearch. The practice crate has none, "
           "so it stays plain. Its folder also holds crate.png, the kind of picture a material would use.")
        .open("remdl.prepare", FULL ";shading=1")
        .target("remdl.shading.Textured")
        .focus("remdl.pvhead")
        .focus("remdl.viewport")
        .missing("The button is at the top right of the preview.")
        .need("remdl.has_model", "This step needs a model in the preview.")
        .path("remdl/crate.png");

    t.step("Detail levels",
           "LOD means level of detail. A model can hold simpler versions of itself that the game shows from far away "
           "to save drawing time. \"LOD 0\" is the full model. Choose another LOD to see the simpler crate.")
        .open("remdl.prepare", FULL)
        .target("remdl.lod")
        .focus("remdl.pvhead")
        .focus("remdl.viewport")
        .action("Open the list and choose LOD 1.")
        .missing("The LOD list is at the top of the preview, in the middle.")
        .need("remdl.has_model", "This step needs a model in the preview.")
        .on_state("remdl.lod_other")
        .press("remdl.lod")
        .wait(0.4f)
        .press("remdl.lod.1");

    t.step("LOD in the recipe",
           "$lod sets the distance, and replacemodel swaps an SMD for a simpler one. The distances must increase from "
           "one $lod to the next.")
        .open("remdl.prepare", FULL ";qc=1")
        .target("remdl.qc.editor")
        .focus("remdl.qc")
        .missing("The text is in the QC source panel on the left. Press T to show it.");

    t.step("Skins",
           "A skin is an alternative set of materials for the same shape, such as a red and a blue crate. This list "
           "switches between them, and \"Skin default\" is the first set. The practice skins have no textures, so only "
           "the name changes here.")
        .open("remdl.prepare", FULL)
        .target("remdl.skin")
        .focus("remdl.pvhead")
        .focus("remdl.viewport")
        .action("Open the list and choose Blue.")
        .missing("The skin list is at the top of the preview, beside the LOD list.")
        .need("remdl.has_model", "This step needs a model in the preview.")
        .on_state("remdl.skin_other")
        .press("remdl.skin")
        .wait(0.4f)
        .press("remdl.skin.1");

    t.step("Check collision",
           "This button loads a PHY or BVH file and draws it over the model. PHY and BVH are 2 ways to store "
           "collision. Use it to check that the collision shape fits your model.")
        .open("remdl.prepare", FULL)
        .target("remdl.tool.collision")
        .focus("remdl.pvhead")
        .focus("remdl.viewport")
        .missing("The button is at the top right of the preview.")
        .need("remdl.has_model", "This step needs a model in the preview.");

    t.step("The preview menus",
           "\"Model\" holds the camera and display choices. \"Preview\" has \"Reload preview\", which reads the file "
           "again after you change it in another program. \"View\" shows and hides the side areas.")
        .open("remdl.prepare", FULL)
        .target("kit.header_menu.Model")
        .focus("remdl.pvhead")
        .focus("kit.header_menu.Preview")
        .action("Click Model.")
        .missing("The menu is at the top left of the preview.")
        .on_click()
        .press("kit.header_menu.Model");

    t.step("Camera choices in the menu",
           "\"Orbit camera\" and \"Fly camera\" do the same as the buttons on the left. A mark shows which one is on, "
           "and its key is written beside it. Use the menu if you forget what a button does.")
        .open("remdl.prepare", FULL ";orbit=1")
        .target("kit.header_menu.Model")
        .focus("remdl.pvhead")
        .focus("remdl.model.fly")
        .focus("remdl.viewport")
        .action("Click Model, then Fly camera.")
        .missing("The menu is at the top left of the preview.")
        .need("remdl.has_model", "This step needs a model in the preview.")
        .on_state("remdl.flying")
        .press("kit.header_menu.Model")
        .wait(0.6f)
        .press("remdl.model.fly");
}

// --------------------------------------------------------------------------------------------------------------- Bones
RSR_TUTORIAL("remdl.bones", "remdl", "Bones", "See the skeleton inside a model and read the details of a bone.")
{
    t.examples("remdl").unsaved("remdl.unsaved");

    t.step("What bones are",
           "A bone is an invisible joint inside a model. Each point of the shape follows 1 or more bones, so when a "
           "bone turns, its part of the shape turns with it. The whole set of bones is called a skeleton or rig.")
        .open("remdl.prepare", ARM)
        .target("remdl.viewport")
        .missing("The preview is the large area in the middle of ReMDL.");

    t.step("Show the bones",
           "This button draws the bones over the model. The practice arm has 3 bones, joined in a chain.")
        .open("remdl.prepare", ARM ";bones=0")
        .target("remdl.tool.bones")
        .focus("remdl.pvhead")
        .focus("remdl.viewport")
        .action("Click the Bones button.")
        .missing("The button is at the top right of the preview.")
        .need("remdl.has_model", "This step needs a model in the preview.")
        .on_state("remdl.bones_shown")
        .press("remdl.tool.bones");

    t.step("Pick a bone",
           "Turn on \"Bone inspect\", or press B. Then click the middle joint in the preview. A joint is the point "
           "where a bone begins.")
        .open("remdl.prepare", ARM ";bones=1;inspect=0;bone=0")
        .target("remdl.tool.inspect")
        .focus("remdl.ribbon")
        .focus("remdl.viewport")
        .focus("remdl.bonerow")
        .action("Click Bone inspect, then click the middle joint.")
        .missing("The 4 buttons are at the left edge of the preview.")
        .need("remdl.has_model", "This step needs a model in the preview.")
        .on_state("remdl.bone_chosen")
        .press("remdl.tool.inspect")
        .wait(0.6f)
        .request("remdl.prepare", "bone=1");

    t.step("Read a bone",
           "This row shows the chosen bone. \"Parent\" is the bone it is joined to. When the parent moves, this bone "
           "moves with it. \"Position\" and \"Rotation\" say where the bone is and how it is turned.")
        .open("remdl.prepare", ARM ";bones=1;inspect=1")
        .target("remdl.bonerow")
        .focus("remdl.viewport")
        .missing("The bone row is under the preview options while bone inspect is on.")
        .need("remdl.has_model", "This step needs a model in the preview.");

    t.step("The bone number",
           "\"Index\" shows the number of the bone and how many bones there are. Counting starts at 0, so the first "
           "bone of 3 shows \"0 of 3\". This helps when you only know a bone by its number.")
        .open("remdl.prepare", ARM ";bones=1;inspect=1")
        .target("remdl.bonerow")
        .focus("remdl.viewport")
        .missing("The bone row is under the preview options while bone inspect is on.")
        .need("remdl.has_model", "This step needs a model in the preview.");

    t.step("Choose from the list",
           "You can also choose a bone by name. This is easier when many joints are close together, for example in a "
           "hand.")
        .open("remdl.prepare", ARM ";bones=1;inspect=1")
        .target("remdl.bone")
        .focus("remdl.bonerow")
        .focus("remdl.viewport")
        .action("Open the list and choose tip.")
        .missing("The bone list is under the preview options while bone inspect is on.")
        .need("remdl.has_model", "This step needs a model in the preview.")
        .on_click("remdl.bone.tip")
        .press("remdl.bone")
        .wait(0.4f)
        .press("remdl.bone.tip");

    t.step("Bones from the menu",
           "\"Show bones\" in the \"Model\" menu does the same as the Bones button. It only changes the view, not the "
           "model you build.")
        .open("remdl.prepare", ARM ";bones=0;inspect=0")
        .target("kit.header_menu.Model")
        .focus("remdl.pvhead")
        .focus("remdl.model.show_bones")
        .focus("remdl.viewport")
        .action("Click Model, then Show bones.")
        .missing("The menu is at the top left of the preview.")
        .need("remdl.has_model", "This step needs a model in the preview.")
        .on_state("remdl.bones_shown")
        .press("kit.header_menu.Model")
        .wait(0.6f)
        .press("remdl.model.show_bones");

    t.step("Names and directions",
           "In the \"Model\" menu, \"All bone names\" writes each name in the preview and \"All bone axes\" shows how "
           "each bone is turned. Bone names must match between files that belong together, so check them here.")
        .open("remdl.prepare", ARM ";bones=1")
        .target("kit.header_menu.Model")
        .focus("remdl.pvhead")
        .focus("remdl.viewport")
        .action("Click Model, then All bone names.")
        .missing("The menu is at the top left of the preview.")
        .need("remdl.has_model", "This step needs a model in the preview.")
        .on_click("remdl.model.bone_names")
        .press("kit.header_menu.Model")
        .wait(0.6f)
        .press("remdl.model.bone_names");
}

// ---------------------------------------------------------------------------------------------------------- Animations
RSR_TUTORIAL("remdl.animations", "remdl", "Animations", "Play animations, build them and turn them back into source "
                                                        "files.")
{
    t.examples("remdl").examples("remdl-built").unsaved("remdl.unsaved");

    t.step("Movement in a file",
           "An animation SMD holds a series of poses, called frames. Each frame says where every bone is. Played "
           "quickly one after another, the frames look like movement.")
        .open("remdl.prepare", MOVE)
        .target("remdl.viewport")
        .missing("The preview is the large area in the middle of ReMDL.");

    t.step("The sequence line",
           "$sequence names an animation and points to its SMD. fps is the number of frames per second. loop makes it "
           "start again when it ends.")
        .open("remdl.prepare", MOVE ";qc=1")
        .target("remdl.qc.editor")
        .focus("remdl.qc")
        .missing("The text is in the QC source panel on the left. Press T to show it.");

    t.step("Choose an animation to watch",
           "\"Sequence\" lists the animations in the model. Choose idle. \"Bind pose\" is the resting pose, with no "
           "movement.")
        .open("remdl.prepare", MOVE)
        .target("kit.header_menu.Sequence")
        .focus("remdl.pvhead")
        .focus("remdl.viewport")
        .action("Click Sequence, then idle.")
        .missing("The menu is at the top left of the preview.")
        .need("remdl.has_model", "This step needs a model in the preview.")
        .on_state("remdl.sequence_on")
        .press("kit.header_menu.Sequence")
        .wait(0.6f)
        .press("remdl.sequence.0");

    t.step("Play and pause",
           "This button starts and stops the movement.")
        .open("remdl.prepare", MOVE)
        .target("remdl.seq.play")
        .focus("remdl.seqrow")
        .focus("remdl.viewport")
        .action("Click the Play or Pause button.")
        .missing("The animation controls are in the second row at the top of the preview.")
        .need("remdl.sequence_on", "This step needs an animation in the preview.")
        .on_click()
        .press("remdl.seq.play");

    t.step("Step through it",
           "Drag \"Frame\" to go to any moment. Playback pauses for you. Use this to find the exact frame where "
           "something looks wrong.")
        .open("remdl.prepare", MOVE)
        .target("remdl.seq.frame")
        .focus("remdl.seqrow")
        .focus("remdl.viewport")
        .action("Drag Frame to another moment.")
        .missing("The animation controls are in the second row at the top of the preview.")
        .need("remdl.sequence_on", "This step needs an animation in the preview.")
        .on_edit()
        .set_int("remdl.seq.frame", 12);

    t.step("Speed",
           "\"Speed\" makes playback slower or faster, from 0.1 to 5 times. It does not change the file.")
        .open("remdl.prepare", MOVE ";play=1")
        .target("remdl.seq.speed")
        .focus("remdl.seqrow")
        .focus("remdl.viewport")
        .action("Drag Speed to another value.")
        .missing("The animation controls are in the second row at the top of the preview.")
        .need("remdl.sequence_on", "This step needs an animation in the preview.")
        .on_edit()
        .set_float("remdl.seq.speed", 0.5f);

    t.step("Root motion",
           "Some animations move the whole model through the world, such as a step forward. This is \"Root motion\". "
           "Turn it off to keep the model in place.")
        .open("remdl.prepare", MOVE ";play=1")
        .target("remdl.seq.motion")
        .focus("remdl.seqrow")
        .focus("remdl.viewport")
        .action("Click Root motion.")
        .missing("The animation controls are in the second row at the top of the preview.")
        .need("remdl.sequence_on", "This step needs an animation in the preview.")
        .on_edit()
        .set_bool("remdl.seq.motion", true);

    t.step("Try a loose animation",
           "\"Open animation...\" in the \"Sequence\" menu plays an animation from another file on this model. It "
           "takes RSEQ, SMD, DMX or QC. The bone names must match those in the model.")
        .open("remdl.prepare", MOVE)
        .target("kit.header_menu.Sequence")
        .focus("remdl.pvhead")
        .missing("The menu is at the top left of the preview.");

    t.step("Build only the animations",
           "\"Compile animations (RSEQ + RRIG)\" makes Apex animation files from your QC without building the model "
           "again. RSEQ is the movement and RRIG is the skeleton it belongs to. This saves time when the shape has not "
           "changed.")
        .open("remdl.prepare", "task=compile;input=remdl/arm.qc;" PANELS)
        .target("remdl.card.compile-animation")
        .focus("remdl.props")
        .action("Click Compile animations (RSEQ + RRIG).")
        .missing("The task cards are at the top of the task column on the right.")
        .on_state("remdl.task_is.compile-animation")
        .press("remdl.card.compile-animation");

    t.step("Fill in and run",
           "\"QC file\" is your recipe and \"Output\" is a new folder. Press the button to build. The RRIG and RSEQ "
           "files then appear in the output list.")
        .open("remdl.prepare", MOVE ";out?=remdl/arm-anim-1")
        .target("remdl.run")
        .focus("remdl.props")
        .focus("remdl.summary")
        .action("Press the run button.")
        .missing("The run button is in the task column on the right, under the boxes. Scroll the column down if you do "
                 "not see it.")
        .on_state("remdl.run_finished");

    t.step("Build only the skeleton",
           "\"Compile rig (RRIG)\" makes only the skeleton file. Use it when several models share a skeleton.")
        .open("remdl.prepare", MOVE)
        .target("remdl.card.compile-rig")
        .focus("remdl.props")
        .action("Click Compile rig (RRIG).")
        .missing("The task cards are at the top of the task column on the right.")
        .on_state("remdl.task_is.compile-rig")
        .press("remdl.card.compile-rig");

    t.step("Get an animation back",
           "\"Extract animations\" turns an RSEQ back into source files you can edit. It also needs the matching RRIG "
           "in \"Rig\", because an RSEQ alone does not describe the bones.")
        .open("remdl.prepare", "task=decompile-animation;input=;field.rig=;" PANELS)
        .target("remdl.field.input")
        .focus("remdl.field.rig")
        .action("Choose an RSEQ file, then its RRIG file.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .path("remdl-built/arm.rseq")
        .on_state("remdl.has_rig")
        .request("remdl.prepare", "input=remdl-built/arm.rseq;path.rig=remdl-built/arm.rrig");

    t.step("Run the extraction",
           "Press the button to write the source files to the output folder. The RSEQ and RRIG are not changed.")
        .open("remdl.prepare", "task=decompile-animation;" "input=remdl-built/arm.rseq;"
              "path.rig=remdl-built/arm.rrig;" PANELS ";out?=remdl/arm-sources-1")
        .target("remdl.run")
        .focus("remdl.props")
        .focus("remdl.summary")
        .action("Press the run button.")
        .missing("The run button is in the task column on the right, under the boxes. Scroll the column down if you do "
                 "not see it.")
        .on_state("remdl.run_finished");
}

// ------------------------------------------------------------------------------------------------ Add parts to a model
RSR_TUTORIAL("remdl.parts", "remdl", "Add parts to a model",
             "Add extra files to a build without changing the main recipe.")
{
    t.examples("remdl").unsaved("remdl.unsaved");

    t.step("Add without editing",
           "\"Appended sources\" adds more files to a build without changing your main QC. Use it to try an extra "
           "part, or to join pieces that other tasks made.")
        .open("remdl.prepare", PARTS)
        .target("remdl.sources")
        .focus("remdl.props")
        .missing("Appended sources is at the end of More options in the task column on the right.");

    t.step("Add a file",
           "\"Add sources...\" takes QC, QCI, SMD, DMX, MDL, RMDL and RRIG files. \"Do it for me\" adds the practice "
           "piece.")
        .open("remdl.prepare", PARTS ";append=")
        .target("remdl.sources.add")
        .focus("remdl.sources")
        .action("Click Add sources... and choose the file below.")
        .missing("Appended sources is at the end of More options in the task column on the right.")
        .path("remdl/extra.qci")
        .on_state("remdl.has_sources")
        .request("remdl.prepare", "append=remdl/extra.qci");

    t.step("Files that do not fit",
           "A picture is not a model source, so ReMDL refused it and lists the file types it takes. \"Dismiss source "
           "error\" only clears that message. Your list is unchanged.")
        .open("remdl.prepare", PARTS ";append=;append=remdl/crate.png")
        .target("remdl.sources.dismiss")
        .focus("remdl.sources")
        .action("Click Dismiss source error.")
        .missing("The message is under Appended sources, in the task column on the right. It only appears after a file "
                 "was refused.")
        .on_click()
        .press("remdl.sources.dismiss");

    t.step("The list",
           "Each added file has a row. \"Edit QC\" opens a recipe piece in the QC panel. \"Remove\" takes the file off "
           "the list but does not delete it.")
        .open("remdl.prepare", PARTS ";append=remdl/extra.qci")
        .target("remdl.sources")
        .focus("remdl.props")
        .missing("Appended sources is at the end of More options in the task column on the right.");

    t.step("Bones must agree",
           "If 2 files use the same bone name, that bone must have the same parent and position in both. If not, ReMDL "
           "stops and names the bone. Fix it in your 3D program.")
        .open("remdl.prepare", PARTS ";append=remdl/extra.qci")
        .target("remdl.sources")
        .focus("remdl.props")
        .missing("Appended sources is at the end of More options in the task column on the right.");

    t.step("Collision from another file",
           "If a collision file is joined to the build, its name appears after \"Collision source\". \"Detach "
           "collision\" removes it from the build but does not delete the file.")
        .open("remdl.prepare", PARTS ";append=remdl/extra.qci;path.collision-file=remdl/crate_hull.smd")
        .target("remdl.sources.detach")
        .focus("remdl.sources")
        .action("Click Detach collision.")
        .missing("The button is under Appended sources in the task column on the right. It only appears while a "
                 "collision file is joined.")
        .on_click()
        .press("remdl.sources.detach");

    t.step("Results you can reuse",
           "After other tasks run, \"Generated assets\" lists their results, each with a button that suits it. "
           "\"Append fragment\" adds a recipe piece, \"Append source\" adds a mesh, and \"Append as collision\" uses a "
           "shape for collision.")
        .open("remdl.prepare", CRATE ";made=fragment:remdl/extra.qci")
        .target("remdl.generated")
        .focus("remdl.props")
        .missing("Generated assets is at the bottom of the task column on the right. It appears after a task has made "
                 "a file.");

    t.step("Compile it all together",
           "\"Compile\" now builds the main QC and every added file as 1 model. \"Clear sources\" empties the list "
           "when you are done.")
        .open("remdl.prepare", CRATE ";" "field.collision-file=;" "append=remdl/extra.qci;"
              "field.target=apex-s3;" "outputs=rmdl;"
              "out=remdl/crate-build-2")
        .target("remdl.run")
        .focus("remdl.props")
        .focus("remdl.summary")
        .action("Press Compile.")
        .missing("The run button is in the task column on the right, under the boxes. Scroll the column down if you do "
                 "not see it.")
        .on_state("remdl.run_finished");
}

// ------------------------------------------------------------------------------------------------------- Recipe pieces
RSR_TUTORIAL("remdl.pieces", "remdl", "Recipe pieces", "Let ReMDL write the longer recipe commands for you.")
{
    t.examples("remdl").unsaved("remdl.unsaved");

    t.step("Let ReMDL write the difficult lines",
           "Some recipe commands are long and easy to mistype. These 5 tasks write them for you. Each makes a QCI "
           "file, a small recipe piece you can add to a model with \"Append fragment\".")
        .open("remdl.prepare", "task=sequence-create;input=;" PANELS)
        .target("remdl.card.sequence-create")
        .focus("remdl.card.weightlist-create")
        .focus("remdl.card.bodygroup-create")
        .focus("remdl.card.texturegroup-create")
        .focus("remdl.card.materials-create")
        .missing("The task cards are at the top of the task column on the right.");

    t.step("Create sequence",
           "This writes a $sequence for 1 animation file. Choose the SMD that holds the movement. \"Name\" is what the "
           "game calls the animation. If you leave it blank, the file name is used.")
        .open("remdl.prepare", "task=sequence-create;input=;field.name=;" PANELS)
        .target("remdl.field.input")
        .focus("remdl.field.name")
        .action("Choose the file below.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .path("remdl/arm_idle.smd")
        .on_state("remdl.has_input")
        .request("remdl.prepare", "input=remdl/arm_idle.smd;field.name=idle");

    t.step("Timing and looping",
           "\"Fps\" is the speed in frames per second. \"Loop\" repeats the animation endlessly. \"Fadein\" and "
           "\"Fadeout\" set how many seconds it takes to blend with the animation before and after, so the change is "
           "not abrupt.")
        .open("remdl.prepare", "task=sequence-create;input=remdl/arm_idle.smd;field.name=idle;" PANELS
              ";more=1;field.fps=;field.loop=")
        .target("remdl.field.fps")
        .focus("remdl.field.loop")
        .focus("remdl.field.fadein")
        .focus("remdl.field.fadeout")
        .action("Type 24 in Fps, then press Enter.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .on_state("remdl.has_fps")
        .request("remdl.prepare", "type.fps=24;field.loop=true");

    t.step("What triggers it",
           "\"Activity\" links the animation to an action the game asks for, such as idle or reload. \"Activity "
           "Weight\" sets how often this animation is picked when several share the action. It only works with "
           "\"Activity\".")
        .open("remdl.prepare", "task=sequence-create;input=remdl/arm_idle.smd;field.name=idle;" PANELS ";more=1")
        .target("remdl.field.activity")
        .focus("remdl.field.activity-weight")
        .missing("This box is in the task column on the right. Optional boxes are under More options.");

    t.step("The advanced boxes",
           "\"Delta\" and \"Subtract\" are for movement added on top of another animation. \"Frames Start\" and "
           "\"Frames End\" use only part of the file. \"Reverse\" plays it backwards. \"Events\", \"Blend\", "
           "\"Layers\" and \"Pose Parameters\" take files with extra data. Leave them blank unless you know you need "
           "them.")
        .open("remdl.prepare", "task=sequence-create;input=remdl/arm_idle.smd;field.name=idle;" PANELS ";more=1")
        .target("remdl.field.delta")
        .focus("remdl.field.subtract")
        .focus("remdl.field.frames-start")
        .focus("remdl.field.frames-end")
        .focus("remdl.field.reverse")
        .focus("remdl.field.events")
        .focus("remdl.field.blend")
        .focus("remdl.field.layers")
        .focus("remdl.field.pose-parameters")
        .missing("This box is in the task column on the right. Optional boxes are under More options.");

    t.step("Create weight list",
           "A weight list says how strongly each bone follows an animation. 1 is fully, 0 is not at all. With it, an "
           "arm can wave while the legs keep walking.")
        .open("remdl.prepare", "task=weightlist-create;input=remdl/arm.qc;field.name=;" PANELS)
        .target("remdl.field.name")
        .focus("remdl.field.input")
        .focus("remdl.props")
        .action("Type a name, then press Enter.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .on_state("remdl.has_name")
        .request("remdl.prepare", "type.name=upper_body");

    t.step("Bone and weight pairs",
           "Type a bone name, then a number, and repeat. For example, base 0 mid 1 tip 1 keeps the base still.")
        .open("remdl.prepare", "task=weightlist-create;input=remdl/arm.qc;field.name=upper_body;tail=;" PANELS
              ";more=1")
        .target("remdl.local.tail")
        .focus("remdl.props")
        .action("Type bone names and weights, then press Enter.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .on_state("remdl.has_tail")
        .request("remdl.prepare", "type.tail=base 0 mid 1 tip 1");

    t.step("Create bodygroup",
           "A bodygroup is a part of the model with several choices, such as a crate with or without a lid. \"Input "
           "file\" is the first choice.")
        .open("remdl.prepare", "task=bodygroup-create;input=remdl/crate_lid.smd;field.name=;" PANELS)
        .target("remdl.field.name")
        .focus("remdl.field.input")
        .focus("remdl.props")
        .action("Type a name, then press Enter.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .on_state("remdl.has_name")
        .request("remdl.prepare", "type.name=lid");

    t.step("The other choices",
           "\"Alternatives or blank\" takes more mesh files. The word blank means that nothing is shown. Here it gives "
           "you a crate without a lid.")
        .open("remdl.prepare", "task=bodygroup-create;input=remdl/crate_lid.smd;field.name=lid;tail=;" PANELS)
        .target("remdl.local.tail")
        .focus("remdl.props")
        .action("Type blank, then press Enter.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .on_state("remdl.has_tail")
        .request("remdl.prepare", "type.tail=blank");

    t.step("Create texture group",
           "This creates skins. It reads a JSON file, a text file with a strict layout. Each row inside families is 1 "
           "skin, and every row needs the same number of materials.")
        .open("remdl.prepare", "task=texturegroup-create;input=remdl/skins.json;field.name=;" PANELS)
        .target("remdl.field.name")
        .focus("remdl.field.input")
        .focus("remdl.props")
        .action("Type a name, then press Enter.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .path("remdl/skins.json")
        .on_state("remdl.has_name")
        .request("remdl.prepare", "type.name=skins");

    t.step("Create materials",
           "This also reads a JSON file. It lists the folders and names of the materials the model uses. For Apex it "
           "can also hold the GUID, the long number that Apex uses to find a material.")
        .open("remdl.prepare", "task=materials-create;input=remdl/materials.json;field.name=;" PANELS)
        .target("remdl.field.name")
        .focus("remdl.field.input")
        .focus("remdl.props")
        .action("Type a name, then press Enter.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .path("remdl/materials.json")
        .on_state("remdl.has_name")
        .request("remdl.prepare", "type.name=materials");

    t.step("Make a piece",
           "Press the button to write the QCI file to the output folder. Your source files are not changed.")
        .open("remdl.prepare", "task=materials-create;" "input=remdl/materials.json;" "field.name=materials;"
              "out?=remdl/pieces;" PANELS)
        .target("remdl.run")
        .focus("remdl.props")
        .focus("remdl.summary")
        .action("Press the run button.")
        .missing("The run button is in the task column on the right, under the boxes. Scroll the column down if you do "
                 "not see it.")
        .on_state("remdl.run_finished");

    t.step("Put it in your model",
           "Click \"Append fragment\" to add the piece to \"Compile model\". To include it permanently, write $include "
           "and the file name in your QC instead.")
        .open("remdl.prepare", "props=1;maximized=0;made=fragment:remdl/extra.qci")
        .target("remdl.generated.append")
        .focus("remdl.generated")
        .action("Click Append fragment.")
        .missing("Generated assets is at the bottom of the task column on the right. It appears after a task has made "
                 "a file.")
        .on_click()
        .press("remdl.generated.append");
}

// ---------------------------------------------------------------------------------------------- Collision and ragdolls
RSR_TUTORIAL("remdl.collision", "remdl", "Collision and ragdolls", "Make simple collision shapes and models that fall "
                                                                   "loosely.")
{
    t.examples("remdl").unsaved("remdl.unsaved");

    t.step("Why a model needs a second shape",
           "A game checks for collisions many times each second. Doing that with every triangle of a detailed model is "
           "slow, so a model also carries a simple shape that is never drawn.")
        .open("remdl.prepare", "task=collision-simplify;input=;" PANELS)
        .target("remdl.card.collision-simplify")
        .focus("remdl.props")
        .missing("The task cards are at the top of the task column on the right.");

    t.step("Simplify collision mesh",
           "This task wraps a simple shape around your model. Choose the detailed mesh in \"Render model or mesh\". "
           "The render mesh is the part you can see.")
        .open("remdl.prepare", "task=collision-simplify;input=;" PANELS)
        .target("remdl.field.input")
        .focus("remdl.props")
        .action("Choose the file below.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .path("remdl/crate.smd")
        .on_state("remdl.has_input")
        .request("remdl.prepare", "input=remdl/crate.smd");

    t.step("Choose the shape",
           "\"box\" has 6 sides and is the simplest. \"kdop18\" has up to 18 flat sides and \"kdop26\" up to 26, so "
           "they fit round shapes better. \"Padding\" makes the shape a little larger than the model.")
        .open("remdl.prepare", "task=collision-simplify;input=remdl/crate.smd;field.shape=;" PANELS ";more=1")
        .target("remdl.field.shape")
        .focus("remdl.field.padding")
        .action("Type box, then press Enter.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .on_state("remdl.has_shape")
        .request("remdl.prepare", "type.shape=box");

    t.step("Make the shape",
           "Press the button. The result is a new SMD file. In \"Generated assets\", \"Append as collision\" sends it "
           "to \"Compile model\".")
        .open("remdl.prepare", "task=collision-simplify;input=remdl/crate.smd;out?=remdl/collision;" PANELS)
        .target("remdl.run")
        .focus("remdl.props")
        .focus("remdl.summary")
        .action("Press the run button.")
        .missing("The run button is in the task column on the right, under the boxes. Scroll the column down if you do "
                 "not see it.")
        .on_state("remdl.run_finished");

    t.step("Do it while compiling",
           "\"Compile model\" can make the shape itself. \"Collision Proxy\" picks the kind of shape and \"Collision "
           "Padding\" its extra size. \"Collision File\" uses your own SMD instead. Choose the proxy or the file, not "
           "both. This is for a $staticprop with 1 bone and no collision of its own.")
        .open("remdl.prepare", "task=compile;" "input=remdl/crate_plain.qc;" "field.collision-proxy=;"
              "field.collision-file=;" PANELS ";more=1")
        .target("remdl.field.collision-proxy")
        .focus("remdl.field.collision-padding")
        .focus("remdl.field.collision-file")
        .action("Type box, then press Enter.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .on_state("remdl.has_proxy")
        .request("remdl.prepare", "type.collision-proxy=box");

    t.step("Bvh for Apex",
           "A BVH sorts triangles into a tree, so that Apex can find exact hits quickly, such as those of bullets. In "
           "\"Bvh\", render builds it from the visible mesh and collision from the simple shape. \"Bvh File\" uses one "
           "you made before. Fill in only 1 of these 2 boxes.")
        .open("remdl.prepare", "task=compile;input=remdl/crate_plain.qc;" PANELS ";more=1")
        .target("remdl.field.bvh")
        .focus("remdl.field.bvh-file")
        .missing("This box is in the task column on the right. Optional boxes are under More options.");

    t.step("What a ragdoll is",
           "A ragdoll is a model whose body falls and bends freely, like a rag doll. Each main bone gets its own "
           "simple shape and limits on how far it may bend.")
        .open("remdl.prepare", "task=ragdoll-create;input=;" PANELS)
        .target("remdl.card.ragdoll-create")
        .focus("remdl.props")
        .missing("The task cards are at the top of the task column on the right.");

    t.step("Create ragdoll",
           "The input is an SMD with 1 closed shape for each bone. Every point must follow only 1 bone. \"Name\" is "
           "the name of the new recipe piece. \"Rig\" is only needed if the bones come from another file.")
        .open("remdl.prepare", "task=ragdoll-create;input=;field.name=;" PANELS)
        .target("remdl.field.input")
        .focus("remdl.field.name")
        .focus("remdl.field.rig")
        .action("Choose the file below, type a name, then press Enter.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .path("remdl/arm_ragdoll.smd")
        .on_state("remdl.has_name")
        .request("remdl.prepare", "input=remdl/arm_ragdoll.smd;type.name=arm_ragdoll");

    t.step("Weight and limits",
           "\"QC joint options\" sets the rules. $mass is the total weight. $rootbone is the main bone that carries "
           "the others. $jointconstrain limits how far a joint turns, in degrees.")
        .open("remdl.prepare", "task=ragdoll-create;input=remdl/arm_ragdoll.smd;field.name=arm_ragdoll;tail=;" PANELS
              ";more=1")
        .target("remdl.local.tail")
        .focus("remdl.props")
        .action("Type the rules, then press Enter.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .on_state("remdl.has_tail")
        .request("remdl.prepare", "type.tail=$mass 12 $rootbone base $jointconstrain mid x limit -25 35 0.6");

    t.step("Make it and add it",
           "Press the button to write the piece, then add it with \"Append fragment\". A ragdoll needs a model with "
           "moving bones, so it does not work with $staticprop.")
        .open("remdl.prepare", "task=ragdoll-create;" "input=remdl/arm_ragdoll.smd;" "field.name=arm_ragdoll;"
              "tail=$mass 12 $rootbone base $jointconstrain mid x limit -25 35 0.6;" "out?=remdl/ragdoll;" PANELS)
        .target("remdl.run")
        .focus("remdl.props")
        .focus("remdl.summary")
        .action("Press the run button.")
        .missing("The run button is in the task column on the right, under the boxes. Scroll the column down if you do "
                 "not see it.")
        .on_state("remdl.run_finished");

    t.step("Look at the result",
           "Use the collision button above the preview to draw a PHY or BVH file over the model. Check that no part "
           "sticks out too far.")
        .open("remdl.prepare", CRATE)
        .target("remdl.tool.collision")
        .focus("remdl.pvhead")
        .focus("remdl.viewport")
        .missing("The button is at the top right of the preview.");
}

// -------------------------------------------------------------------------------------------------- Take a model apart
RSR_TUTORIAL("remdl.decompile", "remdl", "Take a model apart", "Turn a finished model back into files you can edit.")
{
    t.examples("remdl").examples("remdl-built").unsaved("remdl.unsaved");

    t.step("From model back to sources",
           "Decompiling turns a finished model back into QC and SMD files. You can open the SMD files in a 3D program, "
           "change them and compile again. Only use models you are allowed to change.")
        .open("remdl.prepare", "task=decompile;input=;" PANELS)
        .target("remdl.title")
        .focus("remdl.props")
        .missing("The task name is in the task column on the right, under the task cards.");

    t.step("Choose the model",
           "\"Input file\" takes an MDL from TF|2 or an RMDL from Apex. The practice model was made by ReMDL itself.")
        .open("remdl.prepare", "task=decompile;input=;" PANELS)
        .target("remdl.field.input")
        .focus("remdl.viewport")
        .action("Choose the file below.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .path("remdl-built/crate.rmdl")
        .on_state("remdl.has_input")
        .request("remdl.prepare", "input=remdl-built/crate.rmdl");

    t.step("Keep the VG close",
           "An RMDL needs its VG file for the triangles. If the VG is beside it with the same name, ReMDL finds it. If "
           "it is elsewhere, choose it in \"Vg\".")
        .open("remdl.prepare", "task=decompile;input=remdl-built/crate.rmdl;" PANELS ";more=1")
        .target("remdl.field.vg")
        .focus("remdl.props")
        .missing("This box is in the task column on the right. Optional boxes are under More options.");

    t.step("What to leave out",
           "\"Mesh Only\" writes just the shapes. \"No Collision\" and \"No Bvh\" skip the collision data. \"Phy\" "
           "picks a separate collision file. \"Modelname\" sets a new name in the recipe. \"Definebone\" writes the "
           "bones as text.")
        .open("remdl.prepare", "task=decompile;input=remdl-built/crate.rmdl;" PANELS ";more=1")
        .target("remdl.field.mesh-only")
        .focus("remdl.field.no-collision")
        .focus("remdl.field.no-bvh")
        .focus("remdl.field.phy")
        .focus("remdl.field.modelname")
        .focus("remdl.field.definebone")
        .missing("This box is in the task column on the right. Optional boxes are under More options.");

    t.step("Decompile",
           "Choose a new folder in \"Output\", then press the button. The model you opened is only read, never "
           "changed.")
        .open("remdl.prepare", "task=decompile;input=remdl-built/crate.rmdl;out?=remdl/crate-sources-1;" PANELS)
        .target("remdl.run")
        .focus("remdl.field.out")
        .focus("remdl.summary")
        .action("Press the run button.")
        .missing("The run button is in the task column on the right, under the boxes. Scroll the column down if you do "
                 "not see it.")
        .on_state("remdl.run_finished");

    t.step("Edit and compile again",
           "The new QC is in \"Generated assets\". Click \"Send to Compile\" to open it as a recipe. You can then edit "
           "it and build your own version.")
        .open("remdl.prepare", "task=decompile;props=1;maximized=0;made=qc:remdl/crate.qc")
        .target("remdl.generated.send")
        .focus("remdl.generated")
        .action("Click Send to Compile.")
        .missing("Generated assets is at the bottom of the task column on the right. It appears after a task has made "
                 "a file.")
        .on_state("remdl.task_is.compile")
        .press("remdl.generated.send");
}

// -------------------------------------------------------------------------------------------------- Look inside a file
RSR_TUTORIAL("remdl.inspect", "remdl", "Look inside a file", "Read the details of a model without changing anything.")
{
    t.examples("remdl").examples("remdl-built").unsaved("remdl.unsaved");

    t.step("Safe to try",
           "The 3 tasks here only read files. They have no output folder and write nothing. The results appear in the "
           "log.")
        .open("remdl.prepare", "task=model-metadata;input=;" PANELS)
        .target("remdl.card.model-metadata")
        .focus("remdl.card.sequence-metadata")
        .focus("remdl.card.-definebones")
        .focus("remdl.props")
        .missing("The task cards are at the top of the task column on the right.");

    t.step("Bone declarations",
           "This prints a $definebone line for each bone. In a recipe, these lines keep the bones in the same order "
           "and place in later builds.")
        .open("remdl.prepare", "task=-definebones;input=;" PANELS)
        .target("remdl.field.input")
        .focus("remdl.props")
        .action("Choose the file below.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .path("remdl/arm.qc")
        .on_state("remdl.has_input")
        .request("remdl.prepare", "input=remdl/arm.qc");

    t.step("Run it",
           "Press the button and read the log. You can copy the text with \"Copy output\" and paste the lines into "
           "your QC.")
        .open("remdl.prepare", "task=-definebones;input=remdl/arm.qc;" PANELS ";log=1;dock=0")
        .target("remdl.run")
        .focus("remdl.props")
        .focus("remdl.log")
        .action("Press the run button.")
        .missing("The run button is in the task column on the right, under the boxes. Scroll the column down if you do "
                 "not see it.")
        .on_state("remdl.run_finished");

    t.step("Model metadata",
           "Metadata is information about a file. This task lists what a compiled MDL or RMDL holds, such as its bones "
           "and materials. Use it to check a model you did not make.")
        .open("remdl.prepare", "task=model-metadata;input=;" PANELS)
        .target("remdl.field.input")
        .focus("remdl.props")
        .action("Choose the file below.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .path("remdl-built/crate.rmdl")
        .on_state("remdl.has_input")
        .request("remdl.prepare", "input=remdl-built/crate.rmdl");

    t.step("Sequence metadata",
           "This lists information about the animations in an MDL, RMDL or RSEQ. For an RSEQ, \"Rig\" takes the "
           "matching RRIG so that the bones can be read.")
        .open("remdl.prepare", "task=sequence-metadata;input=;field.rig=;" PANELS)
        .target("remdl.field.input")
        .focus("remdl.field.rig")
        .focus("remdl.props")
        .action("Choose an RSEQ file, then its RRIG file.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .path("remdl-built/arm.rseq")
        .on_state("remdl.has_rig")
        .request("remdl.prepare", "input=remdl-built/arm.rseq;path.rig=remdl-built/arm.rrig");
}

// -------------------------------------------------------------------------------------------- Advanced collision tools
RSR_TUTORIAL("remdl.advanced", "remdl", "Advanced collision tools", "Export and fine tune collision data.")
{
    t.examples("remdl").examples("remdl-built").unsaved("remdl.unsaved");

    t.step("Who needs this",
           "Most models never need this tab. Use it to read or fine tune the collision data inside a finished model.")
        .open("remdl.prepare", "task=collision-export;input=;" PANELS)
        .target("remdl.card.collision-export")
        .focus("remdl.card.bvh-mixed-create")
        .focus("remdl.card.bvh-export")
        .focus("remdl.card.bvh-inspect")
        .focus("remdl.props")
        .missing("The task cards are at the top of the task column on the right.");

    t.step("Export collision",
           "This takes the collision shapes out of a model and saves them as files you can edit. \"Phy\" lets you "
           "choose a separate PHY file.")
        .open("remdl.prepare", "task=collision-export;input=;" PANELS ";more=1")
        .target("remdl.field.input")
        .focus("remdl.props")
        .action("Choose the file below.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .path("remdl-built/crate.rmdl")
        .on_state("remdl.has_input")
        .request("remdl.prepare", "input=remdl-built/crate.rmdl");

    t.step("Inspect BVH",
           "This prints information about the BVH in an Apex model to the log. It writes no files.")
        .open("remdl.prepare", "task=bvh-inspect;input=;" PANELS)
        .target("remdl.field.input")
        .focus("remdl.props")
        .action("Choose the file below.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .path("remdl-built/crate.rmdl")
        .on_state("remdl.has_input")
        .request("remdl.prepare", "input=remdl-built/crate.rmdl");

    t.step("Export BVH",
           "This saves the BVH to files. Turn on \"Json\" for a text version that you can read, and use again in \"Bvh "
           "File\" when you compile.")
        .open("remdl.prepare", "task=bvh-export;input=;field.json=;" PANELS ";more=1")
        .target("remdl.field.input")
        .focus("remdl.props")
        .action("Choose the file below.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .path("remdl-built/crate.rmdl")
        .on_state("remdl.has_input")
        .request("remdl.prepare", "input=remdl-built/crate.rmdl;field.json=true");

    t.step("Create mixed BVH recipe",
           "Apex can store collision points exactly, called float, or as smaller rounded values, called packed. This "
           "task writes a recipe that uses both. \"Float positions\" is the mesh that must stay exact and \"Packed\" "
           "is the mesh that may be rounded.")
        .open("remdl.prepare", "task=bvh-mixed-create;" "input=remdl/crate.smd;" "path.packed=;"
              "field.name=crate_mixed;" PANELS)
        .target("remdl.field.packed")
        .focus("remdl.field.input")
        .focus("remdl.field.name")
        .action("Choose the file below in Packed.")
        .missing("This box is in the task column on the right. Optional boxes are under More options.")
        .path("remdl/crate_lid.smd")
        .on_state("remdl.has_packed")
        .request("remdl.prepare", "path.packed=remdl/crate_lid.smd");

    t.step("How much rounding",
           "\"Max Error\" is the largest rounding error you accept, in model units. The normal value is 0.01. \"Bone\" "
           "picks the bone that the shapes follow.")
        .open("remdl.prepare", "task=bvh-mixed-create;" "input=remdl/crate.smd;" "path.packed=remdl/crate_lid.smd;"
              "field.name=crate_mixed;" PANELS ";more=1")
        .target("remdl.field.max-error")
        .focus("remdl.field.bone")
        .missing("This box is in the task column on the right. Optional boxes are under More options.");

    t.step("Run and use it",
           "Press the button to write the recipe. Then choose it in \"Bvh File\" under \"Compile model\".")
        .open("remdl.prepare", "task=bvh-mixed-create;" "input=remdl/crate.smd;" "path.packed=remdl/crate_lid.smd;"
              "field.name=crate_mixed;" "out?=remdl/mixed;" PANELS)
        .target("remdl.run")
        .focus("remdl.props")
        .focus("remdl.summary")
        .action("Press the run button.")
        .missing("The run button is in the task column on the right, under the boxes. Scroll the column down if you do "
                 "not see it.")
        .on_state("remdl.run_finished");
}

// ---------------------------------------------------------------------------------------- Log, help and typed commands
RSR_TUTORIAL("remdl.log", "remdl", "Log, help and typed commands",
             "Read messages, look up options and type your own commands.")
{
    t.examples("remdl").unsaved("remdl.unsaved");

    t.step("Read the log",
           "The log shows every message from the last run. Warnings and errors have their own colours. A warning means "
           "the task went on, but something may be wrong. An error means it failed.")
        .open("remdl.prepare", CRATE ";log=1;dock=0")
        .target("remdl.log")
        .missing("The log is under the preview. Click Show log to open it.");

    t.step("Follow",
           "With \"Follow\" on, the log scrolls down as new lines arrive. Turn it off to read older lines while a task "
           "runs.")
        .open("remdl.prepare", CRATE ";log=1;dock=0")
        .target("remdl.log.follow")
        .focus("remdl.log")
        .action("Click Follow.")
        .missing("The control is in the log area under the preview.")
        .on_edit()
        .set_bool("remdl.log.follow", false);

    t.step("Keep the messages",
           "\"Copy output\" puts the text on the clipboard so you can paste it into a message. \"Save output\" writes "
           "it to a file you choose. \"Clear log\" empties the view.")
        .open("remdl.prepare", CRATE ";log=1;dock=0")
        .target("kit.icon_button.copy")
        .focus("remdl.log")
        .focus("kit.icon_button.save")
        .focus("kit.icon_button.clear")
        .missing("The control is in the log area under the preview.");

    t.step("Built in help",
           "Switch to \"CLI help\". It lists every command and explains each option. \"CLI help\" under the run button "
           "opens the same page for the task you are on.")
        .open("remdl.prepare", CRATE ";log=1;dock=0")
        .target("kit.segment.dock-tab.CLI help")
        .focus("remdl.log")
        .action("Click CLI help.")
        .missing("The control is in the log area under the preview.")
        .on_state("remdl.help_open")
        .press("kit.segment.dock-tab.CLI help");

    t.step("Start with the basics",
           "The list on the left holds the commands. \"CLI basics\" shows the first one to learn, remdl --help. Click "
           "any other name to see an example and its options.")
        .open("remdl.prepare", CRATE ";log=1;dock=1")
        .target("remdl.help.basics")
        .focus("remdl.log")
        .action("Click CLI basics.")
        .missing("CLI basics is the first name in the list on the left of CLI help, under the preview.")
        .on_click()
        .press("remdl.help.basics");

    t.step("Find an option",
           "Choose a command on the left, then type a word in \"Find an option\". \"Do it for me\" types jobs.")
        .open("remdl.prepare", CRATE ";log=1;dock=1")
        .target("kit.search.##find")
        .focus("remdl.log")
        .action("Type a word in Find an option, then press Enter.")
        .missing("The control is in the log area under the preview.")
        .on_state("remdl.has_filter")
        .type("kit.search.##find", "jobs");

    t.step("Extra options",
           "\"Extra CLI options\" in a task adds typed options to that run. Use it only for options that do not have a "
           "box of their own.")
        .open("remdl.prepare", CRATE ";more=1")
        .target("remdl.local.extra")
        .focus("remdl.props")
        .missing("This box is in the task column on the right. Optional boxes are under More options.");

    t.step("Custom CLI",
           "This tab runs any ReMDL command that you type. It starts with --help, which prints the list of commands "
           "and changes nothing.")
        .open("remdl.prepare", CRATE)
        .target("kit.proptab.props.Custom CLI")
        .focus("remdl.props")
        .action("Click the Custom CLI tab.")
        .missing("The tabs are at the edge of the task column on the right. Press N to show the column.")
        .on_state("remdl.task_is.custom")
        .press("kit.proptab.props.Custom CLI");

    t.step("Type the command",
           "\"Arguments\" holds what you would type after remdl. Put quotation marks around a path that contains "
           "spaces. This lesson uses --help.")
        .open("remdl.prepare", "task=custom;extra=;" PANELS)
        .target("remdl.local.extra")
        .focus("remdl.props")
        .action("Type --help in Arguments, then press Enter.")
        .missing("The Arguments box is in the task column on the right, on the Custom CLI tab.")
        .on_state("remdl.has_extra")
        .request("remdl.prepare", "type.extra=--help");

    t.step("Run your command",
           "Press \"Run ReMDL\". The result appears in the log. Be careful with other commands here, because they can "
           "write files.")
        .open("remdl.prepare", "task=custom;extra=--help;" PANELS ";log=1;dock=0")
        .target("remdl.run")
        .focus("remdl.props")
        .focus("remdl.log")
        .action("Press Run ReMDL.")
        .missing("The run button is in the task column on the right, under the boxes. Scroll the column down if you do "
                 "not see it.")
        .on_state("remdl.run_finished");
}

// ----------------------------------------------------------------------------------- Menus, recent files and shortcuts
RSR_TUTORIAL("remdl.menus", "remdl", "Menus, recent files and shortcuts",
             "Learn the menus, the recent files and the keyboard shortcuts.")
{
    t.examples("remdl").unsaved("remdl.unsaved");

    t.step("The File menu",
           "\"Open file...\" opens a model or source file. ReMDL picks a suitable task: \"Compile model\" for sources "
           "and \"Decompile model\" for finished models. \"Recent\" reopens earlier files with the task you used.")
        .open("remdl.prepare", CRATE)
        .target("kit.header_menu.File")
        .focus("remdl.menubar")
        .action("Click File.")
        .missing("The menus are at the top left of ReMDL.")
        .on_click()
        .press("kit.header_menu.File");

    t.step("Results in the File menu",
           "\"Open output folder\" shows the files of the last task. It stays grey until a task has made some. \"Copy "
           "output\" and \"Save output...\" keep the messages from the log, for example to ask someone for help.")
        .open("remdl.prepare", CRATE)
        .target("kit.header_menu.File")
        .focus("remdl.menubar")
        .missing("The menus are at the top left of ReMDL.");

    t.step("Change how RUT looks",
           "\"Appearance settings\" in the \"File\" menu leaves ReMDL and opens the RUT settings. Try it after this "
           "tutorial.")
        .open("remdl.prepare", CRATE)
        .target("kit.header_menu.File")
        .focus("remdl.menubar")
        .focus("remdl.file.appearance")
        .missing("The menus are at the top left of ReMDL.");

    t.step("The Task menu",
           "This menu lists every task, in the same groups as the column. You can also run or cancel the current task "
           "here.")
        .open("remdl.prepare", CRATE)
        .target("kit.header_menu.Task")
        .focus("remdl.menubar")
        .action("Click Task.")
        .missing("The menus are at the top left of ReMDL.")
        .on_click()
        .press("kit.header_menu.Task");

    t.step("The View menu",
           "Show or hide each area here. If you cannot find a panel, look in this menu first.")
        .open("remdl.prepare", CRATE)
        .target("remdl.menu.view")
        .focus("remdl.menubar")
        .action("Click View.")
        .missing("The menus are at the top left of ReMDL.")
        .on_click()
        .press("remdl.menu.view");

    t.step("Hide the task column",
           "\"Properties\" is the task column on the right. Turn it off when you want a wider preview, and choose it "
           "again to bring the column back. The boxes keep what you filled in.")
        .open("remdl.prepare", CRATE)
        .target("remdl.menu.view")
        .focus("remdl.menubar")
        .focus("remdl.view.properties")
        .focus("remdl.props")
        .action("Click View, then Properties.")
        .missing("The menus are at the top left of ReMDL.")
        .on_state("remdl.props_hidden")
        .press("remdl.menu.view")
        .wait(0.6f)
        .press("remdl.view.properties");

    t.step("Show the command",
           "\"Command line\" shows the command behind the current task. It does the same as \"Show command\" under the "
           "run button.")
        .open("remdl.prepare", CRATE)
        .target("remdl.menu.view")
        .focus("remdl.menubar")
        .focus("remdl.view.command")
        .focus("remdl.props")
        .action("Click View, then Command line.")
        .missing("The menus are at the top left of ReMDL.")
        .on_state("remdl.command_shown")
        .press("remdl.menu.view")
        .wait(0.6f)
        .press("remdl.view.command");

    t.step("Only the preview",
           "\"Maximize viewport\" hides the side areas so that the preview gets all the room. It does the same as Ctrl "
           "Space. Choose it again to bring the areas back.")
        .open("remdl.prepare", CRATE ";qc=1")
        .target("remdl.menu.view")
        .focus("remdl.menubar")
        .focus("remdl.view.maximize")
        .focus("remdl.viewport")
        .action("Click View, then Maximize viewport.")
        .missing("The menus are at the top left of ReMDL.")
        .on_state("remdl.maximized")
        .press("remdl.menu.view")
        .wait(0.6f)
        .press("remdl.view.maximize");


    t.step("Follow a long run",
           "\"Follow running output\" keeps the newest log line in view while a task runs. It is the same setting as "
           "\"Follow\" in the log.")
        .open("remdl.prepare", CRATE ";log=1;dock=0")
        .target("remdl.menu.view")
        .focus("remdl.menubar")
        .focus("remdl.view.follow")
        .focus("remdl.log")
        .action("Click View, then Follow running output.")
        .missing("The menus are at the top left of ReMDL.")
        .on_click("remdl.view.follow")
        .press("remdl.menu.view")
        .wait(0.6f)
        .press("remdl.view.follow");

    t.step("The Help menu",
           "\"Command palette\" finds any action by name. Press F3 or Ctrl F to open it at any time, "
           "type a few letters and press Enter.")
        .open("remdl.prepare", CRATE)
        .target("kit.header_menu.Help")
        .focus("remdl.menubar")
        .action("Click Help.")
        .missing("The menus are at the top left of ReMDL.")
        .on_click()
        .press("kit.header_menu.Help");

    t.step("Switch modules",
           "The name at the top left opens the other modules in RUT. In the \"View\" menu, \"All modules\" shows them "
           "all at once, and \"ReSource Home\" goes to the start page.")
        .open("remdl.prepare", CRATE)
        .target("remdl.module")
        .focus("remdl.menubar")
        .focus("remdl.menu.view")
        .missing("The module name is at the top left of ReMDL.");

    t.step("If ReMDL is missing",
           "RUT comes with its own ReMDL program. If the status bar says \"ReMDL CLI missing\", click this button and "
           "choose remdl.exe. \"Choose ReMDL executable...\" in the \"File\" menu does the same.")
        .open("remdl.prepare", CRATE)
        .target("remdl.status_browse")
        .focus("remdl.status")
        .focus("kit.header_menu.File")
        .missing("The button is at the right end of the status bar.");

    t.step("Keyboard shortcuts",
           "Ctrl Enter runs the task and Escape stops it. T shows or hides the QC, and N the task column. Ctrl Space "
           "gives the preview all the room. O orbits, F flies, B inspects bones, and Home frames the model. These are "
           "the default keys.")
        .open("remdl.prepare", CRATE)
        .target("remdl.viewport")
        .missing("The preview is the large area in the middle of ReMDL.")
        .sharp();
}

} // namespace
