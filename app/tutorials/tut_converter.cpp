// Converter (RePort Models lane) tutorials. Contract: research/tutorials/API.md. Example sources:
// app/tutorials/examples/converter. Ids starting with converter.prepared live in the shared prepared list.
#include "../universal_internal.hpp"
#include "foundation/ui_tutorial.hpp"
#include <algorithm>
#include <atomic>
#include <exception>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <string>

namespace rsr::tutorial_examples
{
// Builds a practice model with ReMDL from app/tutorials/examples/converter/source/<name>.qc. Each model is built once per
// run of RUT and kept in memory, so restarting a tutorial does not wait again. RePort uses it too (tut_report.cpp).
bool build_model(const std::string &name, const std::filesystem::path &out, std::string &error)
{
    namespace ui = rsr::universal_internal;
    struct Folder
    {
        std::filesystem::path path;
        ~Folder()
        {
            std::error_code ec;
            if (!path.empty())
                std::filesystem::remove_all(path, ec);
        }
    };
    static std::mutex mutex;
    static std::map<std::string, std::string> built;
    static std::atomic<unsigned> serial{0};
    try
    {
        const std::lock_guard lock(mutex);
        auto &model = built[name];
        if (model.empty())
        {
            Folder folder;
            const auto path = std::filesystem::temp_directory_path() /
                              ("rut-converter-tutorial-" + std::to_string(GetCurrentProcessId()) + "-" +
                               std::to_string(GetTickCount64()) + "-" + std::to_string(serial.fetch_add(1)));
            if (!std::filesystem::create_directory(path))
            {
                error = "Could not make a temporary folder for the practice model.";
                return false;
            }
            folder.path = path;
            const auto source = ui::root() / "app/tutorials/examples/converter/source" / (name + ".qc");
            std::string report;
            if (ui::process({"studio", "compile", "--target", "tf2", "--out", rsr::path_text(path, false),
                             rsr::path_text(source, false)},
                            ui::state().python, &report, nullptr) != 0)
            {
                error = "ReMDL could not build the practice model " + name + ". " + report;
                return false;
            }
            for (const auto &entry : std::filesystem::recursive_directory_iterator(path))
                if (entry.is_regular_file() && entry.path().extension() == ".mdl")
                {
                    std::ifstream in(entry.path(), std::ios::binary);
                    model.assign(std::istreambuf_iterator<char>(in), {});
                }
            if (model.empty())
            {
                error = "ReMDL made no model file for " + name + ".";
                return false;
            }
        }
        std::ofstream file(out, std::ios::binary | std::ios::trunc);
        file.write(model.data(), std::streamsize(model.size()));
        file.close();
        if (!file)
            error = "The practice model could not be written.";
        return bool(file);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
} // namespace rsr::tutorial_examples

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

// A step that needs the practice model as the source.
Step crate_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("converter.crate_source", "This step needs the practice model as the source.");
}
// A step that works on the 2 practice models.
Step list_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("converter.models_listed", "This step needs the practice models in the list.");
}
Step readme_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("converter.readme_listed", "This step needs the practice folder in the list.");
}

bool make_list(const std::filesystem::path &out, std::string &error)
{
    try
    {
        std::string assets;
        for (const char *name : {"converter/models/crate.mdl", "converter/models/barrel.mdl"})
        {
            auto source = rsr::path_text(rsr::ui::tutorial::example(name));
            std::replace(source.begin(), source.end(), '\\', '/');
            assets += (assets.empty() ? "" : ",") + std::string("{\"source\":\"") + source +
                      "\",\"converted\":false,\"output\":\"\"}";
        }
        // workspace 2 is the Models lane (ModelsPage), as Save manifest... writes it.
        std::ofstream file(out, std::ios::binary | std::ios::trunc);
        file << ("{\"schema\":\"resource-conversion-manifest-v1\",\"workspace\":2,\"assets\":[" + assets + "]}\n");
        file.close();
        if (!file)
        {
            error = "The practice file could not be written.";
            return false;
        }
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
RSR_TUTORIAL_EXAMPLE("converter/tutorial_list.json", make_list);

bool make_crate(const std::filesystem::path &out, std::string &error)
{
    return rsr::tutorial_examples::build_model("crate", out, error);
}
bool make_barrel(const std::filesystem::path &out, std::string &error)
{
    return rsr::tutorial_examples::build_model("barrel", out, error);
}
RSR_TUTORIAL_EXAMPLE("converter/tutorial_crate.mdl", make_crate);
RSR_TUTORIAL_EXAMPLE("converter/models/crate.mdl", make_crate);
RSR_TUTORIAL_EXAMPLE("converter/models/barrel.mdl", make_barrel);

// ------------------------------------------------------------------------------------------------ lessons
RSR_TUTORIAL_LESSON("converter.crate_source", "Pick the practice model")
{
    t.step("Pick the practice model",
           "This part uses a small crate model that RUT built for the tutorial. Your own list and settings come back "
           "when the tutorial ends.")
        .open("report.show", "models/essentials")
        .target("converter.panel.prepared")
        .action("Click Do it for me, or drag the file below onto the list and click it.")
        .missing("The PREPARED list is the left side of the Models lane.")
        .path("converter/tutorial_crate.mdl")
        .on_state("converter.crate_source")
        .wait_state("converter.idle")
        .request("converter.list", "crate");
}
RSR_TUTORIAL_LESSON("converter.models_listed", "Add the practice models")
{
    t.step("Add the practice models",
           "This part uses 2 small models that RUT built for the tutorial, a crate and a barrel. Your own list comes "
           "back when the tutorial ends.")
        .open("report.show", "models/essentials")
        .target("converter.panel.prepared")
        .action("Click Do it for me, or drag the folder below onto the list.")
        .missing("The PREPARED list is the left side of the Models lane.")
        .path("converter/models")
        .on_state("converter.models_listed")
        .wait_state("converter.idle")
        .request("converter.list", "models");
}
RSR_TUTORIAL_LESSON("converter.readme_listed", "Add the practice folder")
{
    t.step("Add the practice folder",
           "This part needs the whole practice folder, which holds 2 small models and a text file.")
        .open("report.show", "models/essentials")
        .target("converter.panel.prepared")
        .action("Click Do it for me, or drag the folder below onto the list.")
        .missing("The PREPARED list is the left side of the Models lane.")
        .path("converter/models")
        .on_state("converter.readme_listed")
        .wait_state("converter.idle")
        .request("converter.list", "folder");
}
RSR_TUTORIAL_LESSON("converter.practice_ready", "Set the practice output folder")
{
    t.step("Set the practice output folder",
           "Set the output to the practice folder before you convert, so that nothing is written to a folder of your own.")
        .need("converter.crate_source", "This step needs the practice model as the source.")
        .open("report.show", "models/essentials")
        .target("converter.field.output")
        .action("Click Do it for me, or paste the path below into the field.")
        .missing("The field is on the Essentials tab on the right.")
        .path("converter/output")
        .on_state("converter.practice_ready")
        .request("converter.set", "output");
}
RSR_TUTORIAL_LESSON("converter.list_ready", "Point the list at the practice folder")
{
    t.step("Point the list at the practice folder",
           "A list has its own output folder. Set it to the practice folder before you convert, so that nothing is "
           "written to a folder of your own.")
        .need("converter.models_listed", "This step needs the practice models in the list.")
        .open("report.show", "models/essentials")
        .open("converter.prepared.menu")
        .target("converter.prepared.folder")
        .action("Click Do it for me, or paste the path below into Folder.")
        .missing("Click the button with the dots, at the right end of the PREPARED title.")
        .path("converter/output")
        .on_state("converter.list_ready")
        .request("converter.set", "list_folder");
}
RSR_TUTORIAL_LESSON("converter.finished_model", "Convert the practice models")
{
    t.step("Convert the practice models",
           "This part needs a model that has been converted. The 2 practice models take a few seconds, and the results "
           "go to the practice folder. The tutorial does not press this button for you.")
        .need("converter.list_ready", "This step needs the practice models and the practice output folder.")
        .open("report.show", "models/essentials")
        .target("converter.prepared.convert")
        .focus("converter.prepared.list")
        .action("Press the Convert button under the list and wait until crate.mdl says Converted.")
        .missing("The button is under the list on the left.")
        .on_state("converter.finished_model");
}
RSR_TUTORIAL_LESSON("converter.broken_listed", "Add the broken file")
{
    t.step("Add the broken file",
           "broken_model.mdl is not a real model. RUT made it to fail on purpose, so you can see what a failure looks "
           "like.")
        .need("converter.idle", "RUT is still working on a job. Wait until it is finished.")
        .open("report.show", "models/essentials")
        .target("converter.panel.prepared")
        .action("Click Do it for me, or drag the file below onto the list.")
        .missing("The PREPARED list is the left side of the Models lane.")
        .path("converter/broken/broken_model.mdl")
        .on_state("converter.broken_listed")
        .wait_state("converter.idle")
        .request("converter.list", "broken");
}
RSR_TUTORIAL_LESSON("converter.broken_failed", "Let the broken file fail")
{
    t.step("Let the broken file fail",
           "This part needs a failed row. When you convert the list, broken_model.mdl fails on purpose. The tutorial "
           "does not press this button for you.")
        .need("converter.broken_ready", "This step needs the broken file and the practice output folder.")
        .open("report.show", "models/essentials")
        .target("converter.prepared.convert")
        .focus("converter.prepared.list")
        .action("Press the Convert button under the list and wait until the row says Failed.")
        .missing("The button is under the list on the left.")
        .on_state("converter.broken_failed");
}
RSR_TUTORIAL_LESSON("converter.broken_ready", "Point the list at the practice folder")
{
    t.step("Point the list at the practice folder", "The run must write to the practice folder.")
        .need("converter.broken_listed", "This step needs the broken file in the list.")
        .open("report.show", "models/essentials")
        .open("converter.prepared.menu")
        .target("converter.prepared.folder")
        .action("Click Do it for me, or paste the path below into Folder.")
        .missing("Click the button with the dots, at the right end of the PREPARED title.")
        .path("converter/output")
        .on_state("converter.broken_ready")
        .request("converter.set", "list_folder");
}

// ------------------------------------------------------------------------------------------------ tour
RSR_TUTORIAL("converter.start", "converter", "Start here", "What the Converter does and what each part of the page is "
                                                           "for.")
{
    t.examples("converter");
    t.step("What the Converter does",
           "This page converts 3D models. It takes a model from TF|2, another Source game or a later Apex season, and "
           "makes a version that Apex Legends Season 3 can use. It is the \"Models\" lane of RePort. Use it when you "
           "want full control over 1 model or a list of models.")
        .open("report.show", "models/essentials")
        .target("report.lanes")
        .missing("The lanes are at the top of the RePort page.")
        .sharp();
    t.step("The prepared list",
           "\"PREPARED\" holds the models you want to convert. Adding a file here does not start a conversion or "
           "change the file.")
        .open("report.show", "models/essentials")
        .target("converter.panel.prepared")
        .missing("The PREPARED list is the left side of the Models lane.");
    t.step("The preview area",
           "The middle shows the model you selected. Before you add one, it says \"Drop models to convert\". You can "
           "drop files or folders right here.")
        .open("report.show", "models/essentials")
        .target("converter.panel.stage")
        .missing("This is the middle of the Models lane.");
    t.step("Add a practice model",
           "MDL is the model format of the Source engine, which TF|2 is built on. The practice file tutorial_crate.mdl "
           "is a small crate that RUT built for this tutorial. Your own list is put aside and comes back when the "
           "tutorial ends.")
        .need("converter.idle", "RUT is still working on a job. Wait until it is finished.")
        .open("report.show", "models/essentials")
        .open("converter.list", "empty")
        .target("converter.panel.stage")
        .focus("converter.panel.prepared")
        .action("Drag the file below onto the middle, or click Do it for me.")
        .missing("This is the middle of the Models lane.")
        .path("converter/tutorial_crate.mdl")
        .on_state("converter.crate_listed")
        .wait_state("converter.idle")
        .request("converter.list", "crate");
    crate_step(t, "The Add menu",
               "\"Files...\" lets you pick 1 or more files. \"Folder...\" adds a whole folder. They do the "
               "same as the plus and the folder button of the list.")
        .open("report.show", "models/essentials")
        .target("kit.header_menu.Add")
        .focus("converter.panel.prepared")
        .missing("Add is at the top of the lane.");
    crate_step(t, "From and to",
               "The left label is the format you start with. The right label is what you will get: \"Apex Season 3\", "
               "\"RMDL v8\". RMDL is the model format of Apex.")
        .open("report.show", "models/essentials")
        .target("converter.badges")
        .focus("converter.panel.stage")
        .missing("The labels are at the top of the middle part.");
    crate_step(t, "What will change",
               "\"What will change\" sums up your choices. It lists what is still missing and every option you "
               "changed. \"Default conversion\" means that you have changed nothing.")
        .open("report.show", "models/essentials")
        .target("converter.changes")
        .focus("converter.panel.stage")
        .missing("WHAT WILL CHANGE is below the preview in the middle.");
    t.step("The settings on the right",
           "\"Essentials\" holds the few settings you always need. \"Options\" holds the rest, sorted by topic. "
           "\"Command line\" shows the exact command RUT will run.")
        .open("report.show", "models/essentials")
        .target("kit.proptab.catalog-props.Options")
        .focus("converter.panel.props")
        .action("Click the Options tab.")
        .missing("The tabs are along the edge of the right side.")
        .on_state("converter.tab_options")
        .press("kit.proptab.catalog-props.Options");
    t.step("Back to Essentials",
           "\"INPUTS AND OUTPUT\" on this tab asks for the 3 things RUT must know: what goes in, what you want out and "
           "where it goes. Most conversions need only this tab.")
        .open("report.show", "models/options")
        .target("kit.proptab.catalog-props.Essentials")
        .focus("converter.panel.props")
        .action("Click the Essentials tab.")
        .missing("The tabs are along the edge of the right side.")
        .on_state("converter.tab_essentials")
        .press("kit.proptab.catalog-props.Essentials");
    t.step("2 shortcuts",
           "\"More options\" and \"Show command line\" at the end of this tab open the other 2 tabs. They do not "
           "change any settings.")
        .open("report.show", "models/essentials")
        .target("converter.shortcuts")
        .focus("converter.panel.props")
        .missing("The 2 links are below the fields on the Essentials tab.");
    t.step("2 buttons that convert",
           "\"Convert model\" at the top converts the model you selected. The button under the list, \"Convert 1 asset\", "
           "converts everything in the list. This tour uses neither.")
        .open("report.show", "models/essentials")
        .target("kit.header.primary")
        .focus("converter.prepared.convert")
        .missing("Convert model is at the top right of the lane. The other button is under the list on the left.");
    t.step("The status row",
           "The bottom row shows whether RUT is working, how many jobs are waiting and how the last job ended. \"Last "
           "exit 0\" means it worked. Any other number means it failed.")
        .open("report.show", "models/essentials")
        .target("converter.status")
        .missing("The status row is at the bottom of the lane.");
}

// ------------------------------------------------------------------------------------------------ the list
RSR_TUTORIAL("converter.list", "converter", "Prepare a list of models", "Add a folder, find and remove files, and choose where results go.")
{
    t.examples("converter");
    t.step("Add files or a folder",
           "The plus adds files. The folder button next to it adds a folder and all the folders inside it. Your own "
           "list is put aside and comes back when the tutorial ends.")
        .need("converter.idle", "RUT is still working on a job. Wait until it is finished.")
        .open("report.show", "models/essentials")
        .open("converter.list", "empty")
        .target("kit.icon_button.manifest-folder")
        .focus("converter.panel.prepared")
        .action("Click the folder button and pick the folder below, or click Do it for me.")
        .missing("The folder button is to the right of the PREPARED title.")
        .path("converter/models")
        .on_state("converter.readme_listed")
        .wait_state("converter.idle")
        .request("converter.list", "folder");
    readme_step(t, "A folder takes every file",
                "Adding a folder adds every file in it, including files that are not models. Check the list and remove "
                "what does not belong.")
        .open("report.show", "models/essentials")
        .target("converter.prepared.list")
        .missing("The list is on the left, below the filter.");
    list_step(t, "Select a model",
              "The model you select appears in the middle and is filled in as the \"Source\" on the right.")
        .open("report.show", "models/essentials")
        .target("converter.prepared.row.barrel.mdl")
        .focus("converter.panel.stage")
        .focus("converter.field.source")
        .action("Click barrel.mdl.")
        .missing("barrel.mdl is in the list on the left. Empty the filter if you cannot see it.")
        .on_state("converter.barrel_source")
        .press("converter.prepared.row.barrel.mdl");
    list_step(t, "Find a model by name", "Type part of a name in \"Filter\" to find a model in a long list.")
        .open("report.show", "models/essentials")
        .target("kit.search.##filter")
        .focus("converter.prepared.list")
        .action("Type barrel in the field.")
        .missing("The Filter field is above the list on the left.")
        .on_state("converter.prepared.filter_barrel")
        .type("kit.search.##filter", "barrel");
    list_step(t, "Clear the filter", "Empty the field to see the whole list again.")
        .open("report.show", "models/essentials")
        .target("kit.search.##filter")
        .focus("converter.prepared.list")
        .action("Delete the text in the field.")
        .missing("The Filter field is above the list on the left.")
        .on_state("converter.prepared.filter_empty")
        .type("kit.search.##filter", "");
    readme_step(t, "Remove the wrong file",
                "Right-click a row and choose \"Remove\", or select it and press Del. The file stays on your disk.")
        .open("report.show", "models/essentials")
        .target("converter.prepared.row.readme.txt")
        .focus("converter.prepared.list")
        .action("Right-click readme.txt and choose Remove.")
        .missing("readme.txt is in the list on the left. Empty the filter if you cannot see it.")
        .on_state("converter.readme_removed")
        .wait_state("converter.idle")
        .request("converter.list", "models");
    list_step(t, "Batch actions", "This button opens more commands for the whole list.")
        .open("report.show", "models/essentials")
        .target("kit.icon_button.manifest-menu")
        .focus("converter.panel.prepared")
        .action("Click the button with the dots.")
        .missing("The button is at the right end of the PREPARED title.")
        .on_state("converter.prepared.menu_shown")
        .request("converter.prepared.menu");
    list_step(t, "Where the results go",
              "\"Folder\" is where the results of a whole list are written. If it is empty, they go to "
              "projects/converted inside RUT. Each model gets its own folder there, so results never mix. \"CPU "
              "workers\" is how many jobs run at the same time, and \"auto\" is a good choice.")
        .open("report.show", "models/essentials")
        .open("converter.prepared.menu")
        .target("converter.prepared.folder")
        .focus("converter.prepared.workers")
        .missing("Click the button with the dots, at the right end of the PREPARED title.");
    list_step(t, "The other commands",
              "\"Clear list\" empties the whole list. \"Convert prepared\" does the same as the button under the list, "
              "and \"Cancel batch\" stops a running list. None of them deletes your source files.")
        .open("report.show", "models/essentials")
        .open("converter.prepared.menu")
        .target("converter.prepared.folder")
        .focus("converter.panel.prepared")
        .missing("Click the button with the dots, at the right end of the PREPARED title.");
    list_step(t, "Save the list",
              "\"Save manifest...\" saves the list, so you can continue later. Drop the saved file here to get the "
              "list back. It remembers where the models are but does not contain the models themselves.")
        .open("report.show", "models/essentials")
        .open("converter.prepared.menu")
        .target("converter.prepared.save")
        .missing("Click the button with the dots, at the right end of the PREPARED title.");
}

// ------------------------------------------------------------------------------------------------ 1 model
RSR_TUTORIAL("converter.model", "converter", "Convert 1 model", "Choose the versions and the output folder, convert, and read the result.")
{
    t.examples("converter");
    t.step("Pick the model",
           "Select tutorial_crate.mdl in the list. For your own work, select your own MDL or RMDL here.")
        .need("converter.crate_listed", "This step needs the practice model in the list.")
        .open("report.show", "models/essentials")
        .target("converter.prepared.row.tutorial_crate.mdl")
        .focus("converter.field.source")
        .action("Click tutorial_crate.mdl.")
        .missing("tutorial_crate.mdl is in the list on the left. Empty the filter if you cannot see it.")
        .on_state("converter.crate_source")
        .press("converter.prepared.row.tutorial_crate.mdl");
    crate_step(t, "Source version",
               "\"Source version\" tells RUT what kind of model it is. \"source\" is for TF|2 and other Source "
               "games. The "
               "\"apex\" choices are for models from later Apex seasons. RUT does not guess this, so choose the one "
               "that "
               "fits your file.")
        .open("report.show", "models/essentials")
        .target("converter.field.source_profile")
        .focus("converter.panel.props")
        .missing("Source version is on the Essentials tab on the right.");
    crate_step(t, "Target version",
               "\"3\" makes the result for Apex Season 3. The other choice is only for animations and rigs. A rig "
               "is the "
               "skeleton that moves a model.")
        .open("report.show", "models/essentials")
        .target("converter.field.target_season")
        .focus("converter.panel.props")
        .missing("Target version is on the Essentials tab on the right.");
    crate_step(t, "Source animation season",
               "You only need this for a loose animation file (.rseq) that does not come with a model. Leave it "
               "empty for "
               "models.")
        .open("report.show", "models/essentials")
        .target("converter.field.input_season")
        .focus("converter.panel.props")
        .missing("Source animation season is on the Essentials tab on the right.");

    crate_step(t, "The output folder",
               "If you choose a folder that exists, RUT makes a new folder inside it, named after your model. If you "
               "leave the field empty, RUT picks a folder for you. This lesson uses the practice folder.")
        .open("report.show", "models/essentials")
        .target("converter.field.output")
        .focus("converter.panel.props")
        .action("Paste the path below into the field, or click Do it for me.")
        .missing("The field is on the Essentials tab on the right.")
        .path("converter/output")
        .on_state("converter.practice_ready")
        .request("converter.set", "output");
    crate_step(t, "Pick the folder in a window",
               "\"Choose output folder...\" in the \"Tools\" menu opens a window where you can pick the folder with "
               "the mouse. Your choice is filled in under \"Output\". Nothing is written yet.")
        .open("report.show", "models/essentials")
        .target("kit.header_menu.Tools")
        .focus("converter.field.output")
        .missing("Tools is at the top of the lane, next to Add.");
    crate_step(t, "Check before you start",
               "Look at \"What will change\". If a line says \"Not set\", fill in that field first. \"Convert\" stays "
               "grey until you do.")
        .open("report.show", "models/essentials")
        .target("converter.changes")
        .focus("kit.header.primary")
        .missing("WHAT WILL CHANGE is below the preview in the middle.");
    t.step("Press Convert",
           "RUT makes the Apex version in the practice folder. This takes a few seconds. Your original file is never "
           "changed. The tutorial does not press this button for you, and you can skip this step.")
        .need("converter.practice_ready", "This step needs the practice model and the practice output folder.")
        .open("report.show", "models/essentials")
        .target("kit.header.primary")
        .focus("converter.status")
        .action("Press Convert model yourself, or press Ctrl and Enter.")
        .missing("Convert model is at the top right of the lane.")
        .on_state("converter.run_finished");
    t.step("Did it work?",
           "The chip at the top shows the result. \"Last run ok\" means the files were made. \"Last run failed\" means "
           "that RUT stopped, and the log holds the reason. Click the chip to open the log.")
        .open("report.show", "models/essentials")
        .target("kit.header.log")
        .focus("converter.panel.stage")
        .action("Click the log chip if the log is not open yet.")
        .missing("The log chip is at the top right of the lane, next to Convert model.")
        .on_state("converter.log_open")
        .request("report.show", "models/log");
    t.step("The files you got",
           "\"Job output\" shows what the run reported and the files it made. The .rmdl is the model, the "
           ".rrig is its skeleton, an .rseq is an animation and the .vg holds the mesh, which is the visible shape.")
        .open("report.show", "models/log")
        .target("converter.panel.log")
        .focus("converter.panel.stage")
        .missing("The log is at the bottom of the middle part.");
    t.step("What comes next",
           "The game cannot load loose files. RePackage packs them into an RPAK, the package format of Apex. Open "
           "RePackage from the module list when you are ready.")
        .open("report.show", "models/log")
        .target("converter.panel.log")
        .missing("The log is at the bottom of the middle part.");
}
RSR_TUTORIAL_LESSON("converter.crate_listed", "Add the practice model")
{
    t.step("Add the practice model",
           "This part uses a small crate model that RUT built for the tutorial. Your own list comes back when the "
           "tutorial ends.")
        .open("report.show", "models/essentials")
        .target("converter.panel.prepared")
        .action("Click Do it for me, or drag the file below onto the list.")
        .missing("The PREPARED list is the left side of the Models lane.")
        .path("converter/tutorial_crate.mdl")
        .on_state("converter.crate_listed")
        .wait_state("converter.idle")
        .request("converter.list", "crate");
}

// ------------------------------------------------------------------------------------------------ options
RSR_TUTORIAL("converter.options", "converter", "Options and the command line", "Change an option, see the effect and undo it.")
{
    t.examples("converter");
    crate_step(t, "Open Options",
               "Each heading on this tab holds the options for 1 topic. Click a heading to open it. You rarely need "
               "these options.")
        .open("report.show", "models/essentials")
        .target("kit.proptab.catalog-props.Options")
        .focus("converter.panel.props")
        .action("Click the Options tab.")
        .missing("The tabs are along the edge of the right side.")
        .on_state("converter.tab_options")
        .press("kit.proptab.catalog-props.Options");
    crate_step(t, "Collision",
               "Collision is the invisible shape that players and objects bump into. \"Preserve compatible physics\" "
               "keeps it when RUT can prove that it works in Season 3. \"Omit physics\" leaves it out, so you can walk "
               "through the model.")
        .open("report.show", "models/options")
        .target("kit.section.Physics & collision")
        .focus("converter.panel.props")
        .action("Click Physics & collision to open it.")
        .missing("The heading is on the Options tab on the right. Scroll down there if you cannot see it.")
        .on_state("converter.physics_open")
        .request("report.show", "models/section/Physics & collision");
    crate_step(t, "Change an option", "Turn on \"Omit physics\" and watch the middle of the page.")
        .open("report.show", "models/section/Physics & collision")
        .target("converter.field.omit_physics")
        .focus("converter.changes")
        .action("Click On next to Omit physics.")
        .missing("Omit physics is on the Options tab, under Physics & collision.")
        .on_state("converter.physics_omitted")
        .request("converter.set", "omit_physics/true");
    crate_step(t, "See the change",
               "The option now appears in \"What will change\", and the \"Options\" tab shows how many options you "
               "changed. This makes it easy to find a setting you forgot.")
        .open("report.show", "models/options")
        .target("converter.changes")
        .focus("kit.proptab.catalog-props.Options")
        .missing("WHAT WILL CHANGE is below the preview in the middle.");
    crate_step(t, "Undo it", "Set the option back, and its line disappears from the middle.")
        .open("report.show", "models/section/Physics & collision")
        .target("converter.field.omit_physics")
        .focus("converter.changes")
        .action("Click Off next to Omit physics.")
        .missing("Omit physics is on the Options tab, under Physics & collision.")
        .on_state("converter.physics_kept")
        .request("converter.set", "omit_physics/false");
    crate_step(t, "Inspect without converting",
               "\"Inspect\" only reads a model and tells you what it contains, such as its materials. It is a good "
               "first step with an unknown model.")
        .open("report.show", "models/section/Validation & inspection")
        .target("converter.field.inspect")
        .focus("converter.panel.props")
        .missing("Inspect is on the Options tab, under Validation & inspection.");
    crate_step(t, "The command line",
               "This tab shows the text command RUT will run. You can also open it with \"Show command line\" in the "
               "\"Tools\" menu.")
        .open("report.show", "models/options")
        .target("kit.proptab.catalog-props.Command line")
        .focus("converter.panel.props")
        .action("Click the Command line tab.")
        .missing("The tabs are along the edge of the right side.")
        .on_state("converter.tab_command")
        .press("kit.proptab.catalog-props.Command line");
    crate_step(t, "Copy the command",
               "The button next to \"COMMAND LINE\" copies the text. Use it in a script, or send it to someone who is "
               "helping you.")
        .open("report.show", "models/command")
        .target("converter.command")
        .focus("converter.panel.props")
        .missing("COMMAND LINE is at the top of the Command line tab on the right.");
    crate_step(t, "Additional arguments",
               "This field adds your own text to the command. Leave it empty unless someone gave you an exact option "
               "to type in.")
        .open("report.show", "models/command")
        .target("converter.extra_arguments")
        .focus("converter.panel.props")
        .missing("ADDITIONAL ARGUMENTS is on the Command line tab on the right.");
    crate_step(t, "Back to the start", "You now know where every setting is.")
        .open("report.show", "models/command")
        .target("kit.proptab.catalog-props.Essentials")
        .focus("converter.panel.props")
        .action("Click the Essentials tab.")
        .missing("The tabs are along the edge of the right side.")
        .on_state("converter.tab_essentials")
        .press("kit.proptab.catalog-props.Essentials");
}

// ------------------------------------------------------------------------------------------------ whole list
RSR_TUTORIAL("converter.batch", "converter", "Convert a whole list", "Run a list, watch it, fix what failed and load a saved list.")
{
    t.examples("converter");
    list_step(t, "1 set of options for all",
              "When you convert a list, every model uses the options you set on the right. Put models that need "
              "different "
              "options in separate lists.")
        .open("report.show", "models/essentials")
        .target("converter.panel.props")
        .focus("converter.prepared.list")
        .missing("The settings are the right side of the Models lane.");
    list_step(t, "Turn off look-only options",
              "Options that only plan, check or inspect do not work with a list. If 1 of them is on, RUT stops and "
              "tells you.")
        .open("report.show", "models/essentials")
        .target("converter.changes")
        .focus("converter.panel.props")
        .missing("WHAT WILL CHANGE is below the preview in the middle.");
    list_step(t, "Set the output folder",
              "\"Folder\" is where the results of a list go. This lesson uses the practice folder. For your own list, "
              "choose a folder of your own.")
        .open("report.show", "models/essentials")
        .open("converter.prepared.menu")
        .target("converter.prepared.folder")
        .action("Paste the path below into Folder, or click Do it for me.")
        .missing("Click the button with the dots, at the right end of the PREPARED title.")
        .path("converter/output")
        .on_state("converter.list_ready")
        .request("converter.set", "list_folder");
    t.step("Convert the list",
           "\"Convert 2 assets\" starts every model that is not converted yet. Each row changes from \"Prepared\" to "
           "\"Queued\", then \"Converting\" and finally \"Converted\". The tutorial does not press this button for you.")
        .need("converter.list_ready", "This step needs the practice models and the practice output folder.")
        .open("report.show", "models/essentials")
        .target("converter.prepared.convert")
        .focus("converter.prepared.list")
        .action("Press Convert 2 assets and wait until both rows say Converted.")
        .missing("The button is under the list on the left.")
        .on_state("converter.list_finished");
    list_step(t, "Stop a run",
              "During a run, the button changes to \"Cancel batch\", which stops it. Models that are already finished "
              "stay finished. The others are marked \"Failed\", and you can run them again.")
        .open("report.show", "models/essentials")
        .target("converter.prepared.convert")
        .focus("converter.prepared.list")
        .missing("The button is under the list on the left.");
    t.step("Convert a finished model again",
           "If you change a setting, \"Prepare again\" puts a finished model back to \"Prepared\", so it is converted "
           "again in the next run.")
        .need("converter.finished_model", "This step needs a practice model that is converted.")
        .open("report.show", "models/essentials")
        .target("converter.prepared.row.crate.mdl")
        .focus("converter.prepared.list")
        .action("Right-click crate.mdl and choose Prepare again.")
        .missing("crate.mdl is in the list on the left. Empty the filter if you cannot see it.")
        .on_state("converter.crate_prepared")
        .wait_state("converter.idle")
        .request("converter.list", "again");
    t.step("Add a file that fails",
           "The next steps show a failure. broken_model.mdl is not a real model. RUT made it to fail on purpose.")
        .need("converter.idle", "RUT is still working on a job. Wait until it is finished.")
        .open("report.show", "models/essentials")
        .target("converter.panel.prepared")
        .action("Drag the file below onto the list, or click Do it for me.")
        .missing("The PREPARED list is the left side of the Models lane.")
        .path("converter/broken/broken_model.mdl")
        .on_state("converter.broken_listed")
        .wait_state("converter.idle")
        .request("converter.list", "broken");
    t.step("Convert it",
           "The run starts as usual, but this row ends as \"Failed\". Other models in the same list still finish.")
        .need("converter.broken_ready", "This step needs the broken file and the practice output folder.")
        .open("report.show", "models/essentials")
        .target("converter.prepared.convert")
        .focus("converter.prepared.list")
        .action("Press the Convert button and wait until the row says Failed.")
        .missing("The button is under the list on the left.")
        .on_state("converter.broken_failed");
    t.step("Fix what failed",
           "Failed models move to \"NEEDS ATTENTION\". Read the log, fix the cause and start again. Only the models "
           "that are not finished run again. Here, the fix is to remove the file.")
        .need("converter.broken_failed", "This step needs the broken file after a failed run.")
        .open("report.show", "models/log")
        .target("converter.prepared.list")
        .focus("converter.panel.log")
        .missing("The list is on the left, below the filter.");
    t.step("Load a saved list",
           "Drop a saved list file onto \"Drop files or folders\" to add the models it names again. This step loads a "
           "practice list.")
        .need("converter.idle", "RUT is still working on a job. Wait until it is finished.")
        .open("report.show", "models/essentials")
        .open("converter.list", "empty")
        .target("converter.prepared.drop")
        .focus("converter.prepared.list")
        .action("Drag the file below onto the area, or click Do it for me.")
        .missing("The area is under the list on the left.")
        .path("converter/tutorial_list.json")
        .on_state("converter.models_listed")
        .wait_state("converter.idle")
        .request("converter.list", "saved");
}

// ------------------------------------------------------------------------------------------------ logs
RSR_TUTORIAL("converter.logs", "converter", "Logs and failed runs", "Find the reason when a conversion does not work.")
{
    t.examples("converter");
    crate_step(t, "Open the log", "The log is the written record of a run.")
        .open("report.show", "models/essentials")
        .target("kit.header.log")
        .focus("converter.panel.stage")
        .action("Click the log chip.")
        .missing("The log chip is at the top right of the lane, next to Convert model.")
        .on_state("converter.log_open")
        .press("kit.header.log");
    crate_step(t, "Read it", "\"Job output\" shows what the runs reported. Start at the bottom, because "
                             "the last error is usually the real cause.")
        .open("report.show", "models/log")
        .target("converter.panel.log")
        .focus("converter.panel.stage")
        .missing("The log is at the bottom of the middle part.");
    crate_step(t, "Common causes",
               "There are 3 common causes: the \"Source version\" does not fit the file, a file that belongs to the "
               "model is missing, or the model has collision that cannot be kept. For the last one, turn on \"Omit "
               "physics\".")
        .open("report.show", "models/log")
        .target("converter.panel.props")
        .focus("converter.panel.log")
        .missing("The settings are the right side of the Models lane.");
    crate_step(t, "Stop a job",
               "The square button in this row stops the running job and clears the waiting jobs. \"Cancel job\" in the "
               "\"Tools\" menu does the same.")
        .open("report.show", "models/log")
        .target("converter.status")
        .focus("kit.header_menu.Tools")
        .missing("The status row is at the bottom of the lane.");
    crate_step(t, "Save or clear the log",
               "\"Save log...\" in the \"Tools\" menu writes the log to a file that you can send to someone. "
               "\"Clear log\" "
               "empties it on screen. \"Job output\" shows or hides it.")
        .open("report.show", "models/log")
        .target("kit.header_menu.Tools")
        .focus("converter.panel.log")
        .missing("Tools is at the top of the lane, next to Add.");
}
} // namespace
