// ReEngineer tutorials. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/reengineer.
// Every step opens a scene ("reengineer.scene"): it points the page at the example files and shows the right panels.
// The first scene also stores the user's own fields and results, which return when the tutorial ends.
#include "foundation/ui_tutorial.hpp"

#include <exception>
#include <string>
#include <system_error>

namespace rsr::universal_internal
{
std::filesystem::path root(); // app/universal.cpp
}

// Scene parts. An empty output keeps every start button grey; scan=0 with an existing output folder makes a stray
// click on the main button end in a harmless "folder exists" error, so no lesson can start a real analysis.
#define EXAMPLE_PROGRAM "input=program_folder/example_program.exe;ghidra=;"
#define EXAMPLE_DATABASE "database=example_evidence.sqlite;"
#define IDLE EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=;hero=1;log=0;"
#define SEARCH_PAGE EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=;tool=2;view=0;log=0;"
#define FINISHED_RUN EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=run_complete;scan=0;hero=1;log=0;"

#define NO_CARDS "The 4 cards are under the large heading. Click the small arrow at the right end of the heading " \
                 "area to show them."
#define NO_HERO "The heading area is at the top of the page, just below the header."
#define NO_TOOL "The tool icons are in the strip on the left edge of the module."
#define NO_ROW "The fields of a tool are above the search row. Click the tool's icon on the left to show them."
#define NO_SEARCH "The search row is above the list of results."
#define NO_LIST "The list is on the left, under the search row. Click List at the right end of the search row if you " \
                "see a graph."
#define NO_CODE "The code panel is to the right of the list. Click List at the right end of the search row if you " \
                "see a graph."
#define NO_SETUP "Analysis setup is in the panel on the right edge. Click the middle tab of that panel."
#define NO_PROTECTION "Runtime protection is at the top of the panel on the right edge. Click its first tab."
#define NO_MENU "The menus are in the header at the top of the module."
#define NO_EXPANDED "The box is in Analysis setup, in the panel on the right edge. Click More options there to show it."
#define NO_LOG "Log is near the right end of the header."

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

// The example program is a copy of the small ReAudition launcher that ships with RUT: a real Windows program of ours.
bool make_program(const std::filesystem::path &out, std::string &error)
{
    std::error_code ec;
    std::filesystem::path self;
    try
    {
        self = rsr::universal_internal::root() / "modules/ReAudition/audio_authoring/ReAudition.exe";
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
    std::filesystem::create_directories(out.parent_path(), ec);
    ec.clear();
    if (!std::filesystem::copy_file(self, out, std::filesystem::copy_options::overwrite_existing, ec) || ec)
    {
        error = "The example program could not be copied: " + ec.message();
        return false;
    }
    return true;
}
RSR_TUTORIAL_EXAMPLE("reengineer/program_folder/example_program.exe", make_program);

// A step with its scene, so that a tutorial can be resumed at any step.
Step scene(Tutorial &t, const char *setup, const char *title, const char *body)
{
    return t.step(title, body).open("reengineer.scene", setup);
}

// ------------------------------------------------------------------------------------------------ prerequisites
RSR_TUTORIAL_LESSON("reengineer.example_rows", "Search the example first")
{
    scene(t, SEARCH_PAGE "decompiled=0;rows=0;expect=lantern;", "Type the search word",
          "This part needs results in the list. The example database describes a made-up lantern program.")
        .target("kit.search.##q")
        .action("Type lantern in the search box.")
        .missing(NO_SEARCH)
        .on_state("reengineer.query_expected")
        .type("kit.search.##q", "lantern");
    scene(t, SEARCH_PAGE "decompiled=0;mode=0;rows=0;expect=lantern;", "Start the search",
          "The magnifier starts the search. You can also press Enter in the box.")
        .target("kit.icon_button.submit")
        .focus("kit.search.##q")
        .focus("reengineer.list")
        .action("Click the magnifier.")
        .missing(NO_SEARCH)
        .on_state("reengineer.example_rows")
        .type("kit.search.##q", "lantern")
        .wait_state("reengineer.idle")
        .request("reengineer.scene", "do=search;")
        .wait_state("reengineer.example_rows");
}
RSR_TUTORIAL_LESSON("reengineer.example_selected", "Select the example function")
{
    scene(t, SEARCH_PAGE "decompiled=0;", "Select the function", "This part needs a function from the example to be "
                                                                 "selected.")
        .need("reengineer.example_rows", "This step needs the results of the example search.")
        .target("reengineer.row.lantern_set_brightness")
        .focus("reengineer.list")
        .action("Click lantern_set_brightness in the list.")
        .missing(NO_LIST)
        .on_state("reengineer.example_selected")
        .press("reengineer.row.lantern_set_brightness");
}
RSR_TUTORIAL_LESSON("reengineer.example_callers", "Load the callers")
{
    scene(t, SEARCH_PAGE "code=1;", "Load the callers", "This part needs the list of places that use the function.")
        .need("reengineer.example_selected", "This step needs a selected function.")
        .target("kit.button.Find callers")
        .action("Click Find callers.")
        .missing("Find callers is in the code panel on the right, on the Xrefs tab.")
        .on_state("reengineer.example_callers")
        .wait_state("reengineer.idle")
        .request("reengineer.scene", "do=callers;")
        .wait_state("reengineer.example_callers");
}

// ------------------------------------------------------------------------------------------------ 1 start
RSR_TUTORIAL("reengineer.start", "reengineer", "Start here", "What ReEngineer is for and where to find everything.")
{
    t.examples("reengineer");
    scene(t, IDLE "tool=0;scan=1;", "What ReEngineer is for",
          "A program such as a game is shipped as machine code: instructions for the processor, not text for people. "
          "Reverse engineering means studying that code to learn how the program works. ReEngineer collects what can "
          "be learned about a program, stores it and lets you search it.")
        .sharp();
    scene(t, IDLE "tool=0;", "What this tour uses",
          "The lessons use a small made-up program called lantern, so you do not need a game. Your own paths and "
          "results return when the tutorial ends.")
        .sharp();
    scene(t, IDLE "tool=0;", "The 4 steps at a glance",
          "\"Target\" is the program file you study. \"Analyze\" is the job that reads it. \"Findings\" is what the "
          "job found. \"Runtime\" is for studying a program while it runs.")
        .target("reengineer.cards")
        .missing(NO_CARDS);
    scene(t, IDLE "tool=0;", "The colour of a card",
          "The coloured strip on top of each card shows its state. Green means ready, and grey means there is nothing "
          "there yet. Click a card to go to its controls.")
        .target("reengineer.cards")
        .missing(NO_CARDS);
    scene(t, IDLE "tool=0;", "Open the search tool",
          "The \"Findings\" card switches to the search tool and puts the cursor in the search box, so you can start "
          "typing at once.")
        .target("reengineer.card.Findings")
        .action("Click the Findings card.")
        .missing(NO_CARDS)
        .on_state("reengineer.showing.search")
        .press("reengineer.card.Findings");
    scene(t, FINISHED_RUN "tool=2;", "Status at a glance",
          "The large heading tells you where you are, for example \"Choose a target\" or \"Findings are up to date\". "
          "The line under it gives the details. When a run has results, a bar shows how much of the program was "
          "recovered.")
        .target("reengineer.hero")
        .missing(NO_HERO);
    scene(t, FINISHED_RUN "tool=2;", "Make room for your work",
          "The small arrow shrinks the status area to a strip and hides the cards, which leaves more room for results. "
          "The main button moves up into the header.")
        .target("kit.icon_button.collapse")
        .focus("reengineer.hero")
        .action("Click the small arrow at the right end of the status area.")
        .missing(NO_HERO)
        .on_state("reengineer.hero_closed")
        .wait_state("reengineer.idle")
        .request("reengineer.scene", "hero=0;");
    scene(t, EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=run_complete;scan=0;hero=0;tool=2;", "Bring the cards back",
          "The same arrow opens the status area again.")
        .target("kit.icon_button.collapse")
        .focus("reengineer.hero")
        .action("Click the arrow again.")
        .missing(NO_HERO)
        .on_state("reengineer.hero_open")
        .wait_state("reengineer.idle")
        .request("reengineer.scene", "hero=1;");
    scene(t, IDLE "tool=0;", "The tool strip",
          "Each icon on the left is 1 tool. From top to bottom: \"Overview\", \"Analyze\", \"Search findings\", "
          "\"List modules\", \"Inspect file\", \"Runtime debugger\", \"Read memory\", \"Match capture\" and \"Ghidra "
          "live debugger\". Hover over an icon to see its name and shortcut key.")
        .target("reengineer.tool.analyze")
        .focus("reengineer.tools")
        .action("Click the second icon, Analyze.")
        .missing(NO_TOOL)
        .on_state("reengineer.showing.analyze")
        .press("reengineer.tool.analyze");
    scene(t, IDLE "tool=1;", "The tool row",
          "This row changes with the tool you choose. For \"Analyze\" it holds the program to study and the folder for "
          "the results. \"Overview\" and \"Search findings\" have no extra row.")
        .target("reengineer.analyze.input")
        .focus("reengineer.analyze.output")
        .missing(NO_ROW);
    scene(t, IDLE "tool=1;view=0;", "Results on the left, code on the right",
          "The list shows what a search found. Select a line to see its code on the right. Most lines are functions. A "
          "function is a section of a program that does a particular job.")
        .target("reengineer.list")
        .focus("reengineer.code")
        .missing(NO_LIST);
    scene(t, IDLE "tool=1;view=0;", "Change the size of a panel",
          "Drag the edge between the list and the code left or right to resize them. The right panel and the open "
          "log have an edge like this too. Your sizes are remembered. Double-click an edge to return to the "
          "automatic size.")
        .target("pane.reengineer.results")
        .focus("pane.reengineer.props")
        .focus("reengineer.list")
        .focus("reengineer.code")
        .missing(NO_LIST);
    scene(t, IDLE "tool=1;prop=0;", "Safety, setup and progress",
          "The panel on the right has 3 parts, one below the other: \"Runtime protection\", \"Analysis setup\" and "
          "\"Modules\". The tabs beside it jump to each part.")
        .target("kit.proptab.ueng-props.Analysis setup")
        .focus("reengineer.inspector")
        .action("Click the middle tab, Analysis setup.")
        .missing("The tabs are icons beside the panel on the right edge.")
        .on_state("reengineer.prop.setup")
        .press("kit.proptab.ueng-props.Analysis setup");
    scene(t, IDLE "tool=1;", "The menus",
          "\"Target\", \"Findings\" and \"Runtime\" in the header hold many of the same actions as the panels. "
          "\"Target\" and \"Findings\" also open file dialogs. Click outside an open menu to close it.")
        .target("kit.header_menu.Findings")
        .focus("kit.header_menu.Target")
        .focus("kit.header_menu.Runtime")
        .action("Click Findings to look inside.")
        .missing("The menus are in the header at the top of the module.")
        .on_click()
        .press("kit.header_menu.Findings");
    scene(t, IDLE "tool=0;", "Where to go next",
          "Next, learn to choose a target, run an analysis and search the results. Each topic has its own tutorial, "
          "and you can start any of them on its own.")
        .sharp();
}

// ------------------------------------------------------------------------------------------------ 2 setup
RSR_TUTORIAL("reengineer.setup", "reengineer", "Choose a target and set up", "Choose a program, a folder for the "
                                                                             "results and the analysis settings.")
{
    t.examples("reengineer");
    scene(t, IDLE "tool=0;", "The target",
          "The target is the program you want to study. It can be 1 file or a folder of files. On Windows, programs "
          "are EXE files, and DLL files hold code that programs load and can share. The analysis only reads the file "
          "and does not start the program.")
        .target("reengineer.card.Target")
        .missing(NO_CARDS);
    scene(t, IDLE "tool=0;", "Open the Analyze tool",
          "\"Analyze\" holds the fields for the target and the results. The A key opens it too, while the mouse is "
          "over the module and you are not typing in a box.")
        .target("reengineer.tool.analyze")
        .action("Click the Analyze icon.")
        .missing(NO_TOOL)
        .on_state("reengineer.showing.analyze")
        .press("reengineer.tool.analyze");
    scene(t, IDLE "tool=1;input=;", "Fill in the target",
          "\"Binary or folder\" takes the path of a file or folder. The icon beside the box opens a file dialog. For a "
          "folder, type the path or use \"Choose folder...\" in the \"Target\" menu.")
        .target("reengineer.analyze.input")
        .path("reengineer/program_folder/example_program.exe")
        .action("Paste the example path into Binary or folder, or click Do it for me.")
        .missing(NO_ROW)
        .on_state("reengineer.target_found")
        .wait_state("reengineer.idle")
        .request("reengineer.scene", EXAMPLE_PROGRAM);
    scene(t, IDLE "tool=1;", "What the example is",
          "The example program is a copy of a small launcher that comes with ReSource Universal Tool. These lessons "
          "only read it and never start it.")
        .target("reengineer.analyze.input")
        .missing(NO_ROW);
    scene(t, IDLE "tool=1;", "Choose a program from the menu",
          "\"Choose binary...\" in the \"Target\" menu opens a file dialog. A binary is a file that contains machine "
          "code, such as an EXE or a DLL. The file you pick becomes the target. Clicking the target name in the header "
          "opens the same dialog.")
        .target("kit.header_menu.Target")
        .focus("reengineer.menu.binary")
        .focus("reengineer.target_chip")
        .action("Click Target to see the item.")
        .missing(NO_MENU)
        .on_click()
        .press("kit.header_menu.Target");
    scene(t, IDLE "tool=1;", "Choose folders from the menu",
          "\"Choose folder...\" makes a whole folder the target. \"Analysis output...\" sets the folder for the "
          "results. Both open a folder dialog.")
        .target("kit.header_menu.Target")
        .focus("reengineer.menu.folder")
        .focus("reengineer.menu.output")
        .action("Click Target to see the items.")
        .missing(NO_MENU)
        .on_click()
        .press("kit.header_menu.Target");
    scene(t, IDLE "tool=1;", "Check the Target card",
          "The card shows the file name and size. A green strip means the file was found. \"Target not found\" means "
          "the path is wrong.")
        .target("reengineer.card.Target")
        .missing(NO_CARDS);
    scene(t, IDLE "tool=1;", "The output folder",
          "\"Analysis output\" is the folder where progress and reports are saved. Choose an empty folder of your own, "
          "never the game folder.")
        .target("reengineer.analyze.output")
        .action("Click Do it for me to fill in an example folder, or paste its path.")
        .path("reengineer/run_complete")
        .missing(NO_ROW)
        .on_state("reengineer.output_set")
        .wait_state("reengineer.idle")
        .request("reengineer.scene", "scan=0;output=run_complete;");
    scene(t, FINISHED_RUN "tool=1;prop=0;", "Open Analysis setup",
          "The other settings are in the right panel, under \"Analysis setup\".")
        .target("kit.proptab.ueng-props.Analysis setup")
        .focus("reengineer.inspector")
        .action("Click the middle tab, Analysis setup.")
        .missing("The tabs are icons beside the panel on the right edge.")
        .on_state("reengineer.prop.setup")
        .press("kit.proptab.ueng-props.Analysis setup");
    scene(t, FINISHED_RUN "tool=1;prop=1;", "The same folder, shown twice",
          "\"Output\" in \"Analysis setup\" is the same setting as \"Analysis output\" above the results. Changing one "
          "changes the other.")
        .target("reengineer.setup.output")
        .focus("reengineer.analyze.output")
        .missing(NO_SETUP);
    scene(t, FINISHED_RUN "tool=1;prop=1;", "Ghidra",
          "Ghidra is a free program from another developer that turns machine code into readable code. ReEngineer runs "
          "it in the background for a full analysis, so it must be installed on your computer.")
        .target("reengineer.setup.ghidra")
        .missing(NO_SETUP);
    scene(t, FINISHED_RUN "tool=1;prop=1;", "Where Ghidra is",
          "\"Auto detect\" means ReEngineer looks for Ghidra when the analysis starts. Click the label to choose a "
          "folder yourself. The label then shows the version that was found, or \"Missing\".")
        .target("reengineer.setup.ghidra")
        .missing(NO_SETUP);
    scene(t, FINISHED_RUN "tool=1;prop=1;manual=0;", "Automatic or manual resources",
          "\"Auto\" lets the tool decide how much of your processor and memory to use, which is the best choice for "
          "most people. \"Manual\" shows the numbers so you can set them yourself.")
        .target("kit.segmented.resources")
        .action("Click Manual.")
        .missing(NO_SETUP)
        .on_state("reengineer.manual_on")
        .press("kit.segment.resources.Manual");
    scene(t, FINISHED_RUN "tool=1;prop=1;manual=1;", "The 3 numbers",
          "\"Files at the same time\" is how many files are studied together. \"Threads per file\" is how many "
          "processor threads each of them uses. \"Memory limit (MiB)\" is the memory limit, and 1024 MiB is 1 GiB. "
          "For a full analysis, 0 means automatic.")
        .target("reengineer.setup.workers")
        .focus("reengineer.setup.threads")
        .focus("reengineer.setup.memory")
        .missing(NO_SETUP);
    scene(t, FINISHED_RUN "tool=1;prop=1;manual=1;", "Back to automatic", "\"Auto\" hides the numbers again.")
        .target("kit.segmented.resources")
        .action("Click Auto.")
        .missing(NO_SETUP)
        .on_state("reengineer.manual_off")
        .press("kit.segment.resources.Auto");
    scene(t, FINISHED_RUN "tool=1;prop=1;manual=0;expanded=0;", "More options",
          "\"More options\" shows every path in 1 place: the Ghidra folder, the target, the findings database and "
          "the report file. \"Fewer options\" hides them again.")
        .target("reengineer.setup.more")
        .focus("reengineer.inspector")
        .action("Click More options.")
        .missing(NO_SETUP)
        .on_state("reengineer.expanded")
        .press("reengineer.setup.more");
    scene(t, FINISHED_RUN "tool=1;prop=1;expanded=1;", "Type the Ghidra folder",
          "\"Ghidra installation\" is the same setting as the \"Ghidra\" label above it. Paste the path of your Ghidra "
          "folder here, or leave the box empty to let ReEngineer look for it.")
        .target("reengineer.setup.ghidra_path")
        .focus("reengineer.setup.ghidra")
        .missing(NO_EXPANDED);
    scene(t, FINISHED_RUN "tool=1;prop=1;expanded=1;", "The findings database",
          "\"Findings database\" is the file that stores the functions, text and links that were found. SQLite "
          "is a common format that keeps a database in 1 file. If the box is empty, ReEngineer looks for the database "
          "that your own analyses fill. The lessons use a small example database.")
        .target("reengineer.setup.database")
        .missing(NO_SETUP);
    scene(t, FINISHED_RUN "tool=1;prop=1;expanded=1;", "Open another database",
          "\"Findings database...\" in the \"Findings\" menu opens a file dialog for the same setting. Use it to "
          "search the results of another analysis. It only selects the file and does not change it.")
        .target("kit.header_menu.Findings")
        .focus("reengineer.menu.database")
        .focus("reengineer.setup.database")
        .action("Click Findings to see the item.")
        .missing(NO_MENU)
        .on_click()
        .press("kit.header_menu.Findings");
}

// ------------------------------------------------------------------------------------------------ 3 catalog
RSR_TUTORIAL("reengineer.catalog", "reengineer", "Quick scan: list the program files in a folder", "List every "
                                                                                                   "program file in "
                                                                                                   "a folder, "
                                                                                                   "without Ghidra.")
{
    t.examples("reengineer");
    scene(t, IDLE "tool=0;", "What a catalog is",
          "A game folder can hold many program files, which are also called modules. A catalog is a list of all the "
          "modules in a folder, with facts about each one.")
        .target("reengineer.tool.catalog")
        .missing(NO_TOOL);
    scene(t, IDLE "tool=0;", "When to use it",
          "A catalog is quick and does not need Ghidra. Make one first to find out which file is worth a full "
          "analysis.")
        .target("reengineer.tool.catalog")
        .missing(NO_TOOL);
    scene(t, IDLE "tool=1;scan=1;", "Choose Quick", "\"Quick\" only lists modules. The main button changes to "
                                                    "\"List modules\".")
        .target("kit.segmented.scan")
        .focus("reengineer.hero")
        .action("Click Quick.")
        .missing(NO_HERO)
        .on_state("reengineer.scan.quick")
        .press("kit.segment.scan.Quick");
    scene(t, IDLE "tool=1;scan=0;input=;", "Pick a folder, not a file",
          "A catalog needs a folder as its target. The example folder holds 1 real program, 1 text file, and 1 text "
          "file that is only named like a module.")
        .target("reengineer.analyze.input")
        .path("reengineer/program_folder")
        .action("Paste the example path into Binary or folder, or click Do it for me.")
        .missing(NO_ROW)
        .on_state("reengineer.target_folder")
        .wait_state("reengineer.idle")
        .request("reengineer.scene", "input=program_folder;");
    scene(t, IDLE "tool=1;scan=0;input=program_folder;", "Use a new output folder",
          "For a catalog, the output folder must not exist yet and must be outside the target folder. The tool creates "
          "it. If the folder already exists, the job stops with an error, so nothing old is replaced. Give each "
          "catalog a new name.")
        .target("reengineer.analyze.output")
        .action("Click Do it for me to fill in a new folder name.")
        .missing(NO_ROW)
        .on_state("reengineer.output_new")
        .wait_state("reengineer.idle")
        .request("reengineer.scene", "newoutput=catalog;");
    scene(t, IDLE "tool=1;scan=0;input=program_folder;newoutput=catalog;manual=0;prop=1;", "Show the number of files",
          "\"Files at the same time\" is how many files are read together. On \"Auto\" the catalog uses every "
          "processor thread. On a processor with many threads it can then stop with a message about memory, so here "
          "we set a number.")
        .target("kit.segmented.resources")
        .action("Click Manual.")
        .missing(NO_SETUP)
        .on_state("reengineer.manual_on")
        .press("kit.segment.resources.Manual");
    scene(t, IDLE "tool=1;scan=0;input=program_folder;newoutput=catalog;manual=1;prop=1;", "Set the number of files",
          "4 is plenty for a small folder. The number must not be higher than the number of threads your processor "
          "has.")
        .target("reengineer.setup.workers")
        .action("Type 4 in Files at the same time.")
        .missing(NO_SETUP)
        .on_state("reengineer.workers_set")
        .type("reengineer.setup.workers", "4");
    scene(t, IDLE "tool=1;scan=0;input=program_folder;newoutput=catalog;manual=1;", "Start the catalog",
          "The job reads the folder and writes its lists to the output folder, inside the tutorial workspace. You "
          "start this job yourself, or you can skip the step.")
        .need("reengineer.workers_set", "Choose Manual in Analysis setup and type 4 in Files at the same time first.")
        .target("kit.button.List modules")
        .focus("reengineer.hero")
        .action("Click List modules and wait for the job to end.")
        .missing(NO_HERO)
        .on_state("reengineer.catalog_done");
    t.step("The files it made",
           "\"catalog.json\" holds all the data. \"modules.csv\" opens in any spreadsheet program. \"overview.html\" "
           "opens in a web browser and has a filter box.")
        .open("reengineer.scene", "tool=1;")
        .target("reengineer.analyze.output")
        .missing(NO_ROW);
    t.step("See the answer", "The log shows the answer from the last job.")
        .open("reengineer.scene", "tool=1;log=0;")
        .target("kit.header.log")
        .action("Click Log in the header.")
        .missing(NO_LOG)
        .on_state("reengineer.log_open")
        .press("kit.header.log");
    t.step("Read the answer",
           "If you ran the catalog, \"moduleCount\" is the number of modules found. \"rejected\" counts files that are "
           "named like a module but are not one. A catalog does not fill the list of functions or the \"Modules\" "
           "panel. Those belong to a full analysis.")
        .open("reengineer.scene", "tool=1;log=1;")
        .target("reengineer.log")
        .missing("The log is at the bottom of the page. Click Log in the header to open it.");
    scene(t, IDLE "tool=3;scan=0;", "The List modules tool",
          "The \"List modules\" icon shows a button for the same job. It starts the job whatever \"Scan\" is set to.")
        .target("reengineer.catalog.run")
        .missing(NO_ROW);
    scene(t, IDLE "tool=3;scan=0;", "Back to Full", "Set the scan back to \"Full\" when you want a complete analysis.")
        .target("kit.segmented.scan")
        .focus("reengineer.hero")
        .action("Click Full.")
        .missing(NO_HERO)
        .on_state("reengineer.scan.full")
        .press("kit.segment.scan.Full");
}

// ------------------------------------------------------------------------------------------------ 4 analyze
RSR_TUTORIAL("reengineer.analyze", "reengineer", "Run a full analysis and follow it", "What the main job does and "
                                                                                      "how to read its state.")
{
    t.examples("reengineer");
    scene(t, IDLE "tool=1;scan=1;", "What a full analysis does",
          "A full analysis uses Ghidra to find the functions in each program file and turn them into readable code. "
          "This is called decompiling. A large program can take a long time. The program being studied is never "
          "started.")
        .target("reengineer.hero")
        .missing(NO_HERO);
    scene(t, IDLE "tool=1;scan=1;", "What you get",
          "Details such as variable names are usually lost when a program is built. The result, called pseudocode, is "
          "therefore a close reconstruction and not the original source code.")
        .target("reengineer.hero")
        .missing(NO_HERO);
    scene(t, IDLE "tool=1;scan=1;manual=0;prop=0;", "Quick, Full or Custom",
          "\"Quick\" only lists modules. \"Full\" runs the Ghidra analysis. \"Custom\" is the full analysis with "
          "resource numbers you set yourself, and it opens the setup panel on the right.")
        .target("kit.segmented.scan")
        .focus("reengineer.hero")
        .focus("reengineer.inspector")
        .action("Click Custom.")
        .missing(NO_HERO)
        .on_state("reengineer.scan.custom")
        .press("kit.segment.scan.Custom");
    scene(t, IDLE "tool=1;scan=2;manual=1;prop=1;", "Go back to Full", "\"Full\" is the right choice for most work.")
        .target("kit.segmented.scan")
        .focus("reengineer.hero")
        .action("Click Full.")
        .missing(NO_HERO)
        .on_state("reengineer.scan.full")
        .press("kit.segment.scan.Full");
    scene(t, IDLE "tool=1;scan=1;manual=1;prop=1;", "Also reset the resources",
          "\"Resources\" stays on \"Manual\" after you leave \"Custom\". Set it back to \"Auto\" to let the tool "
          "decide again.")
        .target("kit.segmented.resources")
        .action("Click Auto.")
        .missing(NO_SETUP)
        .on_state("reengineer.manual_off")
        .press("kit.segment.resources.Auto");
    scene(t, IDLE "tool=1;scan=1;", "The start button",
          "\"Run analysis\" starts the job. It is grey until a target and an output folder are set, and while "
          "another job runs. Here it is grey because this lesson leaves the output folder empty.")
        .target("kit.button.Run analysis")
        .focus("reengineer.hero")
        .missing(NO_HERO);
    scene(t, IDLE "tool=1;scan=1;", "Why we do not run it here",
          "A real run needs Ghidra and adds its results to your own findings database. This lesson shows prepared "
          "results instead.")
        .target("kit.button.Run analysis")
        .focus("reengineer.hero")
        .missing(NO_HERO);
    scene(t, FINISHED_RUN "tool=2;", "A finished run",
          "This is what a finished run looks like. \"Findings are up to date\" means every file was handled. The "
          "\"Findings\" card shows how many functions are known.")
        .target("reengineer.hero")
        .focus("reengineer.card.Findings")
        .missing(NO_HERO);
    scene(t, EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=run_partial;scan=0;hero=1;tool=2;", "A run with gaps",
          "\"Analysis finished with gaps\" means that some files failed. You can still use the rest. Run the analysis "
          "again to retry the failed files. Results that did not change are reused.")
        .target("reengineer.hero")
        .missing(NO_HERO);
    scene(t, IDLE "tool=1;prop=2;", "Before the first run",
          "\"Modules\" lists the files of a run. \"No run in the output folder yet\" means that the output folder "
          "holds no saved progress, or that no output folder is set.")
        .target("reengineer.inspector")
        .missing("Modules is the last part of the panel on the right edge. Click its third tab.");
    scene(t, EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=run_partial;scan=0;hero=1;tool=2;prop=0;", "See which file "
                                                                                                 "failed",
          "The \"Analyze\" card opens the \"Modules\" part of the right panel.")
        .target("reengineer.card.Analyze")
        .focus("reengineer.inspector")
        .action("Click the Analyze card.")
        .missing(NO_CARDS)
        .on_state("reengineer.prop.modules")
        .press("reengineer.card.Analyze");
    scene(t, EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=run_partial;scan=0;hero=1;tool=1;prop=2;", "Read the list of "
                                                                                                 "modules",
          "A check mark means done, and an error mark means failed. Here lantern_lights.dll failed. Hover over a name "
          "to read its exact state.")
        .target("reengineer.module.lantern_lights.dll")
        .focus("reengineer.inspector")
        .missing("Modules is the last part of the panel on the right edge. Click its third tab.");
    scene(t, EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=run_stopped;scan=0;hero=1;tool=1;", "A run that was interrupted",
          "\"Last run stopped early\" appears when the computer or the tool was closed during a run. Nothing is "
          "broken. To continue, start the analysis again with the same target and folder.")
        .target("reengineer.hero")
        .missing(NO_HERO);
    scene(t, EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=run_partial;scan=0;hero=1;tool=1;", "Progress while it runs",
          "During a run, the bar and percentage show how many functions are done. In a wide window, an estimate such "
          "as \"about 6 min left\" can appear after a few seconds.")
        .target("reengineer.hero")
        .focus("reengineer.status")
        .missing(NO_HERO);
    scene(t, EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=run_partial;scan=0;hero=1;tool=1;", "Stopping a run",
          "While an analysis runs, a \"Cancel\" button appears beside the start button. It puts a small file named "
          "CANCEL in the output folder, which asks the job to stop. The job stops at its next check, so this can take "
          "a moment. Results that were already saved are kept.")
        .target("reengineer.hero")
        .missing(NO_HERO);
    scene(t, IDLE "tool=1;scan=1;", "Stop from the menu",
          "\"Cancel analysis\" in the \"Target\" menu does the same as the \"Cancel\" button. It is grey here "
          "because nothing runs.")
        .target("kit.header_menu.Target")
        .focus("reengineer.menu.cancel")
        .action("Click Target to see the item.")
        .missing(NO_MENU)
        .on_click()
        .press("kit.header_menu.Target");
    scene(t, EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=;hero=0;log=0;tool=1;scan=1;", "The button in the header",
          "When the status area is shrunk to a strip, the main button moves to the header. It reads \"Run analysis\", "
          "or \"Cancel analysis\" while an analysis runs.")
        .target("kit.header.primary")
        .missing("The button is at the right end of the header. It is only there while the status area is a strip.");
}

// ------------------------------------------------------------------------------------------------ 5 search
RSR_TUTORIAL("reengineer.search", "reengineer", "Search the findings", "Find functions by their code, text or name.")
{
    t.examples("reengineer");
    scene(t, IDLE "tool=0;rows=0;decompiled=0;", "What the findings are",
          "Findings are everything the analysis stored: functions, their code, the text inside the program, and which "
          "function uses which. The example database describes a made-up lantern program with 8 functions.")
        .target("reengineer.card.Findings")
        .missing(NO_CARDS);
    scene(t, IDLE "tool=0;rows=0;", "Go to the search box",
          "The \"Search findings\" icon puts the cursor in the search box. So does the S key.")
        .target("reengineer.tool.search")
        .focus("kit.search.##q")
        .action("Press S or click the Search findings icon.")
        .missing(NO_TOOL)
        .on_state("reengineer.showing.search")
        .press("reengineer.tool.search");
    scene(t, SEARCH_PAGE "rows=0;expect=battery;", "Type a word", "Searches ignore upper and lower case.")
        .target("kit.search.##q")
        .action("Type battery.")
        .missing(NO_SEARCH)
        .on_state("reengineer.query_expected")
        .type("kit.search.##q", "battery");
    scene(t, SEARCH_PAGE "mode=1;rows=0;expect=battery;", "Choose where to look",
          "\"Pseudocode\" searches the readable code. \"Strings\" searches the text stored in the program, such as "
          "messages and file names. \"Symbols\" searches names. A symbol is a name that belongs to a function.")
        .target("kit.segmented.mode")
        .action("Click Pseudocode.")
        .missing(NO_SEARCH)
        .on_state("reengineer.mode.pseudocode")
        .press("kit.segment.mode.Pseudocode");
    scene(t, SEARCH_PAGE "mode=0;rows=0;expect=battery;", "Search",
          "The search only reads the database. The results appear in the list below.")
        .target("kit.icon_button.submit")
        .focus("kit.search.##q")
        .focus("reengineer.list")
        .action("Click the magnifier, or press Enter in the box. The box must say battery.")
        .missing(NO_SEARCH)
        .on_state("reengineer.results_expected")
        .type("kit.search.##q", "battery")
        .wait_state("reengineer.idle")
        .request("reengineer.scene", "do=search;")
        .wait_state("reengineer.results_expected");
    scene(t, SEARCH_PAGE, "Read the list",
          "Each line is 1 function. \"Name\" is its name. \"Hits\" is how many lines of its code contain your word.")
        .target("reengineer.list")
        .missing(NO_LIST);
    scene(t, SEARCH_PAGE, "Addresses",
          "\"Address\" is the position of the function in the program. It is a hexadecimal number, which is written "
          "with the digits 0 to 9 and the letters a to f. Here such numbers start with 0x.")
        .target("reengineer.list")
        .missing(NO_LIST);
    scene(t, SEARCH_PAGE, "Show more columns",
          "Right-click a column title to choose which columns are shown. \"Module\" and \"Status\" are hidden at "
          "first. \"Status\" tells you whether readable code was recovered. Drag the line between 2 titles to change a "
          "column's width.")
        .target("reengineer.list")
        .missing(NO_LIST);
    scene(t, SEARCH_PAGE, "The Module column",
          "\"Module\" is the file the function belongs to. When you study a whole folder, it tells "
          "you which program a result comes from. If the database does not hold the name, as here, the column shows "
          "the file's fingerprint, a long number.")
        .target("reengineer.list")
        .missing(NO_LIST);
    scene(t, SEARCH_PAGE "mode=0;", "Search the text instead",
          "Text is often the quickest way into an unknown program, because messages hint at what the code around them "
          "does.")
        .target("kit.segmented.mode")
        .action("Click Strings.")
        .missing(NO_SEARCH)
        .on_state("reengineer.mode.strings")
        .press("kit.segment.mode.Strings");
    scene(t, SEARCH_PAGE "mode=1;rows=0;expect=lantern;", "Search for text",
          "\"Name\" now shows the text. \"Function\" names a function that uses it, and \"Hits\" counts the uses.")
        .target("kit.search.##q")
        .focus("kit.icon_button.submit")
        .focus("reengineer.list")
        .action("Type Lantern and press Enter.")
        .missing(NO_SEARCH)
        .on_state("reengineer.results_expected")
        .type("kit.search.##q", "Lantern")
        .wait_state("reengineer.idle")
        .request("reengineer.scene", "do=search;")
        .wait_state("reengineer.results_expected");
    scene(t, SEARCH_PAGE "mode=1;", "Search names only", "\"Symbols\" lists only the functions whose name contains "
                                                           "your word.")
        .target("kit.segmented.mode")
        .action("Click Symbols.")
        .missing(NO_SEARCH)
        .on_state("reengineer.mode.symbols")
        .press("kit.segment.mode.Symbols");
    scene(t, SEARCH_PAGE "mode=2;rows=0;expect=lantern_set;", "Search by name",
          "In the example, 2 functions have lantern_set in their name.")
        .target("kit.search.##q")
        .focus("kit.icon_button.submit")
        .focus("reengineer.list")
        .action("Type lantern_set and press Enter.")
        .missing(NO_SEARCH)
        .on_state("reengineer.results_expected")
        .type("kit.search.##q", "lantern_set")
        .wait_state("reengineer.idle")
        .request("reengineer.scene", "do=search;")
        .wait_state("reengineer.results_expected");
    scene(t, SEARCH_PAGE, "Change mode, then search again",
          "Changing the mode does not start a new search. After you change the mode or the word, press Enter again.")
        .target("kit.icon_button.submit")
        .focus("kit.segmented.mode")
        .missing(NO_SEARCH);
    scene(t, SEARCH_PAGE "mode=0;decompiled=0;", "Only recovered functions",
          "\"Decompiled only\" hides functions without complete readable code. In the example it hides lantern_blink. "
          "It also hides text results from \"Strings\", because text has no code.")
        .need("reengineer.example_rows", "This step needs the results of the example search.")
        .target("kit.header_menu.Findings")
        .focus("reengineer.menu.decompiled")
        .focus("reengineer.list")
        .action("Open Findings in the header and click Decompiled only.")
        .missing("Findings is in the header at the top of the module.")
        .on_state("reengineer.decompiled_on")
        .press("kit.header_menu.Findings")
        .press("reengineer.menu.decompiled");
    scene(t, SEARCH_PAGE "decompiled=1;", "Show everything again",
          "While the filter is on, a check box with the same name appears in the search row. Clear it to see every "
          "result.")
        .target("reengineer.search.decompiled")
        .focus("reengineer.list")
        .action("Click the check box Decompiled only.")
        .missing(NO_SEARCH)
        .on_state("reengineer.decompiled_off")
        .press("reengineer.search.decompiled");
    scene(t, SEARCH_PAGE, "Tagged only",
          "A tag is a label on a result. \"Tagged only\" keeps only the results that have one. It is grey when the "
          "current results have no tags, as here.")
        .target("reengineer.search.tagged")
        .missing(NO_SEARCH);
    scene(t, SEARCH_PAGE "rows=0;", "When the list is empty",
          "\"Type a word and press Enter.\" means the database is ready but the list is empty. \"A filter hides "
          "every result.\" means there are results, but the filters leave none. \"Nothing to search yet. Run an "
          "analysis first.\" means there is no database.")
        .target("reengineer.list")
        .missing(NO_LIST);
}

// ------------------------------------------------------------------------------------------------ 6 code
RSR_TUTORIAL("reengineer.code", "reengineer", "Read a function", "Open a function, understand its code, then copy or "
                                                                 "save it.")
{
    t.examples("reengineer");
    scene(t, SEARCH_PAGE "code=0;select=0;", "The empty code panel",
          "\"No function selected\" means that no line in the list is selected, so there is no code to show yet.")
        .target("reengineer.code")
        .focus("reengineer.list")
        .missing(NO_CODE);
    scene(t, SEARCH_PAGE "code=0;decompiled=0;select=0;", "Select a function", "Click a line in the list to open its "
                                                                               "code on the right.")
        .need("reengineer.example_rows", "This step needs the results of the example search.")
        .target("reengineer.row.lantern_set_brightness")
        .focus("reengineer.list")
        .focus("reengineer.code")
        .action("Click lantern_set_brightness.")
        .missing(NO_LIST)
        .on_state("reengineer.example_selected")
        .press("reengineer.row.lantern_set_brightness");
    scene(t, SEARCH_PAGE "code=0;", "The first line",
          "The first line gives the name of the function. The round brackets hold the values it receives. This "
          "function receives a lantern and a number named percent.")
        .need("reengineer.example_selected", "This step needs a selected function.")
        .target("reengineer.code.body")
        .focus("reengineer.code")
        .missing(NO_CODE);
    scene(t, SEARCH_PAGE "code=0;", "How to read the rest",
          "The code between the curly brackets runs from top to bottom. \"if\" makes a choice. \"for\" and \"while\" "
          "repeat code. \"return\" ends the function and can give back a value.")
        .need("reengineer.example_selected", "This step needs a selected function.")
        .target("reengineer.code.body")
        .focus("reengineer.code")
        .missing(NO_CODE);
    scene(t, SEARCH_PAGE "code=0;", "The colours",
          "Purple words belong to the language. Green is text, orange is a number, and grey is a comment for the "
          "reader. A name in the accent colour followed by a round bracket is a call: the function runs another "
          "function.")
        .need("reengineer.example_selected", "This step needs a selected function.")
        .target("reengineer.code.body")
        .focus("reengineer.code")
        .missing(NO_CODE);
    scene(t, SEARCH_PAGE "code=0;", "Names you will meet",
          "Ghidra makes up names such as FUN_140001600 or iVar1 when the real name is unknown. In the list, a name "
          "that starts with sub_ is made from the address. Use nearby text and calls to work out what such a function "
          "does.")
        .need("reengineer.example_selected", "This step needs a selected function.")
        .target("reengineer.code.body")
        .focus("reengineer.list")
        .missing(NO_CODE);
    scene(t, SEARCH_PAGE "code=0;", "Copy the code",
          "The copy icon puts the whole function on the clipboard, ready to paste into any text editor. This replaces "
          "what is on the clipboard now, so skip the step if you still need that.")
        .need("reengineer.example_selected", "This step needs a selected function.")
        .target("kit.icon_button.copy")
        .focus("reengineer.code")
        .action("Click the copy icon.")
        .missing(NO_CODE)
        .on_click();
    scene(t, SEARCH_PAGE "code=0;", "Save the code",
          "The next icon, \"Save pseudocode as...\", opens a save dialog and writes the function to a text file that "
          "you name. This is useful for keeping notes. You do not need to save anything now.")
        .need("reengineer.example_selected", "This step needs a selected function.")
        .target("kit.icon_button.export")
        .focus("reengineer.code")
        .missing(NO_CODE);
    scene(t, SEARCH_PAGE "code=0;", "The other 2 tabs",
          "\"Xrefs\" shows what uses this function and has its own tutorial. \"Runtime\" shows the last answer from "
          "the runtime debugger.")
        .target("kit.segmented.code-tabs")
        .focus("reengineer.code")
        .action("Click Runtime.")
        .missing(NO_CODE)
        .on_state("reengineer.codetab.runtime")
        .press("kit.segment.code-tabs.Runtime");
    scene(t, SEARCH_PAGE "code=2;", "Back to the code", "\"Pseudocode\" shows the code of the selected function again.")
        .target("kit.segmented.code-tabs")
        .focus("reengineer.code")
        .action("Click Pseudocode.")
        .missing(NO_CODE)
        .on_state("reengineer.codetab.pseudocode")
        .press("kit.segment.code-tabs.Pseudocode");
}

// ------------------------------------------------------------------------------------------------ 7 callers
RSR_TUTORIAL("reengineer.callers", "reengineer", "Find who calls a function", "Follow the links between functions, "
                                                                              "as a list and as a graph.")
{
    t.examples("reengineer");
    scene(t, SEARCH_PAGE "code=0;", "What a cross reference is",
          "A cross reference, or xref, is a place in the program that refers to another place. When function A calls "
          "function B, A is the caller. Callers help you see when and why a function is used.")
        .target("kit.segmented.code-tabs")
        .missing(NO_CODE);
    scene(t, SEARCH_PAGE "code=0;", "Open Xrefs", "The \"Xrefs\" tab shows the links to the selected function.")
        .need("reengineer.example_selected", "This step needs a selected function.")
        .target("kit.segmented.code-tabs")
        .focus("reengineer.code")
        .action("Click Xrefs.")
        .missing(NO_CODE)
        .on_state("reengineer.codetab.xrefs")
        .press("kit.segment.code-tabs.Xrefs");
    scene(t, SEARCH_PAGE "code=1;refs=0;", "Find the callers", "ReEngineer reads the links from the database and "
                                                               "changes nothing.")
        .need("reengineer.example_selected", "This step needs a selected function.")
        .target("kit.button.Find callers")
        .focus("reengineer.code")
        .action("Click Find callers.")
        .missing("Find callers is in the code panel on the right, on the Xrefs tab.")
        .on_state("reengineer.example_callers")
        .wait_state("reengineer.idle")
        .request("reengineer.scene", "do=callers;")
        .wait_state("reengineer.example_callers");
    scene(t, SEARCH_PAGE "code=1;", "Read the links",
          "Each line shows the address the link comes from, the word \"to\", the address of your function, and the "
          "kind of link. A kind with CALL in it means that the function is called there. Selecting another function "
          "clears this list.")
        .need("reengineer.example_callers", "This step needs the callers of the example function.")
        .target("reengineer.code.body")
        .focus("reengineer.code")
        .missing(NO_CODE);
    scene(t, SEARCH_PAGE "code=1;", "See it as a graph", "\"Call graph\" draws the same links as boxes and lines.")
        .need("reengineer.example_callers", "This step needs the callers of the example function.")
        .target("kit.segmented.view")
        .action("Click Call graph.")
        .missing("List and Call graph are at the right end of the search row.")
        .on_state("reengineer.view.graph")
        .press("kit.segment.view.Call graph");
    scene(t, EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=;tool=2;view=1;", "Read the graph",
          "Your function is the highlighted box on the right. The boxes on the left are the places that refer to it. "
          "The number of boxes depends on the height of the panel, so the \"Xrefs\" list can hold more.")
        .need("reengineer.example_callers", "This step needs the callers of the example function.")
        .target("reengineer.graph")
        .missing("Click Call graph at the right end of the search row.");
    scene(t, SEARCH_PAGE "view=1;select=0;", "A graph without a function",
          "\"Select a function to see its callers.\" appears when no line is selected. Go back to \"List\" and click a "
          "function first.")
        .target("reengineer.graph")
        .focus("kit.segmented.view")
        .missing("Click Call graph at the right end of the search row.");
    scene(t, EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=;tool=2;view=1;", "Load the callers first",
          "The graph only shows callers that \"Find callers\" has loaded. If it says \"No callers loaded\", choose "
          "\"Find callers\" in the \"Findings\" menu.")
        .target("kit.segmented.view")
        .focus("kit.header_menu.Findings")
        .action("Click List to go back.")
        .missing("List and Call graph are at the right end of the search row.")
        .on_state("reengineer.view.list")
        .press("kit.segment.view.List");
}

// ------------------------------------------------------------------------------------------------ 8 artifact
RSR_TUTORIAL("reengineer.artifact", "reengineer", "Inspect 1 file without running it", "Get the facts and "
                                                                                       "fingerprint of a single file.")
{
    t.examples("reengineer");
    scene(t, IDLE "tool=0;", "What you can inspect",
          "This tool gives the facts about any single file: a Windows program, a ZIP archive, a Linux "
          "program (ELF) or a WebAssembly program (WASM). Inspecting only reads the file. It starts nothing, unpacks "
          "nothing to disk and does not need Ghidra.")
        .target("reengineer.tool.artifact")
        .missing(NO_TOOL);
    scene(t, IDLE "tool=0;", "Open the tool", "The icon is named \"Inspect file\", and its key is I.")
        .target("reengineer.tool.artifact")
        .action("Press I or click the Inspect file icon.")
        .missing(NO_TOOL)
        .on_state("reengineer.showing.artifact")
        .press("reengineer.tool.artifact");
    scene(t, IDLE "tool=4;report=;", "The file it reads",
          "The tool inspects the current target, whose name is in the header. In this lesson it is the example "
          "program. Click the name to choose another file.")
        .target("reengineer.target_chip")
        .missing("The name of the target is in the header, after the menus.");
    scene(t, IDLE "tool=4;report=;", "Name the report",
          "\"Report file (JSON)\" is the file that will be written. JSON is a text format for data. The icon only "
          "offers files that already exist, so type the full path for a new file. An existing file with that name is "
          "replaced.")
        .target("reengineer.artifact.report")
        .path("reengineer/artifact_report.json")
        .action("Paste the example path into the field, or click Do it for me.")
        .missing(NO_ROW)
        .on_state("reengineer.report_named")
        .wait_state("reengineer.idle")
        .request("reengineer.scene", "report=artifact_report.json;");
    scene(t, IDLE "tool=4;report=artifact_report.json;", "Inspect",
          "The job writes the report to the tutorial workspace. The button is grey while the target or the report path "
          "is missing. You can also skip this step.")
        .target("kit.button.Inspect file")
        .focus("reengineer.artifact.report")
        .action("Click Inspect file and wait for the job to end.")
        .missing(NO_ROW)
        .on_state("reengineer.artifact_done");
    t.step("Open the answer", "The log shows the answer from the last job.")
        .open("reengineer.scene", "tool=4;log=0;")
        .target("kit.header.log")
        .action("Click Log in the header.")
        .missing(NO_LOG)
        .on_state("reengineer.log_open")
        .press("kit.header.log");
    t.step("Read the answer",
           "If you ran the job, you see the format, size and SHA-256 of the file. A SHA-256 is a fingerprint of 64 "
           "characters. If 2 files have the same fingerprint, their content is the same. For a ZIP archive, the answer "
           "also lists the files inside it.")
        .open("reengineer.scene", "tool=4;log=1;")
        .target("reengineer.log")
        .missing("The log is at the bottom of the page. Click Log in the header to open it.");
}

// ------------------------------------------------------------------------------------------------ 9 debugger
RSR_TUTORIAL("reengineer.debugger", "reengineer", "The runtime debugger", "What the debugger needs, what it does and "
                                                                          "how it is locked.")
{
    t.examples("reengineer");
    scene(t, IDLE "tool=0;shield=0;", "What a debugger does",
          "The tools so far only read files. A debugger looks at a program while it runs. It can pause the program and "
          "show what it is doing at that moment. Only use it on programs you are allowed to study.")
        .target("reengineer.card.Runtime")
        .missing(NO_CARDS);
    scene(t, IDLE "tool=0;shield=0;", "Open the debugger",
          "The fields of the debugger appear above the results, and the right panel shows \"Runtime protection\". The "
          "D key opens the same fields.")
        .target("reengineer.card.Runtime")
        .action("Click the Runtime card.")
        .missing(NO_CARDS)
        .on_state("reengineer.showing.debugger")
        .press("reengineer.card.Runtime");
    scene(t, IDLE "tool=5;prop=0;shield=0;", "Runtime protection",
          "Both switches start off, so nothing can start a program or connect to one by accident. \"Launch or attach\" "
          "allows ReEngineer to start the target or connect to a running program. Your own setting returns when the "
          "tutorial ends.")
        .target("reengineer.shield.launch")
        .focus("reengineer.shieldcard.launch")
        .focus("reengineer.card.Runtime")
        .action("Click the switch beside Launch or attach.")
        .missing(NO_PROTECTION)
        .on_state("reengineer.launch_allowed");
    scene(t, IDLE "tool=5;prop=0;", "The same switch in the menu",
          "\"Allow launch or attach\" in the \"Runtime\" menu is the same setting. A check mark beside it means it "
          "is on.")
        .target("kit.header_menu.Runtime")
        .focus("reengineer.menu.launch")
        .focus("reengineer.shieldcard.launch")
        .action("Click Runtime to see the item.")
        .missing(NO_MENU)
        .on_click()
        .press("kit.header_menu.Runtime");
    scene(t, IDLE "tool=5;prop=0;", "Debug registers",
          "A debug register is a small slot in the processor that can watch 1 memory address. \"Debug registers\" "
          "allows up to 4 of these watches. You only need them for a watch plan, which comes later.")
        .target("reengineer.shieldcard.registers")
        .missing(NO_PROTECTION);
    scene(t, IDLE "tool=5;prop=0;", "Debug registers in the menu",
          "\"Allow debug registers\" in the \"Runtime\" menu is the same setting as the second switch. Nothing "
          "starts when you turn it on.")
        .target("kit.header_menu.Runtime")
        .focus("reengineer.menu.registers")
        .focus("reengineer.shieldcard.registers")
        .action("Open Runtime and click Allow debug registers.")
        .missing(NO_MENU)
        .on_state("reengineer.registers_allowed");
    scene(t, IDLE "tool=5;prop=0;", "What Allowed means",
          "The \"Runtime\" card says \"Allowed\" while at least 1 of the 2 switches is on. This means that the "
          "runtime tools are allowed to work, not that a program was started.")
        .target("reengineer.card.Runtime")
        .focus("reengineer.inspector")
        .missing(NO_CARDS);
    scene(t, IDLE "tool=5;", "Which program",
          "Every running program has a number called a process ID. Windows Task Manager shows it on the \"Details\" "
          "page. Type it in \"Process ID\" to connect to that program, or leave the box empty to start the target "
          "file instead.")
        .target("reengineer.debug.pid")
        .missing(NO_ROW);
    scene(t, IDLE "tool=5;", "The fingerprint check",
          "\"Expected SHA-256\" is the fingerprint of the program file. The debugger refuses any other file, so "
          "addresses always belong to the right version. Leave it empty to take it from the target. If you fill it "
          "in, it must be exactly 64 characters.")
        .target("reengineer.debug.hash")
        .action("Click Do it for me. The example text only has the right length and is not a real fingerprint.")
        .missing(NO_ROW)
        .on_state("reengineer.hash_length")
        .type("reengineer.debug.hash", "0000000000000000000000000000000000000000000000000000000000000000");
    scene(t, IDLE "tool=5;", "How long",
          "\"Seconds\" is the longest time the session can last, from 1 to 600. After that the debugger disconnects. "
          "If the box is empty, 30 is used.")
        .target("reengineer.debug.seconds")
        .missing(NO_ROW);
    scene(t, IDLE "tool=5;args=arguments.json;", "Arguments",
          "\"Start options (JSON)\" is optional. It is a text file with the options a program receives when it starts, "
          "written as a JSON list such as [\"-windowed\"]. It only matters when the debugger starts the program.")
        .target("reengineer.debug.args")
        .path("reengineer/arguments.json")
        .missing(NO_ROW);
    scene(t, IDLE "tool=5;probes=probe_plan.json;", "Watch plan",
          "\"Watch plan (JSON)\" is optional. It lists 1 to 4 places to watch. If you use a plan, \"Debug registers\" "
          "must be on as well.")
        .target("reengineer.debug.probes")
        .path("reengineer/probe_plan.json")
        .missing(NO_ROW);
    scene(t, IDLE "tool=5;probes=probe_plan.json;", "What a watch plan contains",
          "Each entry names the module, its SHA-256 and the address inside the module. That address is called an RVA. "
          "It counts from the start of the module, not from the start of memory. Open the example file in a text "
          "editor to see 1 entry.")
        .target("reengineer.debug.probes")
        .path("reengineer/probe_plan.json")
        .missing(NO_ROW);
    scene(t, IDLE "tool=5;manual=1;prop=1;", "Check the memory setting",
          "The debugger uses up to 1024 MiB of memory. To change that, set \"Resources\" to \"Manual\" in \"Analysis "
          "setup\" and type a number from 128 to 32768 in \"Memory limit (MiB)\".")
        .target("reengineer.setup.memory")
        .action("Type 1024 in Memory limit (MiB).")
        .missing(NO_SETUP)
        .on_state("reengineer.memory_valid")
        .type("reengineer.setup.memory", "1024");
    scene(t, IDLE "tool=5;prop=1;", "Check the output folder",
          "The debugger also needs an output folder that does not exist yet. Type a new name in \"Output\". Do not "
          "use the folder of an analysis.")
        .target("reengineer.setup.output")
        .missing(NO_SETUP);
    scene(t, IDLE "tool=5;", "Start",
          "\"Start runtime debugger\" starts the target file, or connects to the process ID you entered. It is grey "
          "here because this lesson leaves the output folder empty, so nothing is started now.")
        .target("kit.button.Start runtime debugger")
        .missing(NO_ROW);
    scene(t, EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=debug_example;scan=0;tool=5;", "Pause and resume",
          "These buttons work while a session is open. \"Pause\" halts the program, \"Resume\" lets it run again, "
          "and \"Stop\" ends the session. This is a prepared example with no program behind it.")
        .target("kit.button.Pause")
        .focus("kit.button.Resume")
        .focus("kit.button.Stop")
        .missing(NO_ROW);
    scene(t, EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=debug_example;scan=0;tool=5;", "Step and registers",
          "\"Step\" runs a single machine instruction, the smallest step of a program. \"Registers\" reads the "
          "registers, the small storage places inside the processor. Both need the program to be paused first.")
        .target("kit.button.Step")
        .focus("kit.button.Registers")
        .missing(NO_ROW);
    scene(t, EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=debug_example;scan=0;tool=5;view=0;code=0;", "Open the answer",
          "Answers of the debugger appear on the \"Runtime\" tab of the code panel.")
        .target("kit.segmented.code-tabs")
        .focus("reengineer.code")
        .action("Click Runtime.")
        .missing(NO_CODE)
        .on_state("reengineer.codetab.runtime")
        .press("kit.segment.code-tabs.Runtime");
    scene(t, EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=debug_example;scan=0;tool=5;view=0;code=2;", "Read the answer",
          "The first line is the state of the debugger. Below it is the last answer as JSON text. \"rip\" is the "
          "address of the next instruction to run. This answer is a prepared example.")
        .target("reengineer.code.body")
        .focus("reengineer.code")
        .missing(NO_CODE);
    scene(t, IDLE "tool=5;prop=0;shield=1;", "Lock it again",
          "Turn off \"Launch or attach\" when you are finished. The \"Runtime\" card shows \"Protected\" when both "
          "switches are off and no session is open.")
        .target("reengineer.shield.launch")
        .focus("reengineer.shieldcard.launch")
        .focus("reengineer.card.Runtime")
        .action("Click the switch beside Launch or attach.")
        .missing(NO_PROTECTION)
        .on_state("reengineer.locked");
}

// ------------------------------------------------------------------------------------------------ 10 memory
RSR_TUTORIAL("reengineer.memory", "reengineer", "Read memory", "Look at the bytes of a paused program.")
{
    t.examples("reengineer");
    scene(t, IDLE "tool=0;", "What memory is",
          "While a program runs, it keeps its values in memory, for example a score or a position. Memory is made of "
          "bytes. Each byte holds a number from 0 to 255 and has an address. This tool shows the bytes at an address "
          "and never changes them.")
        .target("reengineer.tool.memory")
        .missing(NO_TOOL);
    scene(t, IDLE "tool=0;", "Open the tool", "The icon is named \"Read memory\", and its key is M.")
        .target("reengineer.tool.memory")
        .action("Press M or click the Read memory icon.")
        .missing(NO_TOOL)
        .on_state("reengineer.showing.memory")
        .press("reengineer.tool.memory");
    scene(t, IDLE "tool=6;", "The address",
          "The address is a hexadecimal number that starts with 0x. The debugger's answers contain addresses you can "
          "use.")
        .target("reengineer.memory.address")
        .action("Type 0x140001000 in Memory address (hex).")
        .missing(NO_ROW)
        .on_state("reengineer.address_valid")
        .type("reengineer.memory.address", "0x140001000");
    scene(t, IDLE "tool=6;", "How many bytes", "\"Read bytes\" is how many bytes to read, from 1 to 65536. If the box "
                                               "is empty, 64 is used.")
        .target("reengineer.memory.size")
        .action("Type 16 in Read bytes.")
        .missing(NO_ROW)
        .on_edit()
        .type("reengineer.memory.size", "16");
    scene(t, EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=memory_example;scan=0;tool=6;", "Read",
          "\"Read memory\" works when a debugger session is open and the program is paused. The answer appears under "
          "the fields. The text you see now is a prepared example, so the button has nothing to read.")
        .target("reengineer.memory.reply")
        .focus("kit.button.Read memory")
        .missing(NO_ROW);
}

// ------------------------------------------------------------------------------------------------ 11 correlate
RSR_TUTORIAL("reengineer.correlate", "reengineer", "Match a capture with the code", "Find out which functions a "
                                                                                    "debugger session passed through.")
{
    t.examples("reengineer");
#define CAPTURE EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=capture_example;scan=0;"
    scene(t, CAPTURE "tool=0;", "Why match",
          "A runtime session saves the addresses it saw in a file named report.json, called a capture. Addresses alone "
          "say little. Matching looks up each address in the findings database and tells you which function it belongs "
          "to.")
        .target("reengineer.tool.correlate")
        .missing(NO_TOOL);
    scene(t, CAPTURE "tool=0;", "Open the tool", "The icon is named \"Match capture\", and its key is R.")
        .target("reengineer.tool.correlate")
        .action("Press R or click the Match capture icon.")
        .missing(NO_TOOL)
        .on_state("reengineer.showing.correlate")
        .press("reengineer.tool.correlate");
    scene(t, CAPTURE "tool=7;expanded=1;prop=1;", "What it uses",
          "It takes report.json from the output folder and the findings database from \"Analysis setup\". Both must "
          "come from the same program file. The SHA-256 values are compared, so a different version of the program "
          "does not match.")
        .target("reengineer.setup.output")
        .focus("reengineer.setup.database")
        .missing(NO_SETUP);
    scene(t, CAPTURE "tool=7;", "Match",
          "The job writes correlation.json to the output folder, here inside the tutorial workspace. An older file "
          "with that name is replaced. You can also skip this step.")
        .target("kit.button.Match capture with findings")
        .action("Click Match capture with findings and wait for the job to end.")
        .missing(NO_ROW)
        .on_state("reengineer.correlate_done");
    t.step("Open the answer", "The log shows the answer from the last job.")
        .open("reengineer.scene", CAPTURE "tool=7;log=0;")
        .target("kit.header.log")
        .action("Click Log in the header.")
        .missing(NO_LOG)
        .on_state("reengineer.log_open")
        .press("kit.header.log");
    t.step("Read the answer",
           "If you ran the job, \"observations\" is how many addresses were checked and \"matched\" is how many were "
           "found in a function. The example has 2 addresses and 1 match. \"report\" is the path of the file that "
           "lists each address with its function.")
        .open("reengineer.scene", CAPTURE "tool=7;log=1;")
        .target("reengineer.log")
        .missing("The log is at the bottom of the page. Click Log in the header to open it.");
#undef CAPTURE
}

// ------------------------------------------------------------------------------------------------ 12 game captures
RSR_TUTORIAL("reengineer.captures", "reengineer", "Read a capture of the game", "Turn the measurements of a running game "
                                                                              "into a report you can open and share.")
{
    t.examples("reengineer");
    scene(t, IDLE "tool=0;", "Where captures come from",
          "2 plugins measure a running game. ReSource Graphics Debug measures what the graphics card draws, and ReSource "
          "CPU Debug measures what the processor does. ReDeploy builds, installs and sets them up on its Plugins tab. Each "
          "capture is a folder of small text files.")
        .target("kit.header_menu.Runtime")
        .missing(NO_MENU);
    scene(t, IDLE "tool=0;", "Read a capture",
          "\"Read a capture...\" in the \"Runtime\" menu asks for the folder of 1 capture. The report is saved in that "
          "folder and opens in your web browser when it is done.")
        .target("kit.header_menu.Runtime")
        .focus("reengineer.menu.capture")
        .action("Click Runtime to see the item. You need a capture of your own to use it.")
        .missing(NO_MENU);
    scene(t, IDLE "tool=0;", "What a report cannot say",
          "Measuring slows the game a little, so the times are not exact. If something is missing from a capture, that does "
          "not prove the game did not draw it. If no report opens, the log says why.")
        .target("kit.header.log")
        .missing(NO_LOG);
}

// ------------------------------------------------------------------------------------------------ 13 helpers
RSR_TUTORIAL("reengineer.helpers", "reengineer", "Log, shortcuts and quick commands", "Work faster and find out why "
                                                                                      "something failed.")
{
    t.examples("reengineer");
    scene(t, IDLE "tool=2;", "Open the log",
          "The log holds the full answer from the last job in this module, including errors. Look here first when "
          "something does not work.")
        .target("kit.header.log")
        .action("Click Log in the header.")
        .missing(NO_LOG)
        .on_state("reengineer.log_open")
        .press("kit.header.log");
    scene(t, EXAMPLE_PROGRAM EXAMPLE_DATABASE "output=;hero=1;tool=2;log=1;", "Close the log", "The same button "
                                                                                               "closes the log and "
                                                                                               "gives its space back "
                                                                                               "to the results.")
        .target("kit.header.log")
        .focus("reengineer.log")
        .action("Click Log again.")
        .missing(NO_LOG)
        .on_state("reengineer.log_closed")
        .press("kit.header.log");
    scene(t, IDLE "tool=2;", "Single key shortcuts",
          "A single key switches the tool while the mouse is over the module and no text box is active. O is "
          "\"Overview\", A is \"Analyze\", S is \"Search findings\" and C is \"List modules\". I is \"Inspect "
          "file\", D is \"Runtime debugger\", M is \"Read memory\" and R is \"Match capture\".")
        .target("reengineer.tool.overview")
        .focus("reengineer.tools")
        .action("Move the mouse over the module and press O.")
        .missing(NO_TOOL)
        .on_state("reengineer.showing.overview")
        .press("reengineer.tool.overview");
    scene(t, IDLE "tool=0;", "Quick commands",
          "Press F3 or Ctrl F to open the command search, a box that finds commands. Its ReEngineer entries include "
          "\"Run analysis\", \"Find callers\" and \"Copy pseudocode\".")
        .sharp();
    scene(t, IDLE "tool=0;", "The status line",
          "The line at the bottom of the window lists the main keys. In a wide window it also shows the state of the "
          "last run and the name of the current target.")
        .target("reengineer.status")
        .missing("The state is in the middle of the bottom line. It only appears in a wide window.");
}
} // namespace
