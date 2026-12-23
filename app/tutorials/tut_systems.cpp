// Systems tutorials. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/systems. The systems.*
// requests and states are in systems_tutorial, foundation/universal_systems_ui.inl. Only actions that read the practice
// folders are run here; everything that builds or installs is explained and left to the user.
#include "../universal_internal.hpp"
#include "foundation/ui_tutorial.hpp"

#include <fstream>

#define CAPTURE "systems/capture"
#define PRACTICE_GAME "systems/practice_game"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

// Systems knows a game folder by the name of its program. The practice folder holds a text file with that name.
bool make_practice_game(const std::filesystem::path &out, std::string &error)
{
    std::error_code ec;
    std::filesystem::create_directories(out.parent_path(), ec);
    std::ofstream file(out, std::ios::binary | std::ios::trunc);
    file << "This is a text file for the RUT tutorial. It is not a game and it does nothing.\n";
    file.close();
    if (!file)
        error = "Could not write " + rsr::path_text(out, false);
    return bool(file);
}
RSR_TUTORIAL_EXAMPLE("systems/practice_game/r5apex.exe", make_practice_game);

void begin(Tutorial &t)
{
    t.examples("systems");
}
Step step_on(Tutorial &t, const char *action, const char *title, const char *body)
{
    return t.step(title, body).open("systems.open", action);
}

RSR_TUTORIAL_LESSON("systems.example.inspect", "Use the practice capture")
{
    step_on(t, "runtime-diagnostics/inspect", "Use the practice capture",
            "This part reads a small practice capture. Your own fields come back when the tutorial ends.")
        .target("systems.field.capture")
        .focus("systems.panel.fields")
        .action("Click Do it for me, or paste the path below.")
        .missing("The Capture box is in the middle of Systems.")
        .path(CAPTURE)
        .on_state("systems.example.inspect")
        .request("systems.fill", "inspect");
}
RSR_TUTORIAL_LESSON("systems.example.report", "Use the practice capture")
{
    step_on(t, "runtime-diagnostics/report", "Use the practice capture",
            "The report is made from the same small practice capture.")
        .target("systems.field.capture")
        .focus("systems.panel.fields")
        .action("Click Do it for me, or paste the path below.")
        .missing("The Capture box is in the middle of Systems.")
        .path(CAPTURE)
        .on_state("systems.example.report")
        .request("systems.fill", "report");
}
RSR_TUTORIAL_LESSON("systems.example.status", "Use the practice game folder")
{
    step_on(t, "runtime-diagnostics/status", "Use the practice game folder",
            "This part uses an empty practice folder instead of a real game.")
        .target("systems.field.game_root")
        .focus("systems.panel.fields")
        .action("Click Do it for me to choose the game and the folder.")
        .missing("The Game folder box is in the middle of Systems.")
        .path(PRACTICE_GAME)
        .on_state("systems.example.status")
        .request("systems.fill", "status");
}
RSR_TUTORIAL_LESSON("systems.example.settings", "Use the practice game folder")
{
    step_on(t, "runtime-diagnostics/settings", "Use the practice game folder",
            "Settings are saved inside the game folder. This tutorial uses a practice folder, so no real game is changed.")
        .target("systems.field.game_root")
        .focus("systems.panel.fields")
        .action("Click Do it for me to choose the game and the folder.")
        .missing("The Game folder box is in the middle of Systems.")
        .path(PRACTICE_GAME)
        .on_state("systems.example.settings")
        .request("systems.fill", "settings");
}

// ================================================================================================= 1. start here
RSR_TUTORIAL("systems.start", "systems", "Start here: run your first action",
             "What Systems is for, the parts of the page, and a safe first action from start to finish.")
{
    begin(t);

    t.step("What Systems is for",
           "Systems has tools that work on the game as a whole: plugins that measure a running game, reports on those "
           "measurements, and builders for menus, lighting and shaders.");

    t.step("How it works",
           "Every tool works the same way. Choose a task, fill in a few boxes, press 1 button and read the result.");

    step_on(t, "runtime-diagnostics/inspect", "Tasks",
            "Tasks are the common jobs. Click a task to open its first action.")
        .target("systems.panel.tasks")
        .missing("The tasks are on the left of Systems.");

    t.step("Choose a task",
           "A capture is a folder of measurements from a running game. This tutorial reads a small practice capture, "
           "so you do not need a game.")
        .target("systems.task.Capture reports")
        .focus("systems.panel.tasks")
        .action("Click \"Capture reports\".")
        .missing("The task is in the list on the left of Systems.")
        .on_state("systems.on.inspect")
        .press("systems.task.Capture reports");

    step_on(t, "runtime-diagnostics/inspect", "Steps",
            "A task can have several steps. This one first inspects a capture and then makes a report. Under each step "
            "you see its state, such as Ready or Needs input.")
        .target("systems.step.inspect")
        .focus("systems.step.report")
        .missing("The steps are near the top of Systems.");

    step_on(t, "runtime-diagnostics/inspect", "Fill in the box",
            "The boxes in the middle hold what the action needs. This action needs the capture folder.")
        .target("systems.field.capture")
        .focus("systems.panel.fields")
        .action("Click Do it for me, or paste the path below.")
        .missing("The Capture box is in the middle of Systems.")
        .path(CAPTURE)
        .on_state("systems.example.inspect")
        .request("systems.fill", "inspect");

    step_on(t, "runtime-diagnostics/inspect", "Run it",
            "The large button starts the action. Inspect only reads the folder. You can also press Ctrl Enter.")
        .need("systems.example.inspect", "This step works on the practice capture.")
        .target("systems.run")
        .focus("systems.panel.fields")
        .focus("systems.panel.output")
        .action("Click \"Inspect capture\".")
        .missing("The button is below the boxes in the middle of Systems.")
        .on_state("systems.done.inspect");

    step_on(t, "runtime-diagnostics/inspect", "The result",
            "This panel shows what the action found or made. Before a run, it says what to expect.")
        .target("systems.panel.output")
        .missing("The result panel is beside or below the boxes.");

    step_on(t, "runtime-diagnostics/inspect", "The activity log",
            "The log shows every line the tool wrote. If something fails, look here for the reason.")
        .target("systems.panel.log")
        .focus("systems.tab_button.Activity log")
        .missing("Click \"Activity log\" at the bottom of Systems.")
        .open("systems.show_tab", "log");

    step_on(t, "runtime-diagnostics/inspect", "The status line",
            "This line shows the current task and action, and whether something is running.")
        .target("systems.panel.status")
        .missing("The status line is at the edge of the Systems page.");

    t.step("Where to go next",
           "Next, make a report from this capture. The tutorial \"Read a capture and make a report\" shows how.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}

// ==================================================================================================== 2. captures
RSR_TUTORIAL("systems.captures", "systems", "Read a capture and make a report",
             "Understand the numbers in a capture and save them as a page you can open and share.")
{
    begin(t);

    t.step("RSGD and RSCPUD",
           "Captures come from 2 plugins. RSGD measures what the graphics card draws, and RSCPUD measures what the "
           "processor does. Each capture is a folder of small text files.");

    step_on(t, "runtime-diagnostics/inspect", "Inspect the capture", "Inspect counts what is in the folder and changes "
                                                                     "nothing.")
        .need("systems.example.inspect", "This step works on the practice capture.")
        .target("systems.run")
        .focus("systems.panel.output")
        .action("Click \"Inspect capture\".")
        .missing("The button is below the boxes in the middle of Systems.")
        .on_state("systems.done.inspect");

    step_on(t, "runtime-diagnostics/inspect", "Read the numbers",
            "The log has the full result. \"records\" is the number of measurement lines in a file. \"invalidRecords\" "
            "is the number of broken lines.")
        .target("systems.panel.log")
        .missing("Click \"Activity log\" at the bottom of Systems.")
        .open("systems.show_tab", "log");

    step_on(t, "runtime-diagnostics/inspect", "A broken line",
            "In the practice capture, draws.jsonl has 1 broken line on purpose. This happens when a game closes while "
            "it is still writing. The other lines are fine.")
        .target("systems.panel.log")
        .missing("Click \"Activity log\" at the bottom of Systems.")
        .open("systems.show_tab", "log");

    t.step("Go to the report", "The second step of this task makes the report.")
        .target("systems.step.report")
        .action("Click the report step.")
        .missing("The steps are near the top of Systems.")
        .on_state("systems.on.report")
        .press("systems.step.report");

    step_on(t, "runtime-diagnostics/report", "The same capture",
            "After you inspect a capture, Systems fills in the same folder here. A small note says \"From Inspect\".")
        .target("systems.field.capture")
        .focus("systems.panel.fields")
        .action("Click Do it for me if the box is not the practice capture.")
        .missing("The Capture box is in the middle of Systems.")
        .path(CAPTURE)
        .on_state("systems.example.report")
        .request("systems.fill", "report");

    step_on(t, "runtime-diagnostics/report", "Create the report",
            "This writes rut-report.html and rut-summary.json into the capture folder, which is the practice folder here.")
        .need("systems.example.report", "This step works on the practice capture.")
        .target("systems.run")
        .focus("systems.panel.output")
        .action("Click \"Create report\".")
        .missing("The button is below the boxes in the middle of Systems.")
        .on_state("systems.done.report");

    step_on(t, "runtime-diagnostics/report", "Open the report",
            "\"Open folder\" in the result shows the files. The .html file opens in your web browser.")
        .target("systems.panel.output")
        .missing("The result panel is beside or below the boxes.");

    t.step("Limits of a capture",
           "Measuring slows the game a little, so the times are not exact. If something is missing from a capture, "
           "that does not prove the game did not draw it.");

    t.step("Where to go next", "Next, learn how to check whether the plugins are in a game.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}

// ====================================================================================================== 3. status
RSR_TUTORIAL("systems.status", "systems", "Check plugins and change capture settings",
             "See which plugins a game has, and choose how much a capture records.")
{
    begin(t);

    t.step("Open the task", "This task checks the plugins in a game folder.")
        .target("systems.task.Runtime status")
        .focus("systems.panel.tasks")
        .action("Click \"Runtime status\".")
        .missing("The task is in the list on the left of Systems.")
        .on_state("systems.on.status")
        .press("systems.task.Runtime status");

    step_on(t, "runtime-diagnostics/status", "Game and folder",
            "Choose the game, then the folder that contains the game program. RUT often finds it by itself and says "
            "\"Detected\". This tutorial uses a practice folder.")
        .target("systems.field.game_root")
        .focus("systems.panel.fields")
        .action("Click Do it for me.")
        .missing("The Game folder box is in the middle of Systems.")
        .path(PRACTICE_GAME)
        .on_state("systems.example.status")
        .request("systems.fill", "status");

    step_on(t, "runtime-diagnostics/status", "Check", "The check only reads files. It compares the plugins in the game "
                                                      "with those RUT has built.")
        .need("systems.example.status", "This step works on the practice game folder.")
        .target("systems.run")
        .focus("systems.panel.output")
        .action("Click \"Check status\".")
        .missing("The button is below the boxes in the middle of Systems.")
        .on_state("systems.done.status");

    step_on(t, "runtime-diagnostics/status", "Read the status",
            "The practice folder has no plugins, so none are installed. In a real game, a plugin can also differ from "
            "the one RUT built. Install it again to update it.")
        .target("systems.panel.output")
        .focus("systems.panel.log")
        .missing("The result panel is beside or below the boxes.")
        .open("systems.show_tab", "log");

    t.step("Go to the settings", "The second step sets how a plugin records.")
        .target("systems.step.settings")
        .action("Click the settings step.")
        .missing("The steps are near the top of Systems.")
        .on_state("systems.on.settings")
        .press("systems.step.settings");

    step_on(t, "runtime-diagnostics/settings", "Choose the plugin",
            "\"graphics\" is RSGD and \"cpu\" is RSCPUD. Each has its own settings.")
        .need("systems.example.settings", "This step works on the practice game folder.")
        .target("systems.choice.component")
        .focus("systems.panel.fields")
        .missing("The list is in the middle of Systems.");

    step_on(t, "runtime-diagnostics/settings", "Write a change",
            "Leave \"Changes\" empty to only read the settings. To change a setting, write its name, an equals sign "
            "and a whole number. \"frames\" is how many frames a graphics capture records.")
        .need("systems.example.settings", "This step works on the practice game folder.")
        .target("systems.field.values")
        .focus("systems.panel.fields")
        .action("Type frames=3.")
        .missing("The Changes box is in the middle of Systems.")
        .on_state("systems.changes")
        .type("systems.field.values", "frames=3");

    step_on(t, "runtime-diagnostics/settings", "Save it",
            "With a change filled in, the button says \"Save settings\". The file is written to the practice folder.")
        .need("systems.example.settings", "This step works on the practice game folder.")
        .need("systems.changes", "Type frames=3 in the Changes box first.")
        .target("systems.run")
        .focus("systems.panel.fields")
        .focus("systems.panel.output")
        .action("Click \"Save settings\".")
        .missing("The button is below the boxes in the middle of Systems.")
        .on_state("systems.done.saved");

    step_on(t, "runtime-diagnostics/settings", "When it takes effect",
            "A plugin reads its settings when the game starts. A running game can overwrite your settings with its own "
            "when it closes, so change them while the game is closed. In the game, F9 opens the live settings.")
        .target("systems.panel.output")
        .missing("The result panel is beside or below the boxes.");

    t.step("Where to go next", "Next, learn how the plugins are added to a game.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}

// ===================================================================================================== 4. plugins
RSR_TUTORIAL("systems.plugins", "systems", "Build and install the plugins",
             "What each step does, what you need, and how RUT protects your game files. Nothing is run here.")
{
    begin(t);

    t.step("Before you start",
           "This tutorial only explains. Building needs Microsoft's developer tools and the source code of the game's "
           "SDK. Installing changes a real game. Do either only when you need it.");

    t.step("Open the task", "The task has 3 steps: set up, build and install.")
        .target("systems.task.Runtime plugins")
        .focus("systems.panel.tasks")
        .action("Click \"Runtime plugins\".")
        .missing("The task is in the list on the left of Systems.")
        .on_state("systems.on.configure")
        .press("systems.task.Runtime plugins");

    step_on(t, "runtime-diagnostics/configure", "Set up the build tools",
            "Here you tell RUT where the SDK source, the Microsoft compiler and the Windows SDK are. \"Save paths\" "
            "remembers them, so you only do this once.")
        .target("systems.panel.fields")
        .missing("The boxes are in the middle of Systems.");

    t.step("The build step", "You can open a step at any time. Its state shows whether something is still missing.")
        .target("systems.step.build")
        .action("Click the build step.")
        .missing("The steps are near the top of Systems.")
        .on_state("systems.on.build")
        .press("systems.step.build");

    step_on(t, "runtime-diagnostics/build", "What gets built",
            "Choose 1 plugin or all of them. RSGD measures graphics, RSCPUD measures the processor, and engine "
            "capacity raises engine limits so that larger maps can load.")
        .target("systems.choice.component")
        .focus("systems.panel.fields")
        .missing("The list is in the middle of Systems.");

    t.step("The install step", "The last step copies a built plugin into a game.")
        .target("systems.step.install")
        .action("Click the install step.")
        .missing("The steps are near the top of Systems.")
        .on_state("systems.on.install")
        .press("systems.step.install");

    step_on(t, "runtime-diagnostics/install", "What an install changes",
            "Read this panel before you install. \"Package contents\" lists the files, \"Install locations\" shows "
            "where they go, and \"Automatic backup\" explains how your old files are kept.")
        .target("systems.panel.output")
        .missing("The panel is beside or below the boxes.");

    step_on(t, "runtime-diagnostics/install", "Install",
            "Close the game first, check the game folder, then press the button. Do not press it in this tutorial.")
        .target("systems.run")
        .focus("systems.panel.fields")
        .missing("The button is below the boxes in the middle of Systems.");

    step_on(t, "runtime-diagnostics/status", "Check it afterwards",
            "After an install, \"Runtime status\" tells you whether the plugin in the game is the one you built.")
        .target("systems.task.Runtime status")
        .focus("systems.panel.tasks")
        .missing("The task is in the list on the left of Systems.");

    t.step("Where to go next", "Systems can do more than the tasks on the left. The next tutorial shows every action.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}

// ================================================================================================= 5. all actions
RSR_TUTORIAL("systems.actions", "systems", "Find every action",
             "The All actions list: menu lighting, bloom, map conversion and more.")
{
    begin(t);

    t.step("Open the list", "The tasks cover only the common jobs. This list has every action.")
        .target("systems.all_actions")
        .focus("systems.all_actions_popup")
        .action("Click \"All actions\".")
        .missing("The link is at the top right of Systems.")
        .on_click()
        .press("systems.all_actions");

    step_on(t, "menu-lighting/run", "Menu Scene Lighting",
            "This converts the lighting of a menu scene so that characters in the menu are lit correctly. It needs "
            "files from a game.")
        .target("systems.panel.fields")
        .missing("The boxes are in the middle of Systems.");

    step_on(t, "source-bloom/build", "Source Bloom Shader",
            "Bloom is the soft glow around bright areas. This builds the shader that produces it. It needs shader "
            "files from a game.")
        .target("systems.panel.fields")
        .missing("The boxes are in the middle of Systems.");

    step_on(t, "source-exposure/build", "Source Exposure Shaders",
            "Exposure sets the overall brightness of the image to suit the scene, much as your eyes adapt to light. "
            "This builds the shaders for it.")
        .target("systems.panel.fields")
        .missing("The boxes are in the middle of Systems.");

    t.step("Map Conversion",
           "\"Convert Installed\" converts maps that are already in a game folder. To port a new map, use the RePort "
           "module instead.")
        .target("systems.all_actions")
        .missing("The link is at the top right of Systems.");

    step_on(t, "runtime-diagnostics/sdk-accessor", "Check the SDK accessor",
            "This is for people who build the SDK. It checks 1 source file for a known mistake. If you fill in \"Save "
            "to\", it writes a corrected copy and leaves the original unchanged.")
        .target("systems.panel.fields")
        .missing("The boxes are in the middle of Systems.");

    t.step("Where to go next", "Many actions have extra options. The next tutorial shows where they are.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}

// ==================================================================================================== 6. advanced
RSR_TUTORIAL("systems.advanced", "systems", "Advanced options, command and log",
             "Extra options, the exact command behind an action, and how to copy the log.")
{
    begin(t);

    step_on(t, "runtime-diagnostics/build", "Open Advanced options",
            "The page shows only the boxes most people need. The rest are here.")
        .target("systems.advanced")
        .focus("systems.advanced_window")
        .action("Click \"Advanced options\".")
        .missing("The link is in the middle of Systems, near the large button.")
        .on_state("systems.advanced_open")
        .press("systems.advanced");

    step_on(t, "runtime-diagnostics/build", "What is inside",
            "Boxes you leave empty use the default value. \"What will change\" lists what the action does to your "
            "files. \"Job output and results\" holds the results.")
        .need("systems.advanced_open", "Click \"Advanced options\" first.")
        .target("systems.advanced_window")
        .missing("Click \"Advanced options\" in the middle of Systems.");

    step_on(t, "runtime-diagnostics/build", "Close it", "What you typed is kept when you close the window.")
        .target("kit.button.Done")
        .focus("systems.advanced_window")
        .action("Click Done.")
        .missing("Done is at the bottom of the Advanced options window.")
        .on_state("systems.advanced_closed");

    step_on(t, "runtime-diagnostics/inspect", "See the command",
            "Every action runs a command. Click \"Command\" to see it. It updates when you change a box.")
        .target("systems.tab_button.Command")
        .focus("systems.panel.log")
        .action("Click \"Command\".")
        .missing("The tab is at the bottom of Systems, beside \"Activity log\".")
        .on_state("systems.tab.command")
        .press("systems.tab_button.Command");

    step_on(t, "runtime-diagnostics/inspect", "Extra arguments",
            "If you know the command, you can add more arguments here. Try --help. Unknown arguments make the action "
            "fail, so normally keep this box empty.")
        .target("systems.extra")
        .focus("systems.panel.log")
        .action("Type --help.")
        .missing("The box is in the Command tab at the bottom of Systems.")
        .open("systems.show_tab", "command")
        .on_state("systems.extra_set")
        .type("systems.extra", "--help");

    step_on(t, "runtime-diagnostics/inspect", "Empty the box", "Extra arguments stay until you remove them.")
        .target("systems.extra")
        .focus("systems.panel.log")
        .action("Clear the box, or click Do it for me.")
        .missing("The box is in the Command tab at the bottom of Systems.")
        .open("systems.show_tab", "command")
        .on_state("systems.extra_empty")
        .request("systems.clear_extra");

    step_on(t, "runtime-diagnostics/inspect", "Copy the command",
            "You can paste the command into a terminal, or send it to someone who is helping you.")
        .target("systems.copy")
        .focus("systems.panel.log")
        .missing("\"Copy command\" is in the Command tab at the bottom of Systems.")
        .open("systems.show_tab", "command");

    step_on(t, "runtime-diagnostics/inspect", "Back to the log",
            "In the log tab, the same link says \"Copy log\". When you ask for help, send the whole log.")
        .target("systems.tab_button.Activity log")
        .focus("systems.panel.log")
        .action("Click \"Activity log\".")
        .missing("The tab is at the bottom of Systems, beside \"Command\".")
        .on_state("systems.tab.log")
        .press("systems.tab_button.Activity log");

    t.step("Where to go next",
           "You have seen all of Systems. Your own fields are restored when this tutorial closes.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}
} // namespace
