// Mod browser tutorial. Contract: research/tutorials/API.md. It only shows the window: installing and publishing are always
// the user's own click, and nothing here needs a connection.
#include "foundation/ui_tutorial.hpp"

namespace
{
RSR_TUTORIAL("modbrowser.start", "modbrowser", "Start here", "Find a mod, install it, look after your mods and publish your own.")
{
    t.step("Browse", "Every mod of the community is here, with its picture, its team and how often it was downloaded.")
        .target("mods.grid")
        .missing("The mods are in the middle of Browse.")
        .request("mods.show", "browse");
    t.step("Find a mod", "Type a word of its name, its team or its description. The lists on the left keep only the kinds of mods you tick.")
        .target("mods.search")
        .missing("The search box is above the mods.");
    t.step("Install it",
           "Click Install under a mod. RUT downloads it, unpacks it and puts it in the game, with every mod it needs. Click "
           "its picture instead to read about it and to pick an older version.")
        .target("mods.grid")
        .missing("The mods are in the middle of Browse.");
    t.step("Your mods", "Click Installed. Turn a mod off without removing it, update it or remove it.")
        .target("mods.tab.Installed")
        .missing("Installed is at the top left of the page.")
        .action("Click Installed.")
        .on_click();
    t.step("A mod you already have", "Click this for a mod in an archive on this PC, or drop the archive on the page.")
        .target("mods.file")
        .missing("Install from a file is at the top right of Browse and Installed.");
    t.step("Publish your own", "Choose the folder of your mod, give it a picture and say what it does. RUT packs and sends it.")
        .target("mods.folder")
        .missing("The mod folder is on the left of Publish.")
        .request("mods.show", "publish");
}
} // namespace
