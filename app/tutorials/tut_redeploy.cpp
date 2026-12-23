// ReDeploy tutorials. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/redeploy.
// The redeploy.* requests are handled by tutorial_hooks in modules/ReDeploy/redeploy_ui.inl. Switching a mod and rolling back are
// always the user's own click, and only ever aimed at the practice game folder here.
#include "foundation/ui_tutorial.hpp"

#include <filesystem>
#include <fstream>
#include <string>

#define GAME "redeploy/game"
#define BIG "Practice.BigCrates"
#define BLUE "Practice.BlueCrates"
#define QUIET "Practice.QuietCrates"
#define UNFINISHED "Practice.Unfinished"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

// ReDeploy asks whether the programs in the game folder are running before it changes a mod. This text file stands in
// for the game program, so the practice folder has a name to ask about. It cannot be run.
bool make_placeholder(const std::filesystem::path &out, std::string &error)
{
    std::ofstream file(out, std::ios::binary | std::ios::trunc);
    file << "Placeholder for the ReDeploy tutorial. This is a text file, not a program.\n";
    file.close();
    if (!file)
        error = "Could not write the practice game folder.";
    return bool(file);
}
RSR_TUTORIAL_EXAMPLE("redeploy/game/rut_practice_game.exe", make_placeholder);

void begin(Tutorial &t)
{
    t.examples("redeploy");
}
Step game_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("redeploy.example_open", "This step needs the practice game folder.");
}

RSR_TUTORIAL_LESSON("redeploy.example_open", "Open the practice game folder")
{
    t.step("Open the practice game folder",
           "This small practice folder is laid out like a game with 4 mods. Your real game is not touched, and your "
           "own folder comes back when the tutorial ends.")
        .target("redeploy.game")
        .missing("Game folder is in the bar at the top of ReDeploy.")
        .action("Click Do it for me.")
        .path(GAME)
        .on_state("redeploy.example_open")
        .request("redeploy.load_example", GAME)
        .wait_state("redeploy.example_open");
}
RSR_TUTORIAL_LESSON("redeploy.can_roll_back", "Make a change first")
{
    t.step("Switch a mod on",
           "There is nothing to undo yet, so switch Quiet Crates on. This only changes the practice folder.")
        .open("redeploy.show", "filter=0;query=;mod=" QUIET)
        .target("redeploy.switch." QUIET)
        .missing("The switch is beside the number on the container of practice.quiet_crates.")
        .action("Click the switch.")
        .on_state("redeploy.can_roll_back");
}

// ------------------------------------------------------------------------------------------------------------ start here
RSR_TUTORIAL("redeploy.start", "redeploy", "Start here", "See which mods are in a game, switch one on and undo it.")
{
    begin(t);
    t.step("What ReDeploy is for",
           "A mod is a folder of files that changes a game. Installed mods sit side by side in the game's mods folder. "
           "ReDeploy lists them, shows which ones conflict, and lets you switch them on and off.");
    t.step("Open a practice game",
           "This tour uses a small folder laid out like a game with 4 mods. Your real game is not touched, and your "
           "own folder comes back when the tutorial ends.")
        .target("redeploy.game")
        .missing("Game folder is in the bar at the top of ReDeploy.")
        .action("Click Do it for me.")
        .path(GAME)
        .on_state("redeploy.example_open")
        .request("redeploy.load_example", GAME)
        .wait_state("redeploy.example_open");
    game_step(t, "The mods",
              "Each container is a mod, and the switch beside its number turns it on or off. The tag on the right "
              "shows its condition: Clean, its conflicts, Disabled or Skipped.")
        .open("redeploy.show", "filter=0;query=")
        .target("redeploy.list")
        .missing("The mods are the containers in the upper half of ReDeploy.");
    game_step(t, "Pick a mod", "Click a container to see the details of that mod. Try practice.quiet_crates.")
        .open("redeploy.show", "filter=0;query=")
        .target("redeploy.mod." QUIET)
        .missing("practice.quiet_crates is a container in the upper half. Choose All and clear the filter if it is "
                 "hidden.")
        .action("Click practice.quiet_crates.")
        .on_click()
        .press("redeploy.mod." QUIET);
    game_step(t, "Mod details", "The ticket on the left shows the version, author, size and more. This mod is off.")
        .open("redeploy.show", "mod=" QUIET)
        .target("redeploy.about")
        .missing("The details of the selected mod are at the lower left.");
    game_step(t, "Switch it on",
              "Enable switches the mod on. The mod's own files stay as they are. ReDeploy only changes a small list "
              "named mods.vdf, and backs it up first. This is the practice folder, so it is safe to try.")
        .open("redeploy.show", "filter=0;query=;mod=" QUIET)
        .target("redeploy.toggle")
        .missing("Enable is under the details at the lower left when a mod is selected.")
        .action("Click Enable.")
        .on_state("redeploy.quiet_on");
    game_step(t, "Your change is on record",
              "History lists every change made with ReDeploy, newest first. Each change has a backup.")
        .open("redeploy.show", "side=history")
        .target("redeploy.history")
        .missing("History is a tab at the lower right, beside Load cost.");
    game_step(t, "Undo it", "Roll back restores the files of that change to how they were. The mod is off again.")
        .need("redeploy.can_roll_back", "This step needs a change that can be undone.")
        .open("redeploy.show", "side=history")
        .target("redeploy.rollback")
        .missing("Roll back is beside a change in the History tab at the lower right. It only appears for a change "
                 "that can be undone.")
        .action("Click Roll back.")
        .on_state("redeploy.changed");
    game_step(t, "Look for conflicts",
              "When 2 mods contain the same file, the game can only use one of them. All conflicts lists every such "
              "case and which mod wins. Yellow cables join the selected mod to the mods it conflicts with.")
        .open("redeploy.show", "tab=3")
        .target("redeploy.conflicts")
        .missing("All conflicts is the last tab in the lower middle.");
    t.step("With your real game",
           "ReDeploy uses the game folder from Settings, or one you pick with Browse. Close the game before you switch "
           "mods. The other ReDeploy tutorials are in the Tutorials menu in the menu bar.");
}

// ------------------------------------------------------------------------------------------------------------------ list
RSR_TUTORIAL("redeploy.list", "redeploy", "Finding your way", "Folder, filters, search and load order.")
{
    begin(t);
    game_step(t, "The game folder",
              "This is the folder ReDeploy works with. It must contain a folder named mods. The line above the "
              "containers counts the mods and conflicts.")
        .target("redeploy.game")
        .missing("Game folder is in the bar at the top of ReDeploy.");
    game_step(t, "Browse",
              "Browse picks another game folder, and ReDeploy remembers it. You do not need it now because the "
              "practice folder is open.")
        .target("redeploy.browse")
        .missing("Browse is beside the game folder in the bar at the top.")
        .action("Do not click it now. Press Next.");
    game_step(t, "Show enabled mods", "The words above the containers are filters. Enabled shows only the mods that the "
                                    "game will load.")
        .open("redeploy.show", "filter=0;query=")
        .target("redeploy.filter.Enabled")
        .missing("Enabled is above the containers, on the left.")
        .action("Click Enabled.")
        .on_click()
        .press("redeploy.filter.Enabled");
    game_step(t, "Skipped mods",
              "Skipped means that the game cannot load the mod at all, and the container says why. Here, the mod's "
              "description file has no version. That is for the mod's author to fix.")
        .target("redeploy.filter.Skipped")
        .missing("Skipped is above the containers, on the left.")
        .action("Click Skipped.")
        .on_click()
        .press("redeploy.filter.Skipped");
    game_step(t, "Back to all", "All shows every mod again. Disabled, beside it, shows only the mods that are off.")
        .target("redeploy.filter.All")
        .missing("All is above the containers, on the left.")
        .action("Click All.")
        .on_click()
        .press("redeploy.filter.All");
    game_step(t, "Search", "Type part of a mod's id or folder name. Ctrl F also takes you to this field.")
        .open("redeploy.show", "filter=0;query=")
        .target("redeploy.query")
        .missing("Filter by id or folder is above the containers.")
        .action("Type blue.")
        .on_edit()
        .type("redeploy.query", "blue");
    game_step(t, "Load order",
              "The number on a container is its place in the load order: 01 loads first. When 2 mods share a normal "
              "file, the one that loads first wins. The note after the last container repeats this and counts loose "
              "files that belong to no mod.")
        .open("redeploy.show", "filter=0;query=")
        .target("redeploy.list")
        .missing("The mods are the containers in the upper half of ReDeploy.");
    game_step(t, "With the keyboard",
              "Click a container, then use the arrow keys to move between containers. Space switches the selected mod "
              "on or off right away, so press it with care in your real game.")
        .target("redeploy.list")
        .missing("The mods are the containers in the upper half of ReDeploy.");
    game_step(t, "Rescan the folder", "If you change something in the folder yourself, click Rescan or press F5 to read it "
                               "again.")
        .target("redeploy.rescan")
        .missing("Rescan is at the right end of the bar at the top.")
        .action("Click Rescan.")
        .on_click()
        .wait_state("redeploy.idle")
        .press("redeploy.rescan");
    game_step(t, "The bottom line",
              "The bottom line shows Ready, Scanning or Failed. It also reminds you to close the game before you "
              "change mods.")
        .target("redeploy.status")
        .missing("The status line is at the very bottom of ReDeploy.");
}

// ---------------------------------------------------------------------------------------------------------------- 1 mod
RSR_TUTORIAL("redeploy.details", "redeploy", "Looking inside a mod", "Details, files, checks and problems of a mod.")
{
    begin(t);
    game_step(t, "Select Big Crates", "This tutorial looks at 1 mod in detail.")
        .open("redeploy.show", "filter=0;query=")
        .target("redeploy.mod." BIG)
        .missing("practice.big_crates is a container in the upper half.")
        .action("Click practice.big_crates.")
        .on_click()
        .press("redeploy.mod." BIG);
    game_step(t, "The details",
              "Playlists shows the game modes in which the mod's packages load. ConVars counts the game settings it "
              "adds. Localization counts its text files. Here it says 1 missing, because the mod names a French file "
              "that is not there.")
        .open("redeploy.show", "mod=" BIG)
        .target("redeploy.about")
        .missing("The details are at the lower left when a mod is selected.");
    game_step(t, "Files", "Files lists everything in the mod folder, sorted into groups.")
        .open("redeploy.show", "mod=" BIG)
        .target("redeploy.tab.files")
        .missing("Files is a tab in the lower middle.")
        .action("Click Files.")
        .on_click()
        .press("redeploy.tab.files");
    game_step(t, "Read the file list",
              "Scope shows how the game uses a file. Mod files describe the mod or are packages. The game finds Search "
              "path files by their path. Override files replace a game file. Owner names the mod whose copy the game "
              "uses.")
        .open("redeploy.show", "tab=0;mod=" BIG)
        .target("redeploy.detail")
        .missing("The file list is in the Files tab in the lower middle.");
    game_step(t, "Check for changed files",
              "Some mods include a list with a hash for each file. A hash is a fingerprint of the file's contents. "
              "Verify hashes compares every file with that list to find damaged or edited files. This can take a while "
              "with big mods.")
        .target("redeploy.verify")
        .missing("Verify hashes is in the bar at the top, on the right.")
        .action("Tick Verify hashes.")
        .on_state("redeploy.verified")
        .wait_state("redeploy.idle")
        .set_bool("redeploy.verify", true)
        .wait_state("redeploy.verified");
    game_step(t, "Read the result",
              "This is Blue Crates. The Hash column says Verified for files that match and Modified for files changed "
              "after the mod was built. Undeclared means that the mod's own list does not mention the file.")
        .open("redeploy.show", "tab=0;mod=" BLUE)
        .target("redeploy.detail")
        .missing("The file list is in the Files tab in the lower middle when practice.blue_crates is selected.");
    game_step(t, "Conflicts of this mod", "This tab shows only the conflicts that involve the selected mod.")
        .open("redeploy.show", "mod=" BLUE)
        .target("redeploy.tab.conflicts")
        .missing("Conflicts is a tab in the lower middle.")
        .action("Click Conflicts.")
        .on_click()
        .press("redeploy.tab.conflicts");
    game_step(t, "Issues",
              "Issues lists problems inside the mod. This mod is skipped because its mod.vdf has no version. mod.vdf "
              "is the small text file that describes a mod to the game.")
        .open("redeploy.show", "filter=0;query=;mod=" UNFINISHED)
        .target("redeploy.tab.issues")
        .missing("Issues is a tab in the lower middle.")
        .action("Click Issues.")
        .on_click()
        .press("redeploy.tab.issues");
    game_step(t, "Load cost",
              "Load cost shows how much memory your mods' packages (.rpak files) take up all the time. The practice "
              "mods have none, so it says that this mod loads no paks. With real mods you see a bar and sizes here.")
        .open("redeploy.show", "side=cost")
        .target("redeploy.cost")
        .missing("Load cost is a tab at the lower right.");
    t.step("Done", "Use the details for a quick overview, Files to see which mod owns each file, and Issues when a mod "
                   "does not work.");
}

// ------------------------------------------------------------------------------------------------------------- conflicts
RSR_TUTORIAL("redeploy.conflicts", "redeploy", "Conflicts between mods", "Why mods conflict and how to solve it.")
{
    begin(t);
    game_step(t, "What a conflict is",
              "A conflict means that 2 mods contain a file with the same path. The game uses one and ignores the "
              "other. This can be harmless, or it can leave a mod only half working.")
        .open("redeploy.show", "tab=3")
        .target("redeploy.conflicts")
        .missing("All conflicts is the last tab in the lower middle.");
    game_step(t, "Shared file",
              "The game finds a Shared file by its path. The mod that loads first wins, which is Big Crates here. "
              "Winner names it, and Mods names every mod involved. Click the row to jump to the winner.")
        .open("redeploy.show", "tab=3")
        .target("redeploy.conflict.shadowed_file")
        .missing("Shared file is a row in the All conflicts tab.")
        .action("Click the Shared file row.")
        .on_click();
    game_step(t, "Override file",
              "An Override file replaces a file of the game. These follow a priority, not the load order. Here Blue "
              "Crates wins. Each of the 2 mods wins 1 file, so neither works fully.")
        .open("redeploy.show", "tab=3")
        .target("redeploy.conflict.override_file")
        .missing("Override file is a row in the All conflicts tab.")
        .action("Click the Override file row.")
        .on_click();
    game_step(t, "Other kinds",
              "Duplicate id means that 2 mods use the same id. Same pak name means that 2 mods contain a package with "
              "the same name. The practice mods have neither.")
        .open("redeploy.show", "tab=3")
        .target("redeploy.conflicts")
        .missing("All conflicts is the last tab in the lower middle.");
    game_step(t, "Solve it",
              "The simplest solution is to switch off the mod you need less. Try it with Blue Crates in the practice "
              "folder. The Override file conflict then disappears.")
        .open("redeploy.show", "filter=0;query=;mod=" BLUE)
        .target("redeploy.switch." BLUE)
        .missing("The switch is beside the number on the container of practice.blue_crates.")
        .action("Click the switch of practice.blue_crates.")
        .on_state("redeploy.changed");
    game_step(t, "Why the other row stays",
              "The Shared file row is still there, because the game can still find search path files of a mod that is "
              "switched off. To remove them completely, move the mod's folder out of the mods folder and click Rescan.")
        .open("redeploy.show", "tab=3")
        .target("redeploy.conflicts")
        .missing("All conflicts is the last tab in the lower middle.");
    t.step("When you need both",
           "To use 2 conflicting mods together, their files have to be merged into 1 mod. The Mods column tells you "
           "which ones to look at.");
}

// --------------------------------------------------------------------------------------------------------------- history
RSR_TUTORIAL("redeploy.history", "redeploy", "Undo with history", "How backups and Roll back work.")
{
    begin(t);
    game_step(t, "Every change is kept",
              "Before each change, ReDeploy copies the files it will touch into a backup folder. Its path is shown at "
              "the top of History.")
        .target("redeploy.history")
        .missing("History is a tab at the lower right, beside Load cost.");
    game_step(t, "Make a change", "Switch Quiet Crates on in the practice folder so that there is something to undo.")
        .open("redeploy.show", "filter=0;query=;mod=" QUIET)
        .target("redeploy.switch." QUIET)
        .missing("The switch is beside the number on the container of practice.quiet_crates.")
        .action("Click the switch of practice.quiet_crates.")
        .on_state("redeploy.quiet_on");
    game_step(t, "Roll it back",
              "Roll back undoes 1 change. ReDeploy refuses if the files have changed again since then, so that newer "
              "work is not lost. In that case, undo the newer change first.")
        .need("redeploy.can_roll_back", "This step needs a change that can be undone.")
        .open("redeploy.show", "side=history")
        .target("redeploy.rollback")
        .missing("Roll back is beside a change in the History tab at the lower right.")
        .action("Click Roll back.")
        .on_state("redeploy.changed");
    game_step(t, "After the undo",
              "The change now says Rolled back. The undo is a change too, so it is also in the list.")
        .target("redeploy.history")
        .missing("History is a tab at the lower right, beside Load cost.");
    t.step("If something goes wrong",
           "Messages appear above the file list, and Dismiss closes them. The usual cause is that the game is still "
           "running. Close it and try again.");
    t.step("Install a mod",
           "Install mod folder accepts a mod folder, or an export folder that contains a mods folder. You can also "
           "drop the folder on this page. ReDeploy first shows which files would change. Nothing is written until you "
           "press Install.")
        .target("redeploy.install")
        .missing("Install mod folder is at the right end of the bar at the top.");
}
} // namespace
