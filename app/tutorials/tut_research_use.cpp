// ReSearch tutorials, third part: the info panel and export. The example files and lessons are in tut_research.cpp.
#include "foundation/ui_tutorial.hpp"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

void begin(Tutorial &t)
{
    t.examples("research");
    t.unsaved("research.unsaved");
}
Step plate_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .need("research.open.pack", "This step works on the example package.")
        .open("research.select", "matl:material/tutorial/plate.rpak");
}
Step crate_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .need("research.open.models", "This step works on the example models.")
        .open("research.select", "mdl_:mdl/tutorial/crate.rmdl");
}

// ================================================================================================ 12. info panel
RSR_TUTORIAL("research.info", "research", "The info panel",
             "Details about an asset, its connections to other assets, and the buttons that send it to other modules.")
{
    begin(t);

    plate_step(t, "The tabs",
               "The tabs depend on the asset. A model has Model, Materials and Sequences. Other assets have Asset. "
               "Details is always there.")
        .target("research.panel.info")
        .missing("The info panel is on the right of ReSearch.")
        .open("research.info_tab", "asset");

    plate_step(t, "Open Details", "Details shows the exact name, the type and how the asset is stored.")
        .target("research.panel.info")
        .action("Click Details, or click Do it for me.")
        .missing("The Details tab is in the info panel on the right.")
        .on_state("research.tab.details")
        .request("research.info_tab", "details");

    plate_step(t, "Dependencies",
               "\"Dependencies\" lists what this asset needs. This plate needs its textures and its shader set. The "
               "last column shows which package contains each one.")
        .target("research.panel.info")
        .missing("\"Dependencies\" is in the Details tab on the right.")
        .open("research.info_tab", "details");

    plate_step(t, "Used by",
               "\"Used by\" lists the open assets that need this one. Check it before you change something, so you "
               "know what else will be affected.")
        .target("research.panel.info")
        .missing("\"Used by\" is in the Details tab on the right.")
        .open("research.info_tab", "details");

    crate_step(t, "The buttons",
               "Export saves files to a folder. Port moves the asset to another game with RePort. Pack puts it in a "
               "new package with RePackage. Port and Pack open other modules, so this tutorial does not use them.")
        .target("kit.button.Port")
        .focus("kit.button.Export")
        .focus("kit.button.Pack")
        .missing("The buttons are in the info panel on the right.")
        .open("research.info_tab", "asset");

    crate_step(t, "More actions", "This button opens a list of less common actions.")
        .target("kit.icon_button.asset-more")
        .focus("research.panel.info")
        .action("Click the button and look at the list, then press Next.")
        .missing("The button is beside Export, Port and Pack in the info panel.")
        .open("research.info_tab", "asset");

    t.step("Where to go next", "The last ReSearch tutorial covers export.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}

// ==================================================================================================== 13. export
RSR_TUTORIAL("research.export", "research", "Export 1 or many assets",
             "Choose formats, export an asset with everything it needs, export many at once, and read the report.")
{
    begin(t);

    crate_step(t, "Export options", "The small arrow beside Export opens the export options.")
        .target("kit.icon_button.export-options")
        .focus("research.export_options")
        .action("Click the small arrow.")
        .missing("The arrow is left of Export, at the right end of the bar at the top.")
        .on_click();

    crate_step(t, "Export scope",
               "The scope sets how much is saved. Automatic takes the asset and what it needs. For a rig, it takes "
               "only the animations. \"Selected assets only\" adds nothing else. \"All referenced assets\" takes "
               "everything that is linked.")
        .target("settings.export.scope")
        .focus("research.export_options")
        .action("Open the list and pick \"Selected assets only\".")
        .missing("Click the small arrow beside Export at the top to see the options.")
        .on_edit();

    crate_step(t, "Output format",
               "\"Native files\" keeps the game's own formats. SMD, CAST and RMAX are for 3D programs. \"QC + SMD\" "
               "also writes a QC, the script used to compile the model again. \"Collision OBJ\" and \"Collision STL\" "
               "save only the collision shape.")
        .target("research.export_format")
        .focus("research.export_options")
        .action("Open the list and pick a format.")
        .missing("Click the small arrow beside Export at the top to see the options.")
        .on_edit();

    crate_step(t, "Raw data",
               "\"Export raw diagnostic data\" saves the bytes exactly as they are in the package. Leave it off unless you "
               "want to study the format.")
        .target("research.export_raw")
        .focus("research.export_options")
        .missing("Click the small arrow beside Export at the top to see the options.");

    crate_step(t, "Other formats",
               "The image and sound formats are in Preferences, under Export. When the tutorial ends, the scope, model "
               "format and raw option return to your own choices.")
        .target("kit.icon_button.export-options")
        .missing("The arrow is left of Export, at the right end of the bar at the top.");

    crate_step(t, "Export the crate",
               "RUT asks for a folder and starts in the practice folder, so none of your files are touched. Pick that "
               "folder.")
        .target("kit.header.primary")
        .focus("research.panel.preview")
        .action("Click Export, then confirm the folder.")
        .missing("Export is at the right end of the bar at the top of ReSearch.")
        .open("research.export_folder", "crate")
        .on_state("research.exported");

    t.step("Select many assets", "You can export several assets at once. Click a row, then hold Ctrl and click some more.")
        .need("research.open.pack", "This step works on the example package.")
        .target("research.panel.list")
        .action("Hold Ctrl and click a few more rows.")
        .missing("The list is the panel on the left of ReSearch.")
        .open("research.table", "off")
        .open("research.show", "txtr:texture/tutorial/crate_col.rpak")
        .on_state("research.multi");

    t.step("Export them together",
           "The number on the button is how many assets you selected. They are all exported to the same folder.")
        .need("research.multi", "Select 2 or more assets in the list first. Hold Ctrl and click the rows.")
        .target("kit.header.primary")
        .focus("research.panel.list")
        .action("Click Export, then confirm the folder.")
        .missing("Export is at the right end of the bar at the top of ReSearch.")
        .open("research.export_folder", "many")
        .on_state("research.exported");

    t.step("The report",
           "Every export writes a report beside the folder, named after the folder with .export-report.json at the "
           "end. If a file is missing, check the report first.")
        .target("research.panel.preview")
        .missing("The preview is the large area in the middle of ReSearch.");

    t.step("Exports and your project",
           "RUT also records each export in the open project, so you can find it again in the Project module.");

    t.step("Where to go next",
           "You have seen all of ReSearch. To move an asset to another game, try the RePort tutorials. To make your own "
           "package, try RePackage.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}
} // namespace
