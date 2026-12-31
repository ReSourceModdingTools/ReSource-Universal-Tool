// RePort tutorials. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/report.
#include "foundation/core.hpp"
#include "foundation/ui_tutorial.hpp"
#include <algorithm>
#include <exception>
#include <fstream>
#include <string>

namespace rsr::tutorial_examples
{
// Defined in tut_converter.cpp: builds a practice model with ReMDL.
bool build_model(const std::string &name, const std::filesystem::path &out, std::string &error);
} // namespace rsr::tutorial_examples

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

// A step that works on the practice picture.
Step tile_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("report.tile_ready", "This step needs the practice picture in the queue.");
}
// A step that works on the practice folder with its 3 files.
Step folder_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("report.folder_listed", "This step needs the practice folder in the queue.");
}
// A step that needs the practice text file that cannot be ported.
Step notes_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("report.notes_listed", "This step needs the practice file notes.txt in the queue.");
}
// A step that works on the practice model whose material is missing.
Step missing_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("report.missing_listed", "This step needs the practice model with its material "
                                                             "missing.");
}
Step material_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("report.materials.staged", "This step needs the practice material in the list.");
}
Step material_batch_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("report.materials.batch_loaded", "This step needs the practice batch.");
}
Step shader_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("report.shaders.batch_loaded", "This step needs the practice job list.");
}

bool make_material_batch(const std::filesystem::path &out, std::string &error)
{
    try
    {
        auto source = rsr::path_text(rsr::ui::tutorial::example("report/queue/materials/tutorial/tutorial_tile.vmt"));
        std::replace(source.begin(), source.end(), '\\', '/');
        std::ofstream file(out, std::ios::binary | std::ios::trunc);
        file << ("{\"schema\":\"resource-material-batch-v1\",\"materials\":[{\"id\":\"tile_a\",\"source\":\"" +
                            source + "\",\"material\":\"tutorial_tile\"}]}\n");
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
RSR_TUTORIAL_EXAMPLE("report/lists/material_batch.json", make_material_batch);

// The same crate twice: alone, so its material is missing, and inside a complete export folder.
bool make_crate(const std::filesystem::path &out, std::string &error)
{
    return rsr::tutorial_examples::build_model("crate", out, error);
}
RSR_TUTORIAL_EXAMPLE("report_models/missing/models/props/crate.mdl", make_crate);
RSR_TUTORIAL_EXAMPLE("report_models/export/models/props/crate.mdl", make_crate);

// ------------------------------------------------------------------------------------------------ lessons
RSR_TUTORIAL_LESSON("report.tile_ready", "Add the practice picture")
{
    t.step("Add the practice picture",
           "This part uses a small picture that RUT made for the tutorial. Your own queue comes back when the tutorial "
           "ends.")
        .open("report.show", "packages/asset")
        .target("report.panel.queue")
        .action("Click Do it for me, or drag the file below onto the queue.")
        .missing("The queue is the left side of the Packages lane.")
        .path("report/queue/materials/tutorial/tutorial_tile.vtf")
        .on_state("report.tile_ready")
        .request("report.queue", "picture");
}
RSR_TUTORIAL_LESSON("report.folder_listed", "Add the practice folder")
{
    t.step("Add the practice folder",
           "This part uses a small folder that RUT made for the tutorial. Your own queue comes back when the tutorial "
           "ends.")
        .open("report.show", "packages/asset")
        .target("report.panel.queue")
        .action("Click Do it for me, or drag the folder below onto the queue.")
        .missing("The queue is the left side of the Packages lane.")
        .path("report/queue")
        .on_state("report.folder_listed")
        .request("report.queue", "folder");
}
RSR_TUTORIAL_LESSON("report.notes_listed", "Add the practice folder again")
{
    t.step("Add the practice folder again",
           "This part needs the practice text file notes.txt, which is inside the practice folder.")
        .open("report.show", "packages/asset")
        .target("report.panel.queue")
        .action("Click Do it for me, or drag the folder below onto the queue.")
        .missing("The queue is the left side of the Packages lane.")
        .path("report/queue")
        .on_state("report.notes_listed")
        .request("report.queue", "folder");
}
RSR_TUTORIAL_LESSON("report.missing_listed", "Add a model without its material")
{
    t.step("Add a model without its material",
           "This part uses a small crate model that RUT built for the tutorial. Its folder does not contain the "
           "crate's material, so RePort reports a missing part. Your own queue comes back when the tutorial ends.")
        .open("report.show", "packages/deps")
        .target("report.panel.queue")
        .action("Click Do it for me, or drag the folder below onto the queue.")
        .missing("The queue is the left side of the Packages lane.")
        .path("report_models/missing")
        .on_state("report.missing_listed")
        .request("report.queue", "missing");
}
RSR_TUTORIAL_LESSON("report.practice_ready", "Set up the practice port")
{
    t.step("Set up the practice port",
           "The port needs a package name and an output folder. This lesson uses the name tutorial_port and the "
           "practice output folder, and turns Pack RPAK off.")
        .need("report.tile_ready", "This step needs the practice picture in the queue.")
        .open("report.show", "packages/output")
        .target("report.output.folder")
        .focus("report.output.name")
        .action("Click Do it for me.")
        .missing("The settings are on the Output tab on the right.")
        .on_state("report.practice_ready")
        .request("report.set", "practice");
}
RSR_TUTORIAL_LESSON("report.source_listed", "List a practice package")
{
    t.step("List a practice package",
           "This part uses a very small VPK that RUT made for the tutorial. It holds 1 material and 1 picture. Your "
           "own list comes back when the tutorial ends.")
        .need("report.tile_ready", "This step needs the practice picture in the queue.")
        .open("report.show", "packages/sources")
        .target("report.sources.source")
        .action("Click Do it for me, or click the plus and pick the file below.")
        .missing("Source packages are on the Sources tab on the right.")
        .path("report/packages/tutorial_client_dir.vpk")
        .on_state("report.source_listed")
        .request("report.set", "source/list");
}
RSR_TUTORIAL_LESSON("report.materials.staged", "Add the practice material")
{
    t.step("Add the practice material",
           "This part uses a small material that RUT made for the tutorial. Your own list comes back when the tutorial "
           "ends.")
        .open("report.show", "materials/convert")
        .target("report.materials.queue")
        .action("Click Do it for me, or drag the file below onto the list.")
        .missing("The list is the left side of the Materials lane.")
        .path("report/queue/materials/tutorial/tutorial_tile.vmt")
        .on_state("report.materials.staged")
        .wait_state("report.materials.idle")
        .request("report.materials", "stage");
}
RSR_TUTORIAL_LESSON("report.materials.batch_loaded", "Open the practice batch")
{
    t.step("Open the practice batch", "This part uses a small batch that RUT made for the tutorial.")
        .open("report.show", "materials/batch")
        .target("kit.button.Open")
        .action("Click Do it for me, or click Open and pick the file below.")
        .missing("Open is at the top of the Batch page on the right.")
        .path("report/lists/material_batch.json")
        .on_state("report.materials.batch_loaded")
        .wait_state("report.materials.idle")
        .request("report.materials", "batch");
}
RSR_TUTORIAL_LESSON("report.shaders.batch_loaded", "Open the practice jobs")
{
    t.step("Open the practice jobs",
           "This part uses a list of 2 practice jobs. Your own jobs come back when the tutorial ends.")
        .open("report.show", "shaders/jobs")
        .target("report.shaders.open_batch")
        .focus("report.shaders.shelf")
        .action("Click Do it for me, or click Open batch and pick the file below.")
        .missing("Open batch is the folder button at the top of the Jobs list on the left.")
        .path("report/lists/shader_batch.json")
        .on_state("report.shaders.batch_loaded")
        .wait_state("report.shaders.idle")
        .request("report.shaders", "batch");
}
RSR_TUTORIAL_LESSON("report.shaders.empty_job", "Add an empty job")
{
    t.step("Add an empty job", "This part needs a job without a source in the list.")
        .need("report.shaders.batch_loaded", "This step needs the practice job list.")
        .open("report.show", "shaders/jobs")
        .target("report.shaders.add")
        .focus("report.shaders.shelf")
        .action("Click Do it for me.")
        .missing("The add area is at the bottom of the Jobs list.")
        .on_state("report.shaders.empty_job")
        .wait_state("report.shaders.idle")
        .request("report.shaders", "add");
}

// ------------------------------------------------------------------------------------------------ Packages lane
RSR_TUTORIAL("report.start", "report", "Start here", "What RePort does and what each part of the page is for.")
{
    t.examples("report");
    t.step("Welcome to RePort",
           "RePort moves assets from Titanfall 2 (TF|2) to Apex Legends Season 3. An asset is 1 piece of a game, such "
           "as a 3D model, a picture or a sound effect. The 2 games store assets differently, so a TF|2 file does not "
           "work in Apex until it is converted. RePort converts it and checks the result.")
        .open("report.show", "packages/asset")
        .target("shell.ribbon.report")
        .missing("RePort is in the module bar at the top.")
        .sharp();
    t.step("The 4 lanes",
           "These 4 buttons are called lanes, and each lane does 1 kind of job. \"Packages\" ports a mixed list of "
           "assets together, and is the best start when you are not sure. \"Models\" converts 3D models with full "
           "control. \"Materials\" converts surface descriptions. \"Shaders\" converts the programs that run on the "
           "graphics card to draw those surfaces.")
        .open("report.show", "packages/asset")
        .target("report.lanes")
        .action("Click Materials and watch the page change.")
        .missing("The lanes are at the top of the page, next to the RePort title.")
        .on_state("report.lane.materials")
        .press("kit.segment.##report-lanes.Materials");
    t.step("Back to Packages", "RePort remembers the lane you used last and opens it next time.")
        .open("report.show", "materials/convert")
        .target("report.lanes")
        .action("Click Packages to go back.")
        .missing("The lanes are at the top of the page, next to the RePort title.")
        .on_state("report.lane.packages")
        .press("kit.segment.##report-lanes.Packages");
    t.step("The queue",
           "The \"Queue\" on the left is the list of assets you want to port. RePort never changes these files on your "
           "disk. Removing a row only takes it off the list and does not delete the file.")
        .open("report.show", "packages/asset")
        .target("report.panel.queue")
        .missing("The queue is the left side of the Packages lane.");
    t.step("Add a practice file",
           "Drag files or folders onto this area, or click it to pick files. RUT made a small practice picture for "
           "you, called tutorial_tile.vtf. VTF is the texture format of the Source engine. Your own queue is put aside "
           "and comes back when the tutorial ends.")
        .need("report.idle", "RePort is still working on a job. Wait until it is finished.")
        .open("report.show", "packages/asset")
        .open("report.queue", "empty")
        .target("report.drop_empty")
        .focus("report.panel.queue")
        .action("Drag the file below onto the area, or click Do it for me.")
        .missing("The drop area is in the middle of the page while the queue is empty.")
        .path("report/queue/materials/tutorial/tutorial_tile.vtf")
        .on_state("report.tile_ready")
        .request("report.queue", "picture");
    tile_step(t, "RePort inspects it",
              "RePort opened the file to check what it is and whether it can be ported. This check only reads the "
              "file. \"Ready\" on the row means RePort knows how to convert it.")
        .open("report.show", "packages/asset")
        .target("report.row.tutorial_tile.vtf")
        .focus("report.panel.list")
        .missing("The row is in the queue on the left. Click All above the list if you cannot see it.");
    tile_step(t, "The preview",
              "The middle shows the asset you selected. The left label shows the format it comes from. The right label "
              "shows what it becomes: \"Apex Season 3\" with \"RPAK v8\". An RPAK is the package file Apex loads its "
              "assets from, and v8 is the version Season 3 uses.")
        .open("report.show", "packages/asset")
        .target("report.panel.preview")
        .missing("The preview is in the middle of the page.");
    tile_step(t, "The facts",
           "The \"Asset\" tab lists the facts about the selected asset. The line under the name says whether RePort can "
           "port it. \"Source\" and \"Target\" are the old and new formats, \"Conversion\" is what RePort will do, "
           "and \"Size\" and \"From\" describe the file.")
        .open("report.show", "packages/asset")
        .target("report.asset.facts")
        .focus("report.panel.props")
        .missing("The facts are at the top of the Asset tab on the right.");
    tile_step(t, "What it depends on",
              "Many assets need others. A model needs materials, and a material needs pictures. \"Dependencies\" shows "
              "these links, so nothing is left behind.")
        .open("report.show", "packages/deps")
        .target("report.panel.lower")
        .missing("Dependencies is below the preview.");
    tile_step(t, "Uses and texture",
           "The same tab shows the asset's picture under \"Texture\" and every part it needs under \"Uses\". A red "
           "card is a missing part. Click it to locate the file.")
        .open("report.show", "packages/asset")
        .target("report.panel.props")
        .missing("The cards are on the Asset tab on the right. Scroll down there if you cannot see them.");
    tile_step(t, "The port plan",
           "\"Port plan\" repeats the package name, folder and settings that will be used for this asset. The pencil "
           "next to the title opens the settings.")
        .open("report.show", "packages/asset")
        .target("report.asset.plan")
        .focus("report.panel.props")
        .missing("Port plan is at the end of the Asset tab on the right.");
    tile_step(t, "The 5 tabs",
              "The right side has 5 tabs. \"Asset\" describes the selected asset. \"Port settings\" controls how "
              "things are converted, and \"Output\" sets where the result goes. \"Sources\" lists the game packages "
              "RePort may search, and \"History\" shows what happened in earlier runs.")
        .open("report.show", "packages/asset")
        .target("kit.proptab.report-props.Port settings")
        .focus("report.panel.props")
        .action("Click the Port settings tab.")
        .missing("The tabs are along the edge of the right side.")
        .on_state("report.tab_settings")
        .press("kit.proptab.report-props.Port settings");
    tile_step(t, "The log",
              "The log is a written record of what RePort did. When something fails, look here for the reason.")
        .open("report.show", "packages/deps")
        .target("kit.header.log")
        .focus("report.panel.lower")
        .action("Click Log to open it.")
        .missing("The Log button is at the top right, next to the Port button.")
        .on_state("report.log_open")
        .press("kit.header.log");
    tile_step(t, "The Port button",
              "This button starts the port. It stays grey until every row is \"Ready\" and a package name and output "
              "folder are set. Rest the mouse on it to read what is still missing. Do not press it yet.")
        .open("report.show", "packages/deps")
        .target("kit.header.primary")
        .missing("The Port button is at the top right of the page.");
    t.step("You know the layout",
           "Work from left to right: add assets, look at them, choose the settings, then port. The next tutorials go "
           "through this with practice files.")
        .open("report.show", "packages/asset")
        .sharp();
}

RSR_TUTORIAL("report.queue", "report", "Build and tidy a queue", "Add a folder, find rows, and remove what cannot be ported.")
{
    t.examples("report");
    t.step("Add a whole folder",
           "When the queue is empty, the middle of the page has the buttons \"Add files\", "
           "\"Add folder\" and \"Assets saved by ReSearch\". They do the same as the \"Add\" menu. When you add a folder, RePort "
           "also looks in every folder inside it. Your own queue is put aside and comes back when the tutorial ends.")
        .need("report.idle", "RePort is still working on a job. Wait until it is finished.")
        .open("report.show", "packages/asset")
        .open("report.queue", "empty")
        .target("kit.header_menu.Add")
        .focus("report.panel.queue")
        .action("Click Add, then Folder..., and pick the folder below, or click Do it for me. Files... in the same "
                "menu picks single files.")
        .missing("Add is at the top of the page, next to the lanes.")
        .path("report/queue")
        .on_state("report.folder_listed")
        .request("report.queue", "folder");
    notes_step(t, "Ready and needs attention",
               "Assets under \"Ready\" can be ported. Those under \"Needs attention\" have a problem you must fix, or "
               "must be removed. The practice folder holds a text file on purpose. RePort cannot port text, so it is "
               "listed here.")
        .open("report.show", "packages/asset")
        .target("report.panel.list")
        .missing("The list is on the left, below the filter.");
    notes_step(t, "Show only the problems",
               "This chip counts the rows that need attention. Click it to show only those rows, which helps when a "
               "folder holds hundreds of files.")
        .open("report.show", "packages/asset")
        .target("report.filter.attention")
        .focus("report.panel.list")
        .action("Click the chip that counts what needs attention.")
        .missing("The chip is above the list on the left.")
        .on_state("report.showing_attention")
        .press("report.filter.attention");
    folder_step(t, "Show everything again", "\"All\" shows the whole list again.")
        .open("report.show", "packages/asset")
        .target("report.filter.all")
        .focus("report.panel.list")
        .action("Click All.")
        .missing("All is above the list on the left.")
        .on_state("report.showing_all")
        .press("report.filter.all");
    folder_step(t, "Find by name",
                "Type part of a name in \"Filter\" to show only the matching rows. The others are still in the queue.")
        .open("report.show", "packages/asset")
        .target("kit.search.##filter")
        .focus("report.panel.list")
        .action("Type tile in the field.")
        .missing("The Filter field is at the top of the queue.")
        .on_state("report.filter_tile")
        .type("kit.search.##filter", "tile");
    folder_step(t, "Clear the filter",
                "Empty the field to see every row again. If a file seems to be gone, check the filter first.")
        .open("report.show", "packages/asset")
        .target("kit.search.##filter")
        .focus("report.panel.list")
        .action("Delete the text in the field.")
        .missing("The Filter field is at the top of the queue.")
        .on_state("report.filter_empty")
        .type("kit.search.##filter", "");
    notes_step(t, "Read why a row failed",
               "The practice text file cannot be converted. Select it to see the reason on the \"Asset\" tab on the "
               "right.")
        .open("report.show", "packages/asset")
        .target("report.row.notes.txt")
        .focus("report.panel.props")
        .action("Click notes.txt in the list.")
        .missing("notes.txt is in the queue on the left, under Needs attention. Empty the filter if you cannot see it.")
        .on_state("report.notes_focused")
        .press("report.row.notes.txt");
    notes_step(t, "Remove it from the queue",
               "A single row that is not ready blocks the whole port. Right-click the row and choose \"Remove from "
               "queue\", or select it and press Del. The file stays on your disk.")
        .open("report.show", "packages/asset")
        .target("report.row.notes.txt")
        .focus("report.panel.list")
        .action("Remove notes.txt from the queue.")
        .missing("notes.txt is in the queue on the left, under Needs attention.")
        .on_state("report.notes_removed")
        .press("report.row.notes.txt")
        .press("kit.header_menu.Queue")
        .press("report.menu.remove_selected");
    folder_step(t, "Select several rows",
                "Hold Ctrl and click to select more than 1 row. In the \"Select\" menu, \"All\" selects every row, "
                "\"None\" clears the selection, \"Invert\" swaps selected and unselected rows, and \"Needs attention\" "
                "selects the rows with a problem.")
        .open("report.show", "packages/asset")
        .target("kit.header_menu.Select")
        .focus("report.panel.list")
        .action("Click Select, then All.")
        .missing("Select is at the top of the page, next to Queue.")
        .on_state("report.all_selected")
        .press("kit.header_menu.Select")
        .press("report.menu.select_all");
    folder_step(t, "Check again after a change",
                "If you edit or replace a file, use \"Check again\" to make RePort read every file again. \"Clear\" in "
                "the same menu empties the queue, and \"Bring back removed assets\" undoes the last removal.")
        .open("report.show", "packages/asset")
        .target("kit.header_menu.Queue")
        .focus("report.panel.queue")
        .action("Click Queue, then Check again.")
        .missing("Queue is at the top of the page, next to Add.")
        .on_state("report.inspected")
        .press("kit.header_menu.Queue")
        .press("report.menu.reinspect");
}

RSR_TUTORIAL("report.dependencies", "report", "Fix missing dependencies", "Find the parts an asset needs and add them.")
{
    t.examples("report");
    t.examples("report_models");
    missing_step(t, "What a dependency is",
                 "A dependency is something an asset needs in order to work. If RePort cannot find a material that a "
                 "model uses, the model could look wrong or fail to load in the game. RePort leaves that asset "
                 "out and still ports the others.")
        .open("report.show", "packages/deps")
        .target("report.panel.lower")
        .missing("Dependencies is below the preview.");
    missing_step(t, "Spot the missing part",
                 "The red chip counts the missing parts. In the picture below it, each missing part has its own box "
                 "with a \"Locate\" button. The full name on the box is the file you need to find.")
        .open("report.show", "packages/deps")
        .target("report.panel.graph")
        .focus("report.panel.lower")
        .missing("The picture is under Dependencies, below the preview.");
    missing_step(t, "Graph or strip",
                 "\"Graph\" draws the links as a picture. \"Strip\" shows the same parts as a row of cards, which is "
                 "easier to read when there are many.")
        .open("report.show", "packages/deps")
        .target("kit.segment.dep-mode.Strip")
        .focus("report.panel.lower")
        .action("Click Strip.")
        .missing("Graph and Strip are to the right of the Dependencies title.")
        .on_state("report.strip_view")
        .press("kit.segment.dep-mode.Strip");
    missing_step(t, "Locate files or a folder",
           "\"Locate...\" next to a missing file lets you pick that file. \"Locate folder\" adds a whole folder, which is better when "
           "many parts are missing. Whatever you pick joins the queue, and RePort checks again.")
        .open("report.show", "packages/asset")
        .target("report.locate_folder")
        .focus("report.panel.props")
        .missing("Both buttons are on the Asset tab on the right while an asset with a missing part is "
           "selected.");
    missing_step(t, "The same in the menu",
           "\"Locate missing files...\" and \"Locate a folder of missing files...\" in the \"Queue\" menu do the same. The L "
           "key is a shortcut for the first one.")
        .open("report.show", "packages/deps")
        .target("kit.header_menu.Queue")
        .focus("report.panel.queue")
        .missing("Queue is at the top of the page, next to Add.");
    missing_step(t, "The missing list",
                 "\"Missing in the whole queue\" lists the missing parts of every asset in 1 place. Press L in the queue to "
                 "locate files quickly.")
        .open("report.show", "packages/strip")
        .target("report.missing_list")
        .focus("report.panel.lower")
        .missing("The list is at the bottom of the area below the preview. Scroll down in that area to see it.");
    missing_step(t, "Give up on an asset",
                 "If you do not have a missing part, remove the asset that needs it. \"Remove assets with missing files\" removes every "
                 "asset with a missing part at once. No file is deleted.")
        .open("report.show", "packages/deps")
        .target("kit.header_menu.Queue")
        .focus("report.panel.queue")
        .action("Click Queue, then Remove assets with missing files.")
        .missing("Queue is at the top of the page, next to Add.")
        .on_state("report.missing_removed")
        .press("kit.header_menu.Queue")
        .press("report.menu.remove_missing");
    t.step("Add the complete folder",
           "RePort looks for the parts of a model inside the folder you exported it to. In that folder, the models "
           "folder and the materials folder must sit next to each other. This practice folder is complete, so the "
           "crate finds its material.")
        .need("report.idle", "RePort is still working on a job. Wait until it is finished.")
        .open("report.show", "packages/deps")
        .target("report.panel.queue")
        .focus("report.panel.lower")
        .action("Click Do it for me. For your own model, drag the whole export folder onto the queue.")
        .missing("The queue is the left side of the Packages lane.")
        .path("report_models/export")
        .on_state("report.missing_fixed")
        .request("report.queue", "complete");
    t.step("When a part is missing during a port",
           "A part can also turn out to be missing while a port runs. The Asset tab then shows "
           "\"The last port missed files\" with the places RePort looked in. \"Remove assets with missing files\" "
           "takes those assets out of the queue. This only happens with real game assets, so it is only explained here.")
        .open("report.show", "packages/asset")
        .target("report.panel.props")
        .missing("The Asset tab is on the right.");
    t.step("Packages can fill the gaps",
           "You can also give RePort the game packages your assets came from. During the port, it reads missing "
           "materials from them. You set this on the \"Sources\" tab, which has its own tutorial.")
        .open("report.show", "packages/asset")
        .target("kit.proptab.report-props.Sources")
        .focus("report.panel.props")
        .action("Click the Sources tab.")
        .missing("The tabs are along the edge of the right side.")
        .on_state("report.tab_sources")
        .press("kit.proptab.report-props.Sources");
}

RSR_TUTORIAL("report.settings", "report", "Choose how things are converted", "What each port setting does and when to change it.")
{
    t.examples("report");
    tile_step(t, "Open the settings",
              "\"Port settings\" apply to every asset in the queue. The default values suit most ports.")
        .open("report.show", "packages/asset")
        .target("kit.proptab.report-props.Port settings")
        .focus("report.panel.props")
        .action("Click the Port settings tab.")
        .missing("The tabs are along the edge of the right side.")
        .on_state("report.tab_settings")
        .press("kit.proptab.report-props.Port settings");
    tile_step(t, "Target", "This is the game version you port to. \"Apex Season 3\" is currently the only choice.")
        .open("report.show", "packages/settings")
        .target("report.settings.target")
        .focus("report.panel.props")
        .missing("Target is on the Port settings tab on the right.");
    tile_step(t, "Materials: Compatible or Strict",
              "A material tells the game how a surface looks, including its colour, shine and bumps. \"Compatible\" "
              "converts what it recognises and tells you where the result is only a close match. \"Strict\" refuses "
              "anything it cannot keep exactly. RePort checks the queue again after the change.")
        .open("report.show", "packages/settings")
        .target("kit.segment.policy.Strict")
        .focus("report.panel.props")
        .action("Click Strict.")
        .missing("Materials is on the Port settings tab on the right.")
        .on_state("report.policy_strict")
        .press("kit.segment.policy.Strict");
    tile_step(t, "Back to Compatible",
              "Use \"Compatible\" for your first ports. Use \"Strict\" when the look must not change at all.")
        .open("report.show", "packages/settings")
        .target("kit.segment.policy.Compatible")
        .focus("report.panel.props")
        .action("Click Compatible.")
        .missing("Materials is on the Port settings tab on the right.")
        .on_state("report.policy_compatible")
        .press("kit.segment.policy.Compatible");
    tile_step(t, "Physics: Leave out or Keep",
              "Physics is the invisible shape that players and bullets hit. \"Leave out\" makes a visual-only port, so you "
              "can see the model but it has no collision. \"Keep\" keeps the collision if RePort can prove that it "
              "is compatible. If it cannot, the model is refused.")
        .open("report.show", "packages/settings")
        .target("report.settings.physics")
        .focus("report.panel.props")
        .missing("Physics is on the Port settings tab on the right.");
    tile_step(t, "Share files",
              "Many models share the same pictures. With \"Share files\" on, shared parts are converted once instead "
              "of many times, which saves time and space. Leave it on.")
        .open("report.show", "packages/settings")
        .target("report.settings.deduplicate")
        .focus("report.panel.props")
        .missing("Share files is on the Port settings tab on the right.");
    tile_step(t, "More options",
              "Models keep their camos. \"Camo list\" is the list of the camouflage patterns. Leave it empty to let "
              "RePort find it in your source packages. In the game the camos need the RePaintCompanion plugin, which "
              "comes with RUT. \"Detailed log\" writes more detail to the log, which is useful when you ask someone "
              "for help.")
        .open("report.show", "packages/settings")
        .target("report.settings.more")
        .focus("report.panel.props")
        .action("Click More options to open them.")
        .missing("More options is below Share files on the Port settings tab.")
        .on_state("report.more_open")
        .request("report.show", "packages/more");
    tile_step(t, "Settings are remembered",
              "The settings decide what can be ported, so RePort checks the queue again after each change. Only "
              "\"Detailed log\" does not need a new check.")
        .open("report.show", "packages/settings")
        .target("report.panel.list")
        .focus("report.panel.props")
        .missing("The list is on the left, below the filter.");
}

RSR_TUTORIAL("report.first_port", "report", "Port your first asset", "Convert 1 practice picture from start to finish.")
{
    t.examples("report");
    t.step("Start clean",
           "This tutorial ports 1 practice picture from start to finish, beginning with an empty queue. Your own queue "
           "comes back when the tutorial ends.")
        .need("report.idle", "RePort is still working on a job. Wait until it is finished.")
        .open("report.show", "packages/asset")
        .open("report.queue", "keep")
        .target("kit.header_menu.Queue")
        .focus("report.panel.queue")
        .action("Click Queue, then Clear.")
        .missing("Queue is at the top of the page, next to Add.")
        .on_state("report.queue_empty")
        .press("kit.header_menu.Queue")
        .press("report.menu.clear");
    t.step("Add the picture", "Add tutorial_tile.vtf from the practice folder.")
        .need("report.idle", "RePort is still working on a job. Wait until it is finished.")
        .open("report.show", "packages/asset")
        .open("report.queue", "empty")
        .target("kit.button.Add files")
        .focus("report.panel.queue")
        .action("Click Add files and pick the file below, or click Do it for me.")
        .missing("Add files is in the middle of the page while the queue is empty.")
        .path("report/queue/materials/tutorial/tutorial_tile.vtf")
        .on_state("report.tile_ready")
        .request("report.queue", "picture");
    tile_step(t, "Check the plan",
              "\"Conversion plan\" says in 1 line what will happen to each asset. Here it is \"Convert VTF\": the TF|2 "
              "picture becomes a DDS file, the texture format that Apex tools use.")
        .open("report.show", "packages/deps")
        .target("report.plan")
        .focus("report.panel.lower")
        .missing("Conversion plan is below Dependencies in the middle. Scroll down there if you cannot see it.");
    tile_step(t, "Open Output", "\"Output\" on this tab sets the name and location of the result.")
        .open("report.show", "packages/asset")
        .target("kit.proptab.report-props.Output")
        .focus("report.panel.props")
        .action("Click the Output tab.")
        .missing("The tabs are along the edge of the right side.")
        .on_state("report.tab_output")
        .press("kit.proptab.report-props.Output");
    tile_step(t, "Name the package",
              "\"Package\" is the name of your port. Use small letters, digits and underscores, without spaces.")
        .open("report.show", "packages/output")
        .target("report.output.name")
        .focus("report.panel.props")
        .action("Type tutorial_port in Package.")
        .missing("Package is on the Output tab on the right.")
        .on_state("report.name_set")
        .type("report.output.name", "tutorial_port");
    tile_step(t, "Choose a folder",
              "\"Folder\" is where the finished files are written. Each port gets a new folder in there. If it is empty, "
              "RUT uses the folder shown in grey. This lesson uses the practice output folder.")
        .open("report.show", "packages/output")
        .target("report.output.folder")
        .focus("report.panel.props")
        .action("Paste the path below into Folder, or click Do it for me.")
        .missing("Folder is on the Output tab on the right.")
        .path("report/output")
        .on_state("report.output_set")
        .request("report.set", "output");
    tile_step(t, "Pack RPAK",
              "The game loads RPAK files, not loose pictures. \"Pack RPAK\" is on at first, so RePort also builds the "
              "RPAK. With it off, you get loose converted files, which you can pack later in the "
              "RePackage module. This lesson turns it off, because a loose picture is easier to look at.")
        .open("report.show", "packages/output")
        .target("report.output.pack")
        .focus("report.panel.props")
        .action("Make sure Pack RPAK is off.")
        .missing("Pack RPAK is on the Output tab on the right.")
        .on_state("report.pack_off")
        .request("report.set", "pack/off");
    t.step("Read the button",
           "The button now says \"Port 1 asset\". It is no longer grey, because the row is ready and the package has "
           "a name.")
        .need("report.practice_ready", "This step needs the practice picture with its name and output folder set.")
        .open("report.show", "packages/output")
        .target("kit.header.primary")
        .focus("report.panel.queue")
        .missing("The Port button is at the top right of the page.");
    t.step("Press Port",
           "The port writes new files to the practice output folder and never changes the practice picture. The "
           "tutorial does not press this button for you. You can also skip this step.")
        .need("report.practice_ready", "This step needs the practice picture with its name and output folder set.")
        .open("report.show", "packages/output")
        .target("kit.header.primary")
        .focus("report.panel.queue")
        .action("Press Port 1 asset yourself.")
        .missing("The Port button is at the top right of the page.")
        .on_state("report.port_done");
    t.step("Look at the result",
           "The row now says \"Converted\". The new picture is in the assets folder inside the practice output folder. "
           "The \"History\" tab shows the run, and \"Open the ported files\" opens its folder. If the run failed, open the log "
           "and read the last lines.")
        .open("report.show", "packages/output")
        .target("kit.proptab.report-props.History")
        .focus("report.panel.list")
        .action("Click the History tab.")
        .missing("The tabs are along the edge of the right side.")
        .on_state("report.tab_history")
        .press("kit.proptab.report-props.History");
}

RSR_TUTORIAL("report.results", "report", "Read results and errors", "Use History and the log to find out what went wrong.")
{
    t.examples("report");
    tile_step(t, "History",
              "Every port is listed here, with the newest at the top. The line above the list tells you what RePort is "
              "doing now, or what to do next.")
        .open("report.show", "packages/history")
        .target("report.history")
        .focus("report.panel.props")
        .missing("The history is on the History tab on the right.");
    tile_step(t, "Open the log", "The log opens in the middle, below the preview.")
        .open("report.show", "packages/history")
        .target("report.history.toggle_log")
        .focus("report.panel.lower")
        .action("Click Show log.")
        .missing("Show log is near the bottom of the History tab.")
        .on_state("report.log_open")
        .press("report.history.toggle_log");
    tile_step(t, "The same buttons here",
           "\"Save log...\" and \"Clear log\" on this tab do the same as the buttons on the log itself, which the next "
           "steps cover.")
        .open("report.show", "packages/history")
        .target("report.history.toggle_log")
        .focus("report.panel.props")
        .missing("The log buttons are near the bottom of the History tab.");
    tile_step(t, "Find the cause",
              "Read the log from the bottom up. The last error line is usually the real cause. The lines above it show "
              "which asset RePort was working on.")
        .open("report.show", "packages/log")
        .target("report.panel.log")
        .focus("report.panel.lower")
        .missing("The log is below the preview.");
    tile_step(t, "Ask for more detail", "With \"Detailed log\" on, the next run writes more detail to the log.")
        .open("report.show", "packages/log")
        .target("report.log.verbose")
        .focus("report.panel.lower")
        .action("Turn on Detailed log.")
        .missing("Detailed log is above the log, below the preview.")
        .on_state("report.verbose_on")
        .request("report.set", "verbose/on");
    tile_step(t, "Save or clear",
              "\"Save...\" writes the log to a text file that you can send to someone. \"Clear\" empties the log on "
              "screen. Neither changes your converted files.")
        .open("report.show", "packages/log")
        .target("report.log.save")
        .focus("report.log.clear")
        .missing("Both are above the log, below the preview.");
    tile_step(t, "Close the log", "\"Dependencies\" and \"Conversion plan\" take the place of the log.")
        .open("report.show", "packages/log")
        .target("report.bench.deps")
        .focus("report.panel.lower")
        .action("Click Dependencies.")
        .missing("Dependencies is next to Log, below the preview.")
        .on_state("report.log_closed")
        .request("report.show", "packages/history");
}

RSR_TUTORIAL("report.sources", "report", "Search game packages and use ReSearch", "Let RePort find missing parts in game packages.")
{
    t.examples("report");
    tile_step(t, "Open Sources",
              "A game keeps its assets inside large package files. TF|2 uses RPAK and VPK files. VPK is an older kind "
              "of package that holds many small files. RePort can search packages for the parts your assets need.")
        .open("report.show", "packages/asset")
        .target("kit.proptab.report-props.Sources")
        .focus("report.panel.props")
        .action("Click the Sources tab.")
        .missing("The tabs are along the edge of the right side.")
        .on_state("report.tab_sources")
        .press("kit.proptab.report-props.Sources");
    tile_step(t, "Source packages",
              "Add the TF|2 packages your assets came from. Click the plus and pick RPAK or VPK files. RePort only "
              "reads "
              "them.")
        .open("report.show", "packages/sources")
        .target("report.sources.source")
        .focus("report.panel.props")
        .missing("Source packages is at the top of the Sources tab.");
    tile_step(t, "Target packages",
              "Add Apex Season 3 RPAK files here. RePort searches them for Season 3 shaders and materials that match "
              "yours, which is what makes \"Compatible\" materials work well.")
        .open("report.show", "packages/sources")
        .target("report.sources.target")
        .focus("report.panel.props")
        .missing("Target Season 3 packages is on the Sources tab, below Source packages.");
    t.step("Add a package",
           "Click the plus next to \"Source packages\" to add a package. RUT made a very small VPK for you. A VPK has "
           "1 index file that ends in _dir.vpk and 1 or more data files. Pick the _dir file.")
        .need("report.tile_ready", "This step needs the practice picture in the queue.")
        .open("report.show", "packages/sources")
        .target("report.sources.source")
        .focus("report.panel.props")
        .action("Click the plus and pick the file below, or click Do it for me.")
        .missing("Source packages is at the top of the Sources tab.")
        .path("report/packages/tutorial_client_dir.vpk")
        .on_state("report.source_listed")
        .request("report.set", "source/list");
    t.step("Remove a package",
           "This only removes the entry from the list. The package file stays on your disk.")
        .need("report.source_listed", "This step needs the practice package in the list.")
        .open("report.show", "packages/sources")
        .target("report.sources.source")
        .focus("report.panel.props")
        .action("Click tutorial_client_dir.vpk in the list, then Remove selected.")
        .missing("The list is on the Sources tab, under Source packages.")
        .on_state("report.source_removed")
        .request("report.set", "source/remove");
    tile_step(t, "Use assets saved by ReSearch",
              "\"RESEARCH\" refers to ReSearch, the RUT module that looks inside game packages. An asset you send from "
              "ReSearch to RePort arrives in this queue by itself. \"Add assets saved by ReSearch...\" opens a "
              "file that ReSearch saved earlier.")
        .open("report.show", "packages/sources")
        .target("kit.button.Add assets saved by ReSearch...")
        .focus("report.panel.props")
        .missing("The button is at the bottom of the Sources tab.");
    tile_step(t, "The same in the menu",
              "The same command is in the \"Add\" menu, where it is called \"Assets saved by ReSearch...\".")
        .open("report.show", "packages/sources")
        .target("kit.header_menu.Add")
        .missing("Add is at the top of the page, next to the lanes.");
}

// ------------------------------------------------------------------------------------------------ Materials lane
RSR_TUTORIAL("report.material", "report", "Materials lane: convert 1 material", "Inspect, name and convert a TF|2 material.")
{
    t.examples("report");
    t.step("Open the Materials lane",
           "A material describes a surface: which pictures it uses and how it reflects light. This lane converts TF|2 "
           "materials to Season 3 materials.")
        .open("report.show", "packages/asset")
        .target("report.lanes")
        .action("Click Materials.")
        .missing("The lanes are at the top of the page, next to the RePort title.")
        .on_state("report.lane.materials")
        .press("kit.segment.##report-lanes.Materials");
    t.step("Add a material",
           "This list holds the TF|2 materials to convert. A material can be a VMT file, which is a short text file, "
           "or a JSON file exported by ReSearch. This step adds a practice VMT.")
        .need("report.materials.idle", "RUT is still working on a job. Wait until it is finished.")
        .open("report.show", "materials/convert")
        .open("report.materials", "empty")
        .target("report.materials.queue")
        .action("Drag the file below onto the list, or click Do it for me.")
        .missing("The list is the left side of the Materials lane.")
        .path("report/queue/materials/tutorial/tutorial_tile.vmt")
        .on_state("report.materials.staged")
        .wait_state("report.materials.idle")
        .request("report.materials", "stage");
    material_step(t, "Dropping a picture",
                  "A picture you drop here does not become a new row. It becomes the \"albedo\" replacement. Albedo is "
                  "the base colour of a surface, without light or shadow.")
        .open("report.show", "materials/convert")
        .target("report.materials.queue")
        .missing("The list is the left side of the Materials lane.");
    material_step(t, "Look before you convert",
                  "\"Inspect source\" reads the material and shows which conversion would be used and which pictures "
                  "it needs. It does not convert anything.")
        .open("report.show", "materials/convert")
        .target("report.materials.inspect")
        .focus("report.materials.props")
        .action("Click Inspect source and wait for the result.")
        .missing("Inspect source is under the preview, to the right of the Conversion plan tab.")
        .on_state("report.materials.inspected")
        .wait_state("report.materials.idle")
        .request("report.materials", "inspect");
    material_step(t, "What the check found",
           "\"Source\" is your file and \"Becomes\" is the conversion RUT will use. \"Material\" is its "
           "name in TF|2 and \"Textures\" counts the pictures it uses. \"Inspect source again\" runs "
           "the check again.")
        .open("report.show", "materials/source")
        .target("kit.button.Inspect source again")
        .focus("kit.button.Show supported conversions")
        .missing("The result is on the Supported conversions tab under the preview.");
    material_step(t, "The right-click menu",
           "Right-click a row for more commands. \"Inspect source\" checks that material, \"Add to batch\" copies it "
           "into the batch, \"Open folder\" shows the file in Windows and \"Remove\" takes it off the list. The file "
           "stays on your disk.")
        .open("report.show", "materials/convert")
        .target("report.materials.queue")
        .missing("The list is the left side of the Materials lane.");
    material_step(t, "What goes in and out",
           "\"TF|2 to Apex Season 3\" states what this lane does: it turns TF|2 materials into Season 3 "
           "materials. It is only a label.")
        .open("report.show", "materials/convert")
        .target("kit.proptab.rml-props.Material")
        .focus("report.materials.props")
        .missing("The label is at the top of the Material page on the right.");
    material_step(t, "Name the result",
                  "\"Material\" is the name of the new material, and \"Package\" is the name of the package. Start "
                  "with a letter and use small letters, digits and underscores. If you leave them empty, RUT names them "
                  "after the file.")
        .open("report.show", "materials/convert")
        .target("report.materials.field.material")
        .focus("report.materials.field.package")
        .action("Type tutorial_tile in Material and tutorial_materials in Package.")
        .missing("Both fields are on the Material page on the right.")
        .on_state("report.materials.named")
        .request("report.materials", "names");
    material_step(t, "Choose an output folder",
                  "\"Output location\" is the new folder the result is written to. If it is empty, RUT makes one in projects/materials. This lesson uses the practice "
                  "output folder.")
        .open("report.show", "materials/convert")
        .target("report.materials.field.output")
        .focus("report.materials.props")
        .action("Paste the path below into Output location, or click Do it for me.")
        .missing("Output location is on the Material page on the right.")
        .path("report/output/materials")
        .on_state("report.materials.output_set")
        .request("report.materials", "output");
    material_step(t, "Optional choices",
                  "\"Material policy\" works as it does in the Packages lane: strict keeps the look exactly or "
                  "refuses, and compatible accepts a close match. \"Target format\" forces a specific Season 3 "
                  "material type. Leave both alone to let RePort choose.")
        .open("report.show", "materials/convert")
        .target("report.materials.field.material_policy")
        .focus("report.materials.field.target")
        .missing("Both fields are on the Material page on the right. Scroll down there if you cannot see them.");
    material_step(t, "Pack the result",
           "\"Pack into an RPAK after converting\" also builds the package that the game loads. It is the same switch "
           "as \"Pack into an RPAK\" in the \"Tools\" menu and uses RePackage, which RUT brings. If RUT cannot find it, a field "
           "to choose it appears here. This lesson leaves it off.")
        .open("report.show", "materials/convert")
        .target("report.materials.pack")
        .focus("report.materials.props")
        .missing("Packing is at the end of the Material page on the right. Scroll down there if you cannot "
           "see it.");
    t.step("Convert",
           "RUT converts the practice material and writes it to the practice output folder. The result appears in the "
           "preview as \"Converted result\". The tutorial does not press this button for you, and you can skip this "
           "step.")
        .need("report.materials.practice_ready", "This step needs the practice material with its output folder set.")
        .open("report.show", "materials/convert")
        .target("kit.header.primary")
        .focus("report.materials.props")
        .action("Press Convert this material yourself, or skip this step.")
        .missing("Convert this material is at the top right of the page.")
        .on_state("report.materials.finished");
    material_step(t, "Look at the result",
                  "Switch between \"Sphere\" and \"Cube\" to judge the surface. The \"Converted textures\" and "
                  "\"Source textures\" are below. \"Open in ReDesign\" in the \"Tools\" menu lets you edit the result further.")
        .open("report.show", "materials/sphere")
        .target("report.materials.shape")
        .focus("report.materials.textures")
        .action("Click Cube.")
        .missing("Sphere and Cube are at the top of the preview in the middle.")
        .on_state("report.materials.cube")
        .request("report.show", "materials/cube");
    material_step(t, "Reports of a run",
           "Under \"Reports\", \"Open the converted files\" opens the folder of the last result, and \"List of what was made\" opens "
           "the file that lists what was made. Both stay grey until a conversion succeeds. If one fails, a red chip "
           "\"Last job failed\" appears at the top. Click it to come to this tab and read the reason.")
        .open("report.show", "materials/log")
        .target("kit.button.Open the converted files")
        .focus("kit.button.List of what was made")
        .missing("The buttons are on the Reports page on the right.");
    material_step(t, "Clean up the list",
           "\"Clear finished\" removes every row that was converted or that failed. The converted files "
           "stay where they are.")
        .open("report.show", "materials/convert")
        .target("report.materials.list_menu")
        .focus("report.materials.queue")
        .missing("Clear finished is in the menu with 3 dots at the top of the list.");
}
RSR_TUTORIAL_LESSON("report.materials.practice_ready", "Set up the practice conversion")
{
    t.step("Set up the practice conversion",
           "The conversion needs names and an output folder. This lesson uses practice names and the practice output "
           "folder, and leaves Pack off.")
        .need("report.materials.staged", "This step needs the practice material in the list.")
        .open("report.show", "materials/convert")
        .target("report.materials.field.output")
        .focus("report.materials.props")
        .action("Click Do it for me.")
        .missing("The fields are on the Material page on the right.")
        .on_state("report.materials.practice_ready")
        .wait_state("report.materials.idle")
        .request("report.materials", "practice");
}

RSR_TUTORIAL("report.material_batch", "report", "Materials lane: batches and supported conversions", "See what can be converted and prepare many materials at once.")
{
    t.examples("report");
    t.step("What can be converted?",
           "RUT can list every material type it knows and what each one becomes in Season 3. You do not need a file "
           "for this. \"Show supported conversions\" on that tab does the same.")
        .need("report.materials.idle", "RUT is still working on a job. Wait until it is finished.")
        .open("report.show", "materials/convert")
        .target("kit.header_menu.Tools")
        .focus("report.materials.bench")
        .action("Open Tools, click Supported conversions and wait for the list.")
        .missing("Tools is at the top of the Materials lane, next to Batch.")
        .on_state("report.materials.routes")
        .wait_state("report.materials.idle")
        .request("report.materials", "routes");
    t.step("Read the table",
           "Each row is 1 supported conversion. If your material's type is not listed, it cannot be converted here.")
        .open("report.show", "materials/source")
        .target("report.materials.routes_table")
        .focus("report.materials.bench")
        .missing("The table is on the Supported conversions tab under the preview.");
    t.step("What a batch is", "A batch is a list of materials that are converted together with the same settings.")
        .open("report.show", "materials/convert")
        .target("kit.proptab.rml-props.Batch")
        .focus("report.materials.props")
        .action("Click the Batch tab.")
        .missing("The tabs are at the top of the right side.")
        .on_state("report.materials.tab_batch")
        .press("kit.proptab.rml-props.Batch");
    t.step("Open the practice batch",
           "Under \"Batch file\", \"Open\" loads a saved batch. This step loads a small practice batch. Your own "
           "batch comes back when the tutorial ends.")
        .open("report.show", "materials/batch")
        .target("kit.button.Open")
        .focus("report.materials.props")
        .action("Click Open and pick the file below, or click Do it for me.")
        .missing("Open is at the top of the Batch page on the right.")
        .path("report/lists/material_batch.json")
        .on_state("report.materials.batch_loaded")
        .wait_state("report.materials.idle")
        .request("report.materials", "batch");
    material_batch_step(t, "Add your materials",
                        "\"Add all from the list\" copies every material from the list on the left into the batch. "
                        "\"Add all to batch\" under that list does the same. \"Add file\" adds 1 material from your "
                        "disk.")
        .open("report.show", "materials/batch")
        .target("kit.button.Add all from the list")
        .focus("kit.button.Add file")
        .missing("Both buttons are on the Batch page, under Materials.");
    material_batch_step(t, "Edit the table",
                        "Each row has an output name and a material name. The output name names the folder of the result, so it must be different in "
                        "each row. Click a cell to change it.")
        .open("report.show", "materials/batch")
        .target("report.materials.batch_rows")
        .focus("report.materials.props")
        .missing("The table is on the Batch tab, under Add file.");
    material_batch_step(t, "Policy and package",
                        "You can set a package name and a policy for the whole batch. \"Default\" means that the "
                        "converter uses its own default value.")
        .open("report.show", "materials/batch")
        .target("report.materials.batch_policy")
        .focus("report.materials.batch_package")
        .missing("Both are on the Batch tab, below Open and Save.");
    material_batch_step(t, "Run the batch",
           "\"Run batch\" converts all rows. The practice batch holds 1 material and writes to the practice output "
           "folder. The tutorial does not press this button for you, and you can skip this step.")
        .open("report.show", "materials/batch")
        .target("kit.header.secondary")
        .action("Press Run batch yourself and wait for the result.")
        .missing("Run batch is at the top right of the page, next to Convert this material.")
        .on_state("report.materials.batch_done");
    material_batch_step(t, "Last results",
           "\"Last results\" on the Batch tab counts what was converted and what was not, and gives "
           "the reason for each row that failed. Fix the cause and press \"Resume batch\". It keeps the "
           "finished materials and tries only the others again.")
        .open("report.show", "materials/batch")
        .target("report.materials.props")
        .focus("kit.header.secondary")
        .missing("Last results is at the end of the Batch tab. It only appears after a run.");
    material_batch_step(t, "Save, new and reports",
                        "On the \"Batch\" tab, \"Save\" writes the batch list to a file and \"New\" starts an empty "
                        "one. Under \"Reports\", you can open the output folder, the report and the log.")
        .open("report.show", "materials/batch")
        .target("kit.proptab.rml-props.Reports")
        .focus("report.materials.props")
        .action("Click the Reports page.")
        .missing("The tabs are at the top of the right side.")
        .on_state("report.materials.tab_log")
        .press("kit.proptab.rml-props.Reports");
    material_batch_step(t, "Open the batch files",
           "\"Open the batch folder\" opens the batch's folder in Windows, and \"Batch report\" opens the file with the result "
           "of every row. Both stay grey until a batch has run.")
        .open("report.show", "materials/log")
        .target("kit.button.Open the batch folder")
        .focus("kit.button.Batch report")
        .missing("Both buttons are on the Reports page on the right.");
}

// ------------------------------------------------------------------------------------------------ Shaders lane
RSR_TUTORIAL("report.shader_jobs", "report", "Shaders lane: make a job list", "Load, edit, add and remove shader jobs.")
{
    t.examples("report");
    t.examples("reshader");
    t.examples("buffers");
    t.step("Open the Shaders lane",
           "A shader is a program that runs on the graphics card. There are pixel, vertex, compute and other kinds. "
           "TF|2 shaders do not run in Season 3, so this lane converts them. You usually need it only when a material "
           "uses a shader that Apex does not have.")
        .open("report.show", "packages/asset")
        .target("report.lanes")
        .action("Click Shaders.")
        .missing("The lanes are at the top of the page, next to the RePort title.")
        .on_state("report.lane.shaders")
        .press("kit.segment.##report-lanes.Shaders");
    t.step("Jobs and batches",
           "Each shader you convert is a \"job\", and all jobs together are a \"batch\". The list on the left shows "
           "1 row for each job.")
        .open("report.show", "shaders/jobs")
        .target("report.shaders.shelf")
        .missing("The list is the left side of the Shaders lane. Press Shift and B to show it.");
    t.step("Show and hide parts",
           "\"Jobs list\" in the \"View\" menu shows or hides the list on the left. \"Properties\" does the same "
           "for the right side, and \"Cube preview\" changes the shape in the middle.")
        .open("report.show", "shaders/jobs")
        .target("kit.header_menu.View")
        .focus("report.shaders.shelf")
        .missing("View is at the top of the Shaders lane, next to Batch.");
    t.step("Open the practice batch",
           "\"Open batch\" loads a job list from a file. This step loads a practice list with 2 jobs, which use small "
           "shader sets that RUT made. Your own jobs come back when the tutorial ends.")
        .need("report.shaders.idle", "RUT is still working on a job. Wait until it is finished.")
        .open("report.show", "shaders/jobs")
        .target("report.shaders.open_batch")
        .focus("report.shaders.shelf")
        .action("Click Open batch and pick the file below, or click Do it for me.")
        .missing("Open batch is the folder button at the top of the Jobs list.")
        .path("report/lists/shader_batch.json")
        .on_state("report.shaders.batch_loaded")
        .wait_state("report.shaders.idle")
        .request("report.shaders", "batch");
    shader_step(t, "The File menu",
           "\"Open batch...\" and \"Save batch as...\" open and save your own job lists. \"Load example batch\" opens "
           "the example that comes with RUT. It replaces the current jobs, so save yours first.")
        .open("report.show", "shaders/jobs")
        .target("kit.header_menu.File")
        .focus("report.shaders.shelf")
        .missing("File is at the top left of the Shaders lane.");
    shader_step(t, "Pick a job", "Click a row to select that job and open its details on the right.")
        .open("report.show", "shaders/jobs")
        .open("report.shaders", "deselect")
        .target("report.shaders.cards")
        .focus("report.shaders.props")
        .action("Click the first row.")
        .missing("The rows are in the Jobs list on the left.")
        .on_state("report.shaders.first_selected")
        .wait_state("report.shaders.idle")
        .request("report.shaders", "select");
    shader_step(t, "Source and recipe",
                "\"Source\" is the TF|2 file to convert: a shader set (.msw) or a material that uses one. \"Recipe\" "
                "is the conversion method. \"Automatic\" lets RUT choose and is right for most jobs.")
        .open("report.show", "shaders/job")
        .target("report.shaders.recipe")
        .focus("report.shaders.source")
        .missing("Both are on the Job tab on the right.");
    shader_step(t, "Advanced",
                "\"Job name\" is a short name. Start with a small letter, then add up to 11 small letters, digits or "
                "underscores. The 2 slot numbers pick 1 shader when a set has several. Leave them at 0 if you are not "
                "sure.")
        .open("report.show", "shaders/job")
        .target("report.shaders.advanced")
        .focus("report.shaders.props")
        .action("Click Advanced to open it.")
        .missing("Advanced is on the Job tab on the right, below Pack into RPAKs.")
        .on_state("report.shaders.advanced_open")
        .request("report.show", "shaders/advanced");
    shader_step(t, "Rename the job", "A message appears if the name is not allowed or is already in use.")
        .open("report.show", "shaders/advanced")
        .target("report.shaders.job_id")
        .focus("report.shaders.cards")
        .action("Type tile_a in Job name.")
        .missing("Job name is on the Job tab on the right, inside Advanced.")
        .on_state("report.shaders.renamed")
        .wait_state("report.shaders.idle")
        .request("report.shaders", "rename");
    shader_step(t, "Pick 1 shader of a set",
           "A shader set can hold several shaders. \"Pixel shader slot\" chooses the one that colours the surface, and "
           "\"Vertex shader slot\" chooses the one that positions its corner points. 0 is the first.")
        .open("report.show", "shaders/advanced")
        .target("report.shaders.slots")
        .focus("report.shaders.props")
        .missing("Both are on the Job tab on the right, inside Advanced.");
    shader_step(t, "The 2 files of a job",
           "\"Shader set path\" is the shader set (.msw), and \"Material path\" is a material that uses it. A "
           "conversion needs both files, because the material says how the shader is used. \"Extra settings\" are only "
           "for exact extra settings that someone gave you.")
        .open("report.show", "shaders/advanced")
        .target("report.shaders.paths")
        .focus("report.shaders.props")
        .missing("Both paths are on the Job tab on the right, inside Advanced.");
    shader_step(t, "Add your own job",
                "Drop files on this area, or click it to pick them. While no job is selected, the right side also has "
                "\"Add job from file\" and \"New empty job\". An empty job has no source yet. In the \"Batch\" menu, "
                "the same commands are called \"New job\" and \"Add from file...\".")
        .open("report.show", "shaders/jobs")
        .target("report.shaders.add")
        .focus("report.shaders.shelf")
        .action("Click Do it for me to add an empty job.")
        .missing("The add area is at the bottom of the Jobs list.")
        .on_state("report.shaders.empty_job")
        .wait_state("report.shaders.idle")
        .request("report.shaders", "add");
    t.step("Remove a job",
           "Removing a job takes it out of the list. It does not delete any files.")
        .need("report.shaders.empty_job", "This step needs an empty job in the list.")
        .open("report.show", "shaders/jobs")
        .target("report.shaders.cards")
        .focus("report.shaders.shelf")
        .action("Right-click the new row and choose Remove job.")
        .missing("The rows are in the Jobs list on the left.")
        .on_state("report.shaders.no_empty_job")
        .wait_state("report.shaders.idle")
        .request("report.shaders", "remove");
    shader_step(t, "Save the list",
                "\"Save batch\" writes the job list to a file, so you can open it again later. Your changes are lost unless "
                "you save.")
        .open("report.show", "shaders/jobs")
        .target("kit.header.secondary")
        .focus("report.shaders.shelf")
        .missing("Save batch is at the top right of the page, next to Run all.");
    shader_step(t, "The Batch menu",
           "This menu holds every job command: \"New job\", \"Add from file...\", \"Convert this job\", \"Inspect "
           "source contract\" and \"Remove job\". \"Run all\" converts every job, and \"Run settings\" opens the "
           "settings for the whole run.")
        .open("report.show", "shaders/jobs")
        .target("kit.header_menu.Batch")
        .focus("report.shaders.shelf")
        .missing("Batch is at the top of the Shaders lane, next to File.");
    t.step("Search for a command",
           "If you do not know where a command is, \"Search commands and settings\" in the \"Help\" menu finds it by "
           "name. You can also press F3 or Ctrl F.")
        .open("report.show", "shaders/jobs")
        .target("kit.header_menu.Help")
        .missing("Help is at the top of the Shaders lane, next to View.");
}

RSR_TUTORIAL("report.shader_convert", "report", "Shaders lane: preview, convert and results", "Compare, convert and read what happened.")
{
    t.examples("report");
    t.examples("reshader");
    t.examples("buffers");
    shader_step(t, "Compare before and after",
                "These 3 buttons choose what the preview shows: the TF|2 look, both looks side by side, or the Season "
                "3 result.")
        .open("report.show", "shaders/before")
        .target("report.shaders.comparison")
        .focus("report.shaders.stage")
        .action("Click Side by side.")
        .missing("The 3 buttons are at the top left of the preview.")
        .on_state("report.shaders.side_by_side")
        .request("report.show", "shaders/both");
    shader_step(t, "Light and shape",
                "The buttons at the top right of the preview change the shape and the light. Press O to turn the "
                "shape, L to move the light and Home to reset the view.")
        .open("report.show", "shaders/sphere")
        .target("report.shaders.stage")
        .action("Click Cube to change the shape.")
        .missing("The preview is in the middle of the Shaders lane.")
        .on_state("report.shaders.cube")
        .request("report.show", "shaders/cube");
    shader_step(t, "Inspect first",
                "\"Inspect\" reads the source shader and tells you whether RUT has a conversion for it. It writes "
                "nothing to your project. The menu calls it \"Inspect source contract\". A contract is the list of "
                "textures and values a shader expects. The answer appears in the log.")
        .open("report.show", "shaders/job")
        .target("kit.button.Inspect")
        .focus("report.shaders.props")
        .missing("Inspect is on the Job tab on the right.");
    shader_step(t, "Pack and Verify",
                "\"Pack into RPAKs\" builds RPAK files that the game can load. \"Verify\" opens the packed result "
                "again to check it. Both need the RePackage tool. The Batch page shows whether RUT found it.")
        .open("report.show", "shaders/job")
        .target("report.shaders.pack")
        .focus("report.shaders.verify")
        .missing("Both are on the Job tab on the right.");
    shader_step(t, "Convert this job",
                "\"Convert this job\" runs only the selected job. \"Run all\" at the top right, or Ctrl and Enter, runs "
                "the whole batch. Do not press them now. The practice jobs have no material file, so they would stop "
                "with a message.")
        .open("report.show", "shaders/job")
        .target("kit.button.Convert this job")
        .focus("kit.header.primary")
        .missing("Convert this job is on the Job tab on the right.");
    shader_step(t, "Run settings",
                "These settings apply to the whole batch. \"Run settings\" in the \"Batch\" menu opens the same tab.")
        .open("report.show", "shaders/job")
        .target("kit.proptab.props.Batch")
        .focus("report.shaders.props")
        .action("Click the Batch tab.")
        .missing("The tabs are at the top of the right side.")
        .on_state("report.shaders.tab_packing")
        .press("kit.proptab.props.Batch");
    shader_step(t, "Check the packed result",
           "\"Verify with ReSource ReSearch\" opens the packed RPAKs again and checks that every asset can be read. It "
           "only works while \"Pack into RPAKs\" is on. \"RePackage path\" is the location of the packing tool.")
        .open("report.show", "shaders/packing")
        .target("report.shaders.verify_packed")
        .focus("report.shaders.props")
        .missing("The switch is at the top of the Batch page on the right.");
    shader_step(t, "Name the run",
           "Under \"Batch run\", \"Run name\" is a short name for this run. Start with a small letter and "
           "use at most 12 small letters, digits or underscores.")
        .open("report.show", "shaders/packing")
        .target("report.shaders.run_id")
        .focus("report.shaders.props")
        .missing("Run name is on the Batch page on the right.");
    shader_step(t, "Where the run goes",
           "\"Folder for the run (new)\" must be a folder that does not exist yet, so an old run is never "
           "overwritten. If you leave it empty, RUT makes a folder for you. The practice batch uses the practice "
           "folder.")
        .open("report.show", "shaders/packing")
        .target("report.shaders.run_output")
        .focus("report.shaders.props")
        .missing("The field is on the Batch page on the right.");
    shader_step(t, "Which list is this?",
           "\"Job list\" shows the file name of the job list, or \"Unsaved batch\". \"Save batch as\" "
           "writes the list to a new file, and \"Open batch\" loads another list.")
        .open("report.show", "shaders/packing")
        .target("report.shaders.manifest")
        .focus("kit.button.Save batch as")
        .missing("Job list is on the Batch page on the right.");
    shader_step(t, "When a job fails",
                "The row turns red and shows what went wrong. The \"Job\" tab then has a button that fixes the most "
                "common causes, such as a missing source file. Click the red chip at the top to jump to the first job "
                "with a problem.")
        .open("report.show", "shaders/job")
        .target("report.shaders.cards")
        .focus("report.shaders.props")
        .missing("The rows are in the Jobs list on the left.");
    shader_step(t, "Results",
                "After a run, \"Result\" shows the new shaders and packages. \"Open work folder\" shows the files in "
                "Windows.")
        .open("report.show", "shaders/job")
        .target("report.shaders.result")
        .focus("report.shaders.props")
        .missing("Result is on the Job tab on the right, below the buttons. Scroll down there if you cannot see it.");
    shader_step(t, "The log",
                "The \"Log\" tab under the preview holds the full record. \"Open output folder\" and \"Open report\" show the files of "
                "the last run. In the \"File\" menu, the report command is called \"Open batch report\". The copy "
                "button copies the log.")
        .open("report.show", "shaders/job")
        .target("report.shaders.bench")
        .focus("report.shaders.stage")
        .action("Click the Log tab.")
        .missing("The Log tab is under the preview, next to Conversion plan.")
        .on_state("report.shaders.tab_log")
        .request("report.show", "shaders/log");
    t.step("Convert one shader",
           "You do not need a batch for a single shader. Choose \"Convert one shader\" in the \"File\" menu.")
        .open("report.show", "shaders/log")
        .target("kit.header_menu.File")
        .focus("report.shaders.props")
        .action("Click File, then Convert one shader.")
        .missing("File is at the top left of the Shaders lane.")
        .on_state("report.shaders.tab_single")
        .request("report.show", "shaders/single");
    t.step("Fields for a single shader",
           "Fill in the shader file and an output folder. \"Inspect source contract\" only reads the shader. \"Convert "
           "shader\" writes the new files. This tutorial does not press it.")
        .open("report.show", "shaders/single")
        .target("kit.button.Convert shader")
        .focus("kit.button.Inspect source contract")
        .missing("The button is on the right. Click File, then Convert one shader, to open it.");
    t.step("Edit the parameters",
           "Parameters are the values a material gives to its shader, such as colours and strengths. \"Edit parameters\" "
           "under the preview opens the Parameters tab of ReShader, where you can change them. The same button on the "
           "Job tab does the same for the selected job.")
        .open("report.show", "shaders/job")
        .target("report.shaders.edit_uber")
        .focus("report.shaders.props")
        .missing("Edit parameters is under the preview, next to Inspect.");
}

// ------------------------------------------------------------------------------------------------ map delivery
RSR_TUTORIAL("report.map_delivery", "report", "Convert and deliver a whole map", "From a map of the installed TF|2 to a mod for Season 3.")
{
    t.examples("report");
    tile_step(t, "Convert the map",
              "\"Convert an installed TF|2 map\" takes a multiplayer map out of the installed TF|2 and converts it. Choose the "
              "map. RUT finds the game itself. \"Save in\" already has a folder, and a conversion that stopped goes on where it was. "
              "With \"Only prepare\" on, RUT only takes the map out and writes its settings.")
        .open("report.show", "packages/map")
        .target("report.delivery")
        .focus("report.panel.props")
        .missing("The block is at the top of the Output tab on the right.");
    tile_step(t, "What this is for",
              "\"TF|2 to S3 map delivery\" is for a complete map that you have already converted with RUT. It builds a "
              "mod folder that the game can load. For single assets, use the \"Port\" button instead.")
        .open("report.show", "packages/delivery")
        .target("report.delivery")
        .focus("report.panel.props")
        .missing("The block is at the top of the Output tab on the right.");
    tile_step(t, "The inputs",
              "\"Map profile\" describes the map to deliver. \"Audio folder\" is the folder of the game's sound files. "
              "\"Save in\" is the folder in which the new mod is made, and \"New folder\" is the name of the new mod.")
        .open("report.show", "packages/delivery")
        .target("report.delivery")
        .missing("The block is at the top of the Output tab on the right.");
    tile_step(t, "Sound only",
              "Turn on \"Only prepare the audio\" to prepare only the sound. The button then says \"Prepare audio\".")
        .open("report.show", "packages/delivery")
        .target("report.delivery")
        .missing("The block is at the top of the Output tab on the right.");
    tile_step(t, "Update an installed mod",
              "With \"Update an installed mod\" on, RUT replaces a mod that is already installed. It makes no backup, "
              "so copy the mod first if you want to keep it. Close the game before you do this.")
        .open("report.show", "packages/delivery")
        .target("report.delivery")
        .missing("The block is at the top of the Output tab on the right.");
    tile_step(t, "Build the mod",
              "\"Build the Season 3 mod\" writes the new mod. \"Build and replace the installed mod\" also puts it in place of the old one. "
              "Press these only when you are ready. This tutorial does not press them.")
        .open("report.show", "packages/delivery")
        .target("report.delivery")
        .missing("The block is at the top of the Output tab on the right.");
    tile_step(t, "The light of a menu map",
              "\"TF|2 menu light for a Season 3 map\" gives the light of the TF|2 menu to a Season 3 menu map. Export both maps "
              "with ReSearch first, then choose their folders. RUT finds the other files beside the Season 3 map.")
        .open("report.show", "packages/light")
        .target("report.delivery")
        .missing("The block is at the top of the Output tab on the right.");
}
} // namespace
