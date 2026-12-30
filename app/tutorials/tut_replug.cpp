// RePlug tutorials. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/replug.
// The replug.* requests are handled by tutorial_hooks in modules/ReDeploy/plugins/replug_ui.inl. Removing a plugin and rolling back are always
// the user's own click, and only ever aimed at the practice game folder here.
#include "foundation/core.hpp"
#include "foundation/ui_tutorial.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#define GAME "replug/game"
#define PACKAGES "bin/x64_retail/plugin-packages/"
#define LANTERN "Practice_Lantern.dll"
#define COMPASS "Practice_Compass.dll"
#define NOTEBOOK "Practice_Notebook.dll"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

bool write_text(const std::filesystem::path &out, const std::string &text, std::string &error)
{
    std::ofstream file(out, std::ios::binary | std::ios::trunc);
    file << text;
    file.close();
    if (!file)
        error = "Could not write the practice game folder.";
    return bool(file);
}
// RePlug finds a game by its program and lists plugins by their DLL files. These text files stand in for them; they
// cannot be run or loaded.
bool make_placeholder(const std::filesystem::path &out, std::string &error)
{
    return write_text(out, "Placeholder for the RePlug tutorial (" + out.filename().string() + "). This is a text file.\n",
                      error);
}
// RePlug's own record of what it installed (modules/ReDeploy/scripts/universal_replug.py), so that 1 practice plugin can be removed.
bool make_record(const std::filesystem::path &out, std::string &error)
{
    std::ifstream in(out.parent_path().parent_path() / PACKAGES COMPASS, std::ios::binary);
    const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(in), {}};
    if (bytes.empty())
    {
        error = "The practice plugin is missing.";
        return false;
    }
    return write_text(out,
                      "{\n  \"schema\": \"resource-universal-plugins-v1\",\n  \"plugins\": {\n    \"practice_compass.dll\": {\n"
                      "      \"name\": \"" COMPASS "\",\n      \"path\": \"" PACKAGES COMPASS "\",\n      \"sha256\": \"" +
                          rsr::sha256_hex(bytes) + "\",\n      \"listed\": true,\n      \"original\": null\n    }\n  }\n}\n",
                      error);
}
RSR_TUTORIAL_EXAMPLE("replug/game/r5apex.exe", make_placeholder);
RSR_TUTORIAL_EXAMPLE("replug/game/bin/x64_retail/plugins/PluginLoader.dll", make_placeholder);
RSR_TUTORIAL_EXAMPLE("replug/game/bin/x64_retail/plugin-packages/Practice_Lantern.dll", make_placeholder);
RSR_TUTORIAL_EXAMPLE("replug/game/bin/x64_retail/plugin-packages/Practice_Compass.dll", make_placeholder);
RSR_TUTORIAL_EXAMPLE("replug/game/.resource-universal-plugins/installed.json", make_record);

void begin(Tutorial &t)
{
    t.examples("replug");
}
Step game_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("replug.example_open", "This step needs the practice game folder.");
}
Step open_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .target("replug.game")
        .missing("Game folder is in the bar at the top of RePlug.")
        .action("Click Do it for me.")
        .path(GAME)
        .on_state("replug.example_open")
        .request("replug.load_example", GAME)
        .wait_state("replug.example_open");
}

RSR_TUTORIAL_LESSON("replug.example_open", "Open the practice game folder")
{
    open_step(t, "Open the practice game folder",
              "This small practice folder is laid out like a game with 3 plugins. Your real game is not touched, and "
              "your own folder comes back when the tutorial ends.");
}
RSR_TUTORIAL_LESSON("replug.can_roll_back", "Make a change first")
{
    t.step("Remove a plugin",
           "There is nothing to undo yet, so click Remove plugin. This only changes the practice folder.")
        .open("replug.select", COMPASS)
        .target("replug.remove")
        .missing("Remove plugin is on the right side, under the details of the selected plugin.")
        .action("Click Remove plugin.")
        .on_state("replug.can_roll_back");
}

// ------------------------------------------------------------------------------------------------------------ start here
RSR_TUTORIAL("replug.start", "replug", "Start here", "See which plugins a game loads, remove one and undo it.")
{
    begin(t);
    t.step("What RePlug is for",
           "A plugin is a DLL, a file of program code that the game loads when it starts. Plugins can add things that "
           "a mod cannot. RePlug lists them, installs and removes them, and can undo every change it makes.");
    open_step(t, "Open a practice game",
              "This tour uses a small folder laid out like a game with 3 plugins. Your real game is not touched, and "
              "your own folder comes back when the tutorial ends.");
    game_step(t, "The rack",
              "Each cartridge in the rack is 1 plugin. The big number is its slot, and slot 1 loads first. Under it "
              "are the name, who installed the plugin and its state.")
        .target("replug.rack")
        .missing("The rack is the large area on the left of RePlug.");
    game_step(t, "The plugin loader",
              "The game itself loads only 1 plugin DLL. PluginLoader.dll takes that place and loads all the others. The "
              "orange line shows that it powers the rack.")
        .target("replug.loader")
        .missing("The loader is at the top left of the rack. Scroll up if you cannot see it.");
    game_step(t, "Pick a plugin", "Click a cartridge to see the details of that plugin. Try " COMPASS ".")
        .target("replug.plugin." COMPASS)
        .missing(COMPASS " is a cartridge in the rack. Scroll the rack if you cannot see it.")
        .action("Click " COMPASS ".")
        .on_click()
        .press("replug.plugin." COMPASS);
    game_step(t, "Plugin details", "The ticket shows the slot, the name and who installed the plugin. The line below it "
                               "shows where the file is in the game folder.")
        .open("replug.select", COMPASS)
        .target("replug.ticket")
        .missing("The ticket is at the top of the right side when a plugin is selected.");
    game_step(t, "Before you remove it",
              "This part shows what removing the plugin would do. Comes out names the files that leave the game. If "
              "the plugin had replaced an older file, you would also see what goes back in.")
        .open("replug.select", COMPASS)
        .target("replug.removal")
        .missing("When you remove it is on the right side, under the ticket.");
    game_step(t, "Remove it",
              "Remove plugin takes the DLL out and deletes its line in the load order. RePlug backs up both first. "
              "This is the practice folder, so it is safe to try.")
        .open("replug.select", COMPASS)
        .target("replug.remove")
        .missing("Remove plugin is on the right side, under the details of the selected plugin.")
        .action("Click Remove plugin.")
        .on_state("replug.compass_out");
    game_step(t, "Your change is on record", "History lists every change made with RePlug, newest first.")
        .target("replug.history")
        .missing("History is at the bottom of the right side. Scroll down if you cannot see it.");
    game_step(t, "Undo it", "Roll back restores the files of that change to how they were. The plugin returns to its "
                            "slot.")
        .need("replug.can_roll_back", "This step needs a change that can be undone.")
        .target("replug.rollback")
        .missing("Roll back is beside a change in History, on the right side.")
        .action("Click Roll back.")
        .on_state("replug.changed");
    t.step("With your real game",
           "RePlug uses the game folder from Settings, or one you pick with Browse. Close the game before you change "
           "plugins, and restart it afterwards. The other RePlug tutorials are in the Tutorials menu in the menu bar.");
}

// ------------------------------------------------------------------------------------------------------------- the page
RSR_TUTORIAL("replug.page", "replug", "Reading the rack", "Folder, load order, owners and missing files.")
{
    begin(t);
    game_step(t, "The game folder",
              "This is the folder RePlug works with. It must contain a game that RUT recognises. The name of the game "
              "is beside it.")
        .target("replug.game")
        .missing("Game folder is in the bar at the top of RePlug.");
    game_step(t, "Browse",
              "Browse picks another game folder, and RePlug remembers it. You do not need it now because the practice "
              "folder is open.")
        .target("replug.browse")
        .missing("Browse is beside the game folder in the bar at the top.")
        .action("Do not click it now. Press Next.");
    game_step(t, "Load order",
              "The order comes from a small text file named plugins.txt, which is read from top to bottom. A plugin "
              "that needs another one must come after it.")
        .target("replug.rack")
        .missing("The rack is the large area on the left of RePlug.");
    game_step(t, "Who installed it",
              "This plugin says Other, which means it was added by hand or by another program. RePlug shows it, but "
              "only removes what RUT installed. The colours are explained under the rack.")
        .target("replug.plugin." LANTERN)
        .missing(LANTERN " is a cartridge in the rack. Scroll the rack if you cannot see it.")
        .action("Click " LANTERN ".")
        .on_click()
        .press("replug.plugin." LANTERN);
    game_step(t, "Why it cannot be removed", "Remove plugin is disabled for this plugin, and the text above it gives the reason.")
        .open("replug.select", LANTERN)
        .target("replug.remove")
        .missing("Remove plugin is on the right side, under the details of the selected plugin.");
    game_step(t, "A missing file",
              "File missing means that the load order names a plugin whose DLL is not in the folder, so the game "
              "cannot load it. Install the DLL again, or delete its line in plugins.txt.")
        .target("replug.plugin." NOTEBOOK)
        .missing(NOTEBOOK " is the last plugin in the rack. Scroll the rack if you cannot see it.");
    game_step(t, "Refresh the rack", "If you change something in the folder yourself, click Refresh or press F5 to read it "
                               "again.")
        .target("replug.refresh")
        .missing("Refresh is in the bar at the top, on the right.")
        .action("Click Refresh.")
        .on_click()
        .wait_state("replug.idle")
        .press("replug.refresh");
    game_step(t, "The bottom line",
              "The bottom line shows what RePlug is doing. While the game is running it says that changes are blocked, "
              "because Windows does not allow a DLL that is in use to be replaced.")
        .target("replug.status")
        .missing("The status line is at the very bottom of RePlug.");
}

// ------------------------------------------------------------------------------------------------------ install and undo
RSR_TUTORIAL("replug.install", "replug", "Install and undo", "How plugins are installed, what is refused and how Roll "
                                                             "back works.")
{
    begin(t);
    game_step(t, "Install a plugin",
              "Install plugin DLL asks for 1 or more DLL files and adds them to the end of the load order. If a plugin "
              "needs another one, install the needed one first.")
        .target("replug.install")
        .missing("Install plugin DLL is at the right end of the bar at the top.")
        .action("Do not click it now. Press Next.");
    game_step(t, "The checks",
              "Before anything is written, RePlug checks that the file is a 64-bit Windows DLL and has the parts this game "
              "expects from a plugin. If not, the cartridge pops out, the reason is shown and nothing changes.")
        .target("replug.rack")
        .missing("The rack is the large area on the left of RePlug.");
    game_step(t, "Updating a plugin",
              "Installing a DLL whose name is already in the rack replaces the old file. RePlug keeps the replaced "
              "file and puts it back if you remove the plugin later.")
        .target("replug.install")
        .missing("Install plugin DLL is at the right end of the bar at the top.");
    game_step(t, "Make a change", "Remove " COMPASS " from the practice folder so that there is something to undo.")
        .open("replug.select", COMPASS)
        .target("replug.remove")
        .missing("Remove plugin is on the right side, under the details of the selected plugin.")
        .action("Click Remove plugin.")
        .on_state("replug.compass_out");
    game_step(t, "Roll it back",
              "Roll back undoes 1 change. RePlug refuses if the files have changed again since then, so that newer "
              "work is not lost. In that case, undo the newer change first.")
        .need("replug.can_roll_back", "This step needs a change that can be undone.")
        .target("replug.rollback")
        .missing("Roll back is beside a change in History, on the right side.")
        .action("Click Roll back.")
        .on_state("replug.changed");
    game_step(t, "After the undo",
              "The change now says Rolled back. The undo is a change too, so it is also in the list.")
        .target("replug.history")
        .missing("History is at the bottom of the right side. Scroll down if you cannot see it.");
    t.step("If something goes wrong",
           "Messages appear at the top of the rack. Click one to close it. The usual cause is that the game is still "
           "running. Close it and try again.");
}
} // namespace
