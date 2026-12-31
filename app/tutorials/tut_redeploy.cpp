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
           "A mod is a folder of files that changes a game. A plugin is a DLL that adds features to the game itself. "
           "ReDeploy installs both, shows which mods conflict, and can undo every change it makes.");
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
        .missing("The mods are the containers on the Mods tab.");
    game_step(t, "Pick a mod", "Click a container to see the details of that mod. Try practice.quiet_crates.")
        .open("redeploy.show", "filter=0;query=")
        .target("redeploy.mod." QUIET)
        .missing("practice.quiet_crates is a container on the Mods tab. Press Show all and clear the filter if it is "
                 "hidden.")
        .action("Click practice.quiet_crates.")
        .on_click()
        .press("redeploy.mod." QUIET);
    game_step(t, "Mod details", "The ticket on the right shows the version, author, size and more. This mod is off.")
        .open("redeploy.show", "mod=" QUIET)
        .target("redeploy.about")
        .missing("The details of the selected mod are on the right side.");
    game_step(t, "Switch it on",
              "Enable switches the mod on. The mod's own files stay as they are. ReDeploy only changes a small list "
              "named mods.vdf, and backs it up first. This is the practice folder, so it is safe to try.")
        .open("redeploy.show", "filter=0;query=;mod=" QUIET)
        .target("redeploy.toggle")
        .missing("Enable is under the details on the right side when a mod is selected.")
        .action("Click Enable.")
        .on_state("redeploy.quiet_on");
    game_step(t, "Your change is on record",
              "History lists every change made with ReDeploy, newest first. Each change has a backup.")
        .open("redeploy.show", "side=history")
        .target("redeploy.history")
        .missing("History is at the bottom of the right side. Scroll down if you cannot see it.");
    game_step(t, "Undo it", "Roll back restores the files of that change to how they were. The mod is off again.")
        .need("redeploy.can_roll_back", "This step needs a change that can be undone.")
        .open("redeploy.show", "side=history")
        .target("redeploy.rollback")
        .missing("Roll back is beside a change in History, on the right side. It only appears for a change "
                 "that can be undone.")
        .action("Click Roll back.")
        .on_state("redeploy.changed");
    game_step(t, "Look for conflicts",
              "When 2 mods contain the same file, the game can only use one of them. All conflicts lists every such "
              "case and which mod wins. Yellow cables join the selected mod to the mods it conflicts with.")
        .open("redeploy.show", "tab=3")
        .target("redeploy.conflicts")
        .missing("All conflicts is the last tab of the file list. Show files opens the list.");
    t.step("With your real game",
           "ReDeploy uses the game folder from Settings, or one you pick with Browse. Close the game before you switch "
           "mods. The other ReDeploy tutorials are in the Tutorials menu in the menu bar.");
}

// ------------------------------------------------------------------------------------------------------------------ list
RSR_TUTORIAL("redeploy.list", "redeploy", "Finding your way", "Folder, filters, search and load order.")
{
    begin(t);
    game_step(t, "The game folder",
              "This is the folder ReDeploy works with. Its mods and its plugins are on the 2 tabs of this page.")
        .target("redeploy.game")
        .missing("Game folder is in the bar at the top of ReDeploy.");
    game_step(t, "Browse",
              "Browse picks another game folder, and ReDeploy remembers it. You do not need it now because the "
              "practice folder is open.")
        .target("redeploy.browse")
        .missing("Browse is beside the game folder in the bar at the top.")
        .action("Do not click it now. Press Next.");
    game_step(t, "Show enabled mods", "More has a line for each condition of a mod. Show enabled mods leaves only the mods "
                                    "that the game will load.")
        .open("redeploy.show", "filter=0;query=")
        .target("redeploy.menu.more")
        .focus("redeploy.filter.Enabled")
        .missing("More is in the bar at the top, beside File.")
        .action("Open More and click Show enabled mods.")
        .on_click("redeploy.filter.Enabled")
        .press("redeploy.menu.more")
        .wait(0.5f)
        .press("redeploy.filter.Enabled");
    game_step(t, "Skipped mods",
              "Skipped means that the game cannot load the mod at all, and the container says why. Here, the mod's "
              "description file has no version. That is for the mod's author to fix.")
        .target("redeploy.menu.more")
        .focus("redeploy.filter.Skipped")
        .missing("More is in the bar at the top, beside File.")
        .action("Open More and click Show skipped mods.")
        .on_click("redeploy.filter.Skipped")
        .press("redeploy.menu.more")
        .wait(0.5f)
        .press("redeploy.filter.Skipped");
    game_step(t, "Back to all", "Show all mods shows every mod again. Show all, beside the name of the filter above the "
                              "containers, does the same.")
        .target("redeploy.menu.more")
        .focus("redeploy.filter.All")
        .missing("More is in the bar at the top, beside File.")
        .action("Open More and click Show all mods.")
        .on_click("redeploy.filter.All")
        .press("redeploy.menu.more")
        .wait(0.5f)
        .press("redeploy.filter.All");
    game_step(t, "Search", "Type part of a mod's id or folder name. Ctrl F opens this field, and a long list of "
                         "mods always shows it.")
        .open("redeploy.show", "filter=0;query=;find=1")
        .target("redeploy.query")
        .missing("Filter by id or folder is above the containers. Press Ctrl F to open it.")
        .action("Type blue.")
        .on_edit()
        .type("redeploy.query", "blue");
    game_step(t, "Load order",
              "The number on a container is its place in the load order: 01 loads first. When 2 mods share a normal "
              "file, the one that loads first wins. A note above the containers repeats this.")
        .open("redeploy.show", "filter=0;query=")
        .target("redeploy.list")
        .missing("The mods are the containers on the Mods tab.");
    game_step(t, "With the keyboard",
              "Click a container, then use the arrow keys to move between containers. Space switches the selected mod "
              "on or off right away, so press it with care in your real game.")
        .open("redeploy.show", "filter=0;query=")
        .target("redeploy.list")
        .missing("The mods are the containers on the Mods tab.");
    game_step(t, "Rescan the folder", "If you change something in the folder yourself, press F5 or open File and click Rescan "
                               "to read it again.")
        .target("redeploy.menu.file")
        .focus("redeploy.rescan")
        .missing("File is at the left end of the bar at the top.")
        .action("Open File and click Rescan.")
        .on_click("redeploy.rescan")
        .wait_state("redeploy.idle")
        .press("redeploy.menu.file")
        .wait(0.5f)
        .press("redeploy.rescan");
    game_step(t, "The bottom line",
              "The bottom line says whether everything works or something needs attention. While the game is running "
              "it reminds you to close the game before you change anything.")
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
        .missing("practice.big_crates is a container on the Mods tab.")
        .action("Click practice.big_crates.")
        .on_click()
        .press("redeploy.mod." BIG);
    game_step(t, "The details",
              "Playlists shows the game modes in which the mod's packages load. Game settings counts the settings it "
              "adds. Files counts its files, and says after Check files whether they are fine.")
        .open("redeploy.show", "mod=" BIG)
        .target("redeploy.about")
        .missing("The details are on the right side when a mod is selected.");
    game_step(t, "Files", "Files lists everything in the mod folder, sorted into groups.")
        .open("redeploy.show", "tab=2;mod=" BIG)
        .target("redeploy.tab.files")
        .missing("Files is a tab of the file list, below the mods. Show files opens the list.")
        .action("Click Files.")
        .on_click()
        .press("redeploy.tab.files");
    game_step(t, "Read the file list",
              "Scope shows how the game uses a file. Mod files describe the mod or are packages. The game finds Search "
              "path files by their path. Override files replace a game file. Used from names the mod whose copy the "
              "game uses.")
        .open("redeploy.show", "tab=0;mod=" BIG)
        .target("redeploy.detail")
        .missing("The file list is below the mods. Show files opens it.");
    game_step(t, "Check for changed files",
              "Check files compares every file with the list that its mod was built with, to find damaged or edited "
              "files. This can take a while with big mods.")
        .open("redeploy.show", "mod=" BIG)
        .target("redeploy.verify")
        .missing("Check files is in the bar at the top, on the right.")
        .action("Click Check files.")
        .on_state("redeploy.verified")
        .press("redeploy.verify")
        .wait_state("redeploy.verified");
    game_step(t, "Read the result",
              "This is Blue Crates. The State column says Fine for files that match and Changed for files changed "
              "after the mod was built. Not known means that the mod's own list does not mention the file.")
        .open("redeploy.show", "tab=0;mod=" BLUE)
        .target("redeploy.detail")
        .missing("The file list is below the mods when practice.blue_crates is selected.");
    game_step(t, "Conflicts of this mod", "This tab shows only the conflicts that involve the selected mod.")
        .open("redeploy.show", "tab=0;mod=" BLUE)
        .target("redeploy.tab.conflicts")
        .missing("Conflicts is a tab of the file list, below the mods. Show files opens the list.")
        .action("Click Conflicts.")
        .on_click()
        .press("redeploy.tab.conflicts");
    game_step(t, "Issues",
              "Issues lists problems inside the mod. This mod is skipped because its mod.vdf has no version. mod.vdf "
              "is the small text file that describes a mod to the game.")
        .open("redeploy.show", "tab=0;filter=0;query=;mod=" UNFINISHED)
        .target("redeploy.tab.issues")
        .missing("Issues is a tab of the file list, below the mods. Show files opens the list.")
        .action("Click Issues.")
        .on_click()
        .press("redeploy.tab.issues");
    game_step(t, "Memory",
              "Memory shows how much memory your mods' packages (.rpak files) take up all the time. The practice "
              "mods have none, so it says that this mod loads no RPAKs. With real mods you see a bar and sizes here.")
        .open("redeploy.show", "side=cost")
        .target("redeploy.cost")
        .missing("Memory is on the right side, under Check files.");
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
        .missing("All conflicts is the last tab of the file list. Show files opens the list.");
    game_step(t, "File conflict",
              "The game finds this file by its path. The mod that loads first wins, which is Big Crates here. "
              "The row names the winner, and Mods names every mod involved. Click the row to jump to the winner.")
        .open("redeploy.show", "tab=3")
        .target("redeploy.conflict.shadowed_file")
        .missing("File conflict is a row in the All conflicts tab.")
        .action("Click the File conflict row.")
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
              "Same mod id means that 2 mods use the same id. Same RPAK name means that 2 mods contain a package with "
              "the same name. The practice mods have neither.")
        .open("redeploy.show", "tab=3")
        .target("redeploy.conflicts")
        .missing("All conflicts is the last tab of the file list. Show files opens the list.");
    game_step(t, "Solve it",
              "Resolve conflict asks which mod wins each file that 2 mods change. Pick a mod and apply it, or switch "
              "off the mod you need less. Try the switch of Blue Crates in the practice folder. The Override file "
              "conflict then disappears.")
        .open("redeploy.show", "filter=0;query=;mod=" BLUE)
        .target("redeploy.switch." BLUE)
        .missing("The switch is beside the number on the container of practice.blue_crates.")
        .action("Click the switch of practice.blue_crates.")
        .on_state("redeploy.changed");
    game_step(t, "Why the other row stays",
              "The File conflict row is still there, because the game can still find search path files of a mod that is "
              "switched off. To take them out completely, select the mod and click Remove. Roll back brings it back.")
        .open("redeploy.show", "tab=3")
        .target("redeploy.conflicts")
        .missing("All conflicts is the last tab of the file list. Show files opens the list.");
    t.step("When you need both",
           "To use 2 conflicting mods together, their files have to be merged into 1 mod. The Mods column tells you "
           "which ones to look at.");
}

// --------------------------------------------------------------------------------------------------------------- history
RSR_TUTORIAL("redeploy.history", "redeploy", "Undo with history", "How backups and Roll back work.")
{
    begin(t);
    game_step(t, "Every change is kept",
              "Before each change, ReDeploy copies the files it will touch into a backup folder. Changes to mods and to "
              "plugins are in the same list. More has a line that opens each backup folder.")
        .target("redeploy.history")
        .missing("History is at the bottom of the right side. Scroll down if you cannot see it.");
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
        .missing("Roll back is beside a change in History, on the right side.")
        .action("Click Roll back.")
        .on_state("redeploy.changed");
    game_step(t, "After the undo",
              "The change now says Rolled back. The undo is a change too, so it is also in the list.")
        .target("redeploy.history")
        .missing("History is at the bottom of the right side. Scroll down if you cannot see it.");
    t.step("If something goes wrong",
           "Messages appear at the top of the right side, and Dismiss closes them. The usual cause is that the game is still "
           "running. Close it and try again.");
    t.step("Install a mod",
           "Add lists the mods and plugins that come with RUT. Mod folder at the end of the list accepts an unpacked mod folder, "
           "or an export folder that contains a mods folder. For a downloaded .zip press Plugin or .zip file. You can also drop "
           "a folder or a .zip on this page. ReDeploy shows the mods in a .zip one after another. It first "
           "shows which files would change. Nothing is written until you press Install.")
        .open("redeploy.show", "add=1")
        .target("redeploy.install")
        .missing("Press Add at the top right. Mod folder is at the end of the list.");
}
} // namespace
