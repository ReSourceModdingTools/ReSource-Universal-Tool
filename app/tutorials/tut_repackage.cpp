// RePackage tutorials. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/repackage.
// "repackage.run" takes a ';' list of small commands (open a list, show a tab, select an asset). The page carries them
// out on a tutorial session of its own, so the user's saved package list is never replaced.
#include "foundation/ui_tutorial.hpp"

#define RUN "repackage.run"
#define MANIFEST "repackage/tutorial_manifest.json"
#define ITEMS "repackage/assets/datatable/tutorial_items.csv"
#define SPARE "repackage/assets/datatable/tutorial_spare.csv"
#define COLOUR "repackage/assets/texture/tutorial/crate_col.dds"
#define NORMAL "repackage/assets/texture/tutorial/crate_nml.dds"
#define MATERIAL "repackage/links/material/tutorial/crate.json"
// Keeps the example list when it is already there, otherwise opens it.
#define LIST "manifest=" MANIFEST

namespace
{
// ================================================================================================ 1. Start here
RSR_TUTORIAL("repackage.start", "repackage", "Start here", "What RePackage does and what each part of the page is for.")
{
    t.examples("repackage");
    t.unsaved("repackage.unsaved");

    t.step("What RePackage does",
           "The game reads its content from package files called RPAKs. An RPAK holds many assets, such as textures, "
           "models and tables, in 1 file. RePackage builds an RPAK from loose asset files on your PC. This tour uses a "
           "small example list, and your own list comes back when the tutorial ends.")
        .open(RUN, "open=" MANIFEST ";tab=properties;view=grid;folder=all")
        .sharp();

    t.step("The asset folders",
           "This column shows the folders your package uses. The first row is the asset folder, the main folder that "
           "holds all your assets. RePackage uses it to work out the name of each asset inside the package.")
        .target("repackage.folder.texture/tutorial")
        .focus("repackage.panel.tree")
        .action("Click a folder below the first row to show only its assets.")
        .missing("The folders are in the left column, under Asset folder.")
        .open(RUN, LIST ";folder=all;filter=")
        .on_state("repackage.folder_open")
        .press("repackage.folder.texture/tutorial");

    t.step("Show everything again",
           "The list in the middle now shows only 1 folder. Click the top row, the asset folder, to show all assets "
           "again.")
        .target("repackage.folder_all")
        .focus("repackage.panel.tree")
        .focus("repackage.panel.list")
        .action("Click the first row in the folder list.")
        .missing("The first row is in the left column, just below the Filter box.")
        .open(RUN, LIST ";folder=some")
        .on_state("repackage.folder_all_shown")
        .press("repackage.folder_all");

    t.step("The asset list",
           "Each picture in the case is 1 asset that will go into the package. Its light shows the state. Green means "
           "ready, yellow means there is something to check, and red means it has to be resolved before you build.")
        .target("repackage.asset.tutorial_items")
        .focus("repackage.panel.list")
        .action("Click an asset to select it.")
        .missing("The assets are in the middle of the page.")
        .open(RUN, LIST ";folder=all;filter=;view=grid;select=none")
        .on_state("repackage.selected")
        .press("repackage.asset.tutorial_items");

    t.step("The preview",
           "Select a texture and its picture takes the middle of the page, with the other textures below it. Other "
           "asset types stay in the case, and Properties shows their type and size.")
        .target("repackage.panel.preview")
        .missing("The preview is in the middle of the page when a texture is selected.")
        .open(RUN, LIST ";folder=all;filter=;select=crate_col");

    t.step("The package summary",
           "This plate sums up the package. \"Assets\" is how many you have, \"Source size\" is how much space their "
           "files take, and \"Target\" is the game it is for. \"Status\" says \"Ready\" or shows how many problems "
           "there are to resolve. \"Will build\" is the file a build creates.")
        .target("repackage.panel.preview")
        .missing("The summary is in Properties, in the right column.")
        .open(RUN, LIST ";folder=all;filter=;select=none");

    t.step("Properties",
           "The right side holds the settings. \"Properties\" shows the selected asset first and the package settings "
           "below it: the package name, the asset folder and the output folder, where RePackage writes the finished "
           "files.")
        .target("repackage.panel.right")
        .missing("Properties is the first tab at the top of the right column.")
        .open(RUN, LIST ";tab=properties");

    t.step("The Advanced tab",
           "\"Advanced\" shows the package as text: the list of every asset and its settings, and the build log below "
           "it. You never have to use it.")
        .target("kit.segmented.pk-tab")
        .focus("repackage.panel.right")
        .action("Click \"Advanced\" to read the list.")
        .missing("Advanced is the second tab at the top of the right column.")
        .open(RUN, LIST ";tab=properties;json=live")
        .on_state("repackage.manifest_tab")
        .press("kit.segment.pk-tab.Advanced");

    t.step("The game",
           "This switch sets which game the package is for. \"Apex Season 3\" is for Season 3 Apex Legends. \"TF|2\" "
           "is for TF|2. It does not convert your assets from one game to the other.")
        .target("kit.segmented.pk-target")
        .focus("repackage.header")
        .missing("The game switch is in the bar at the top of the page.")
        .open(RUN, LIST);

    t.step("Check and Build RPAK",
           "\"Check\" checks the list for problems without building anything. \"Build RPAK\" creates the package "
           "files in the output folder. You use both in the next tutorial, so do not click them now.")
        .target("kit.header.primary")
        .focus("kit.button.Check")
        .focus("repackage.header")
        .missing("Both buttons are at the right end of the bar at the top of the page.")
        .open(RUN, LIST);

    t.step("You know the page",
           "The usual order is: name the package, add files, fix problems, build. The tutorial \"Build your first "
           "package\" goes through this from an empty list with small example files.")
        .open(RUN, LIST ";tab=properties")
        .sharp();
}

// ================================================================================================ 2. First package
RSR_TUTORIAL("repackage.first", "repackage", "Build your first package",
             "From an empty list to a finished RPAK, with small example files.")
{
    t.examples("repackage");
    t.unsaved("repackage.unsaved");

    t.step("Start with an empty package",
           "This package is empty. \"Add files\" picks files from your PC. \"Open list\" loads a list you saved "
           "before. \"New list\" clears the page and starts a new list.")
        .target("kit.empty_state.pk-empty")
        .focus("repackage.panel.centre")
        .missing("The 3 buttons are in the middle of the page while the list is empty.")
        .open(RUN, "empty;expect=" MANIFEST ";tab=properties;view=grid;folder=all;filter=");

    t.step("Add the first file",
           "The first example is a small table named tutorial_items.csv. A CSV file is a table saved as plain text. "
           "RePackage does not move or copy the file. It only remembers where the file is.")
        .target("kit.button.Add files")
        .focus("repackage.panel.tree")
        .focus("repackage.panel.centre")
        .action("Click \"Do it for me\", or click \"Add files\" and pick the file below.")
        .path(ITEMS)
        .missing("Add files is at the top of the left column.")
        .open(RUN, "expect=" MANIFEST ";folder=all;filter=")
        .on_state("repackage.has_table")
        .wait_state("repackage.idle")
        .request(RUN, "load=" ITEMS);

    t.step("RePackage filled in the folders",
           "RePackage recognised the file as a datatable, which is a table the game can read. The file was in a "
           "folder named \"datatable\", so the folder above it became the \"Asset folder\". RePackage also chose an "
           "\"Output\" folder named \"repak_output\" next to the asset folder. You can change both.")
        .need("repackage.has_table", "This step needs the example table in the list.")
        .target("repackage.package.path.root")
        .focus("repackage.package.path.out")
        .focus("repackage.package")
        .missing("Asset folder and Output are in Properties, under Package.")
        .open(RUN, "tab=properties;select=none");

    t.step("Name the package",
           "This name becomes the file name of your package. Use letters, digits, underscores and hyphens, without "
           "spaces.")
        .need("repackage.has_table", "This step needs the example table in the list.")
        .target("repackage.package.name")
        .focus("repackage.package")
        .action("Click \"Name\" and type my_first_pak.")
        .missing("Name is in Properties, under Package.")
        .open(RUN, "expect=" MANIFEST ";tab=properties;select=none")
        .on_state("repackage.example_name")
        .wait_state("repackage.idle")
        .type("repackage.package.name", "my_first_pak");

    t.step("Check the file it will make",
           "This line shows the full path of the package that will be built. It updates when you change the name or "
           "the output folder. In this tutorial, the path is inside the tutorial folder, not in your game.")
        .need("repackage.has_table", "This step needs the example table in the list.")
        .target("repackage.package.output_file")
        .focus("repackage.package")
        .missing("The path is in Properties, just below Output. It appears once the package has a name.")
        .open(RUN, "tab=properties;select=none");

    t.step("Add the textures",
           "Now add 2 textures. A texture is a picture the game puts on a surface. RePackage reads textures as DDS "
           "files, an image format that graphics cards can use directly. You can add several files at once.")
        .need("repackage.has_table", "This step needs the example table in the list.")
        .target("kit.button.Add files")
        .focus("repackage.panel.tree")
        .focus("repackage.panel.centre")
        .action("Click \"Do it for me\", or click \"Add files\" and pick crate_col.dds and crate_nml.dds in the folder "
                "below.")
        .path("repackage/assets/texture/tutorial")
        .missing("Add files is at the top of the left column.")
        .open(RUN, "folder=all;filter=;view=grid")
        .on_state("repackage.has_textures")
        .wait_state("repackage.idle")
        .request(RUN, "load=" COLOUR "," NORMAL);

    t.step("Look at a texture", "The preview shows the picture, so you can make sure it is the right file.")
        .need("repackage.has_textures", "This step needs the example textures in the list.")
        .target("repackage.asset.crate_col")
        .focus("repackage.panel.list")
        .focus("repackage.panel.preview")
        .action("Click the texture crate_col.")
        .missing("The assets are in the middle of the page. Clear the Filter box if you do not see crate_col.")
        .open(RUN, "folder=all;filter=;view=grid;select=none")
        .on_state("repackage.selected_texture")
        .press("repackage.asset.crate_col");

    t.step("Check the asset details",
           "RePackage reads the file and works out its \"Type\", so you do not need to choose it. \"Size\" is the "
           "space the file takes on your disk.")
        .need("repackage.has_textures", "This step needs the example textures in the list.")
        .target("repackage.asset_versions")
        .focus("repackage.asset_details")
        .missing("These lines are in Properties, below Type, when an asset is selected.")
        .open(RUN, "tab=properties;select=crate_col");

    t.step("Check the package",
           "\"Check\" checks the name, the folders, each file and each asset type. It does not build a package. "
           "RePackage also checks in the background after each change.")
        .need("repackage.has_textures", "This step needs the example textures in the list.")
        .target("kit.button.Check")
        .focus("repackage.header")
        .focus("repackage.panel.right")
        .action("Click \"Check\".")
        .missing("Check is in the bar at the top of the page, left of Build RPAK.")
        .open(RUN, "tab=properties")
        .on_state("repackage.validated")
        .wait_state("repackage.idle")
        .request(RUN, "validate");

    t.step("Read the result",
           "If there are problems, a box at the top of \"Properties\" lists each one. You must fix them before you can "
           "save or build. If there is no box, the check found nothing that blocks the build.")
        .need("repackage.has_textures", "This step needs the example textures in the list.")
        .target("repackage.panel.right")
        .missing("Properties is the first tab at the top of the right column.")
        .open(RUN, "tab=properties");

    t.step("Build the package",
           "Building writes new files to the output folder shown in \"Properties\". A new build replaces files with "
           "the same names there. If the build fails, the older files are still in the build's own folder. The "
           "tutorial never builds for you.")
        .need("repackage.has_textures", "This step needs the example textures in the list.")
        .target("kit.header.primary")
        .focus("repackage.header")
        .focus("repackage.panel.right")
        .action("Click \"Build RPAK\", or press Skip step if you do not want to write files.")
        .missing("Build RPAK is at the right end of the bar at the top of the page.")
        .open(RUN, "tab=properties;select=none")
        .on_state("repackage.build_finished");

    t.step("Read the build result",
           "A successful build shows \"RPAK built\". A failed build shows \"RPAK build failed\" and \"Properties\" "
           "gives the reason. The \"Build log\" is everything RePackage printed while it worked.")
        .need("repackage.has_textures", "This step needs the example textures in the list.")
        .target("repackage.log.text")
        .focus("repackage.header")
        .focus("repackage.panel.right")
        .missing("The build log is at the bottom of the Advanced tab in the right column.")
        .open(RUN, "tab=manifest;log=open");

    t.step("Find your package",
           "\"Open output\" opens the output folder in Windows and selects the new RPAK. You may also see STARPAK "
           "files, which hold large texture data that the game loads when needed. Keep the STARPAK files with their "
           "RPAK.")
        .need("repackage.has_textures", "This step needs the example textures in the list.")
        .target("repackage.open_output")
        .focus("repackage.panel.centre")
        .action("Click \"Open output\", or press Skip step.")
        .missing("Open output is above the asset list, on the right.")
        .open(RUN, "tab=properties")
        .on_click();

    t.step("Your first package is done",
           "You named a package, added assets, checked them and learned how to build. Your own list comes back when "
           "the tutorial ends. The example files are made again each time a tutorial starts, so copy anything you "
           "want to keep. The tutorial \"Save and open lists\" shows how to keep a list for later.")
        .sharp();
}

// ================================================================================================ 3. Add files
RSR_TUTORIAL("repackage.add", "repackage", "All the ways to add files",
             "Buttons, menus, drag and drop, and files that are on disk but not in the list.")
{
    t.examples("repackage");
    t.unsaved("repackage.unsaved");

    t.step("3 ways to add files",
           "You can use the \"Add files\" button or the \"Assets\" menu, or drag files from Windows. All of them "
           "add to the same list. Source files stay where they are.")
        .target("repackage.panel.tree")
        .missing("The left column holds the folders and the Add files button.")
        .open(RUN, "empty;load=" ITEMS ";folder=all;filter=;disk=closed");

    t.step("The Add files button",
           "\"Add files\" is beside \"Asset folder\" at the top of the left column. It opens a Windows window where "
           "you pick files.")
        .target("kit.section.ASSET ROOT")
        .focus("repackage.panel.tree")
        .action("Click \"Do it for me\", or click \"Add files\" and pick the file below.")
        .path(COLOUR)
        .missing("Add files is at the top of the left column.")
        .open(RUN, "load=" ITEMS ";watch=crate_col")
        .on_state("repackage.watched_in_list")
        .wait_state("repackage.idle")
        .request(RUN, "load=" COLOUR);

    t.step("The Assets menu",
           "\"Add files...\" is at the top of this menu. Below it are \"Find linked files\", \"Check\", \"Look for "
           "new files\" and \"Remove selected\", which later steps and tutorials explain.")
        .target("kit.header_menu.Assets")
        .focus("repackage.header")
        .action("Click \"Assets\" to open the menu.")
        .missing("Assets is in the bar at the top of the page, beside Package.")
        .open(RUN, "load=" ITEMS)
        .on_state("repackage.assets_menu_opened")
        .press("kit.header_menu.Assets");

    t.step("Drag and drop",
           "You can drag files or whole folders from Windows onto any part of this page. RePackage looks inside a "
           "folder for files. While you drag, the list shows how many files you will add. Release the mouse to add "
           "them.")
        .target("repackage.drop")
        .focus("repackage.panel.tree")
        .focus("repackage.panel.centre")
        .action("Drag the file below onto the page, or click \"Do it for me\".")
        .path(NORMAL)
        .missing("The drop area is at the bottom of the left column.")
        .open(RUN, "load=" ITEMS ";watch=crate_nml")
        .on_state("repackage.watched_in_list")
        .wait_state("repackage.idle")
        .request(RUN, "load=" NORMAL);

    t.step("Dropping a saved list",
           "If you drop a single saved list, RePackage opens it as the current list instead of adding it as an asset. "
           "Save your current list first if you want to keep it.")
        .target("repackage.drop")
        .focus("repackage.panel.tree")
        .missing("The drop area is at the bottom of the left column.")
        .open(RUN, "load=" ITEMS);

    t.step("Your own files are safe",
           "This tutorial works on an example list. If you add your own files now, RePackage keeps them aside and "
           "adds them to your own list when the tutorial ends. If you open your own list now, you get a message with "
           "an \"Open\" button to use later. Your source files are never changed.")
        .target("repackage.drop")
        .focus("repackage.panel.tree")
        .missing("The drop area is at the bottom of the left column.")
        .open(RUN, "load=" ITEMS);

    t.step("Files on disk that are not in the list",
           "RePackage also looks through the asset folder. \"In the folder, not added\" counts the asset files that "
           "are there but not in your package. During the search, the row says \"Looking for files\".")
        .target("repackage.disk")
        .focus("repackage.panel.tree")
        .action("Click \"In the folder, not added\" to see them.")
        .missing("The row is in the left column, below the folders.")
        .open(RUN, "load=" ITEMS ";disk=closed;watch=tutorial_spare")
        .on_state("repackage.disk_open")
        .press("repackage.disk");

    t.step("Add 1 of them",
           "The plus icon beside a file adds only that file. \"Add all\" adds every file in this part of the list. Use "
           "\"Add all\" with care in a large folder, because everything it adds goes into your package.")
        .target("repackage.disk.add.tutorial_spare.csv")
        .focus("repackage.panel.tree")
        .focus("repackage.panel.list")
        .action("Click the plus icon beside tutorial_spare.csv.")
        .missing("Open In the folder, not added in the left column and look for tutorial_spare.csv.")
        .open(RUN, "load=" ITEMS ";disk=open;watch=tutorial_spare")
        .on_state("repackage.watched_in_list")
        .press("repackage.disk.add.tutorial_spare.csv");

    t.step("Look again after changing files",
           "If another program puts new files in the asset folder, RePackage must look again. Choose \"Look for new "
           "files\" in the \"Assets\" menu. When \"In the folder, not added\" is open and lists files, it also has a "
           "\"Look again\" button.")
        .target("kit.header_menu.Assets")
        .focus("repackage.header")
        .focus("repackage.panel.tree")
        .missing("Assets is in the bar at the top of the page, beside Package.")
        .open(RUN, "load=" ITEMS ";disk=open")
        .press("kit.header_menu.Assets")
        .wait(0.6f)
        .press("repackage.menu.rescan");
}

// ================================================================================================ 4. Work with the list
RSR_TUTORIAL("repackage.list", "repackage", "Find, select and remove assets",
             "Filter, table view, selection and removal, for when your list gets long.")
{
    t.examples("repackage");
    t.unsaved("repackage.unsaved");

    t.step("Filter the list",
           "The \"Filter\" box shows only assets whose name or path contains your text. The other rows are hidden, not "
           "removed from the package.")
        .target("kit.search.##pk-filter")
        .focus("repackage.panel.tree")
        .focus("repackage.panel.list")
        .action("Type crate in the \"Filter\" box.")
        .missing("The Filter box is at the top of the left column.")
        .open(RUN, "open=" MANIFEST ";load=" SPARE ";view=grid;folder=all;filter=;select=none;watch_text=crate")
        .on_state("repackage.filter_as_asked")
        .wait_state("repackage.idle")
        .request(RUN, "filter=crate");

    t.step("Clear the filter",
           "An empty box shows every asset again. If an asset seems to be missing, check this box and the selected "
           "folder first.")
        .target("kit.search.##pk-filter")
        .focus("repackage.panel.tree")
        .focus("repackage.panel.list")
        .action("Delete the text in the \"Filter\" box.")
        .missing("The Filter box is at the top of the left column.")
        .open(RUN, LIST ";load=" SPARE ";filter=crate")
        .on_state("repackage.unfiltered")
        .wait_state("repackage.idle")
        .request(RUN, "filter=");

    t.step("Switch to the table",
           "\"Case\" shows your assets as pictures, \"Table\" as rows. The table makes it easier to compare names and "
           "paths.")
        .target("kit.segmented.pk-view")
        .focus("repackage.panel.centre")
        .action("Click \"Table\".")
        .missing("Case and Table are above the assets, at the right end.")
        .open(RUN, LIST ";load=" SPARE ";view=grid;filter=;folder=all")
        .on_state("repackage.table_view")
        .wait_state("repackage.idle")
        .request(RUN, "view=table");

    t.step("Read the table columns",
           "\"Asset path\" is the asset's name inside the package. \"Type\" is the kind of asset.")
        .target("repackage.panel.list")
        .missing("The table is in the middle of the page.")
        .open(RUN, LIST ";load=" SPARE ";view=table;filter=;folder=all");

    t.step("Arrange the columns",
           "Drag a header to move its column. Drag the line between 2 headers to change the width, or double-click it "
           "to fit the text. Right-click a header to show or hide columns, such as \"Source file\".")
        .target("repackage.panel.list")
        .missing("The table is in the middle of the page.")
        .open(RUN, LIST ";load=" SPARE ";view=table;select=none");

    t.step("Select 1 asset", "The selected asset appears in the preview and in \"Properties\".")
        .target("repackage.asset.tutorial_items")
        .focus("repackage.panel.list")
        .action("Click a row in the table.")
        .missing("The rows are in the table in the middle of the page.")
        .open(RUN, LIST ";load=" SPARE ";view=table;filter=;folder=all;select=none;tab=properties")
        .on_state("repackage.selected")
        .press("repackage.asset.tutorial_items");

    t.step("Select more than 1",
           "Hold Ctrl and click another row to add it to the selection, or click it again to take it out. Hold Shift "
           "and click to select every row between 2 rows.")
        .target("repackage.asset.crate_col")
        .focus("repackage.panel.list")
        .action("Hold Ctrl and click a second row.")
        .missing("The rows are in the table in the middle of the page.")
        .open(RUN, LIST ";view=table;filter=;folder=all;select=tutorial_items")
        .on_state("repackage.selected_several")
        .wait_state("repackage.idle")
        .request(RUN, "also=crate_col");

    t.step("The active asset",
           "\"Properties\" shows how many assets are selected. It edits only the active one, which is the one you "
           "clicked last.")
        .target("repackage.asset_details")
        .focus("repackage.panel.right")
        .focus("repackage.panel.list")
        .missing("The active asset is at the top of Properties in the right column.")
        .open(RUN, LIST ";view=table;filter=;folder=all;select=tutorial_items;also=crate_col;tab=properties");

    t.step("Select or clear everything",
           "Ctrl+A does the same as \"Select all\", and Esc does the same as \"Clear selection\".")
        .target("kit.header_menu.Select")
        .focus("repackage.header")
        .action("Click \"Select\" to open the menu.")
        .missing("Select is in the bar at the top of the page, beside Assets.")
        .open(RUN, LIST)
        .on_state("repackage.select_menu_opened")
        .press("kit.header_menu.Select");

    t.step("The right-click menu",
           "\"Reveal source file\" shows the file in Windows. \"Copy asset path\" copies the name used inside the "
           "package. \"Remove from package\" takes the asset out of the list.")
        .target("repackage.asset.crate_col")
        .focus("repackage.panel.list")
        .focus("repackage.asset_menu")
        .action("Right-click a row.")
        .missing("The rows are in the table in the middle of the page.")
        .open(RUN, LIST ";view=table;filter=;folder=all")
        .on_state("repackage.asset_menu_opened")
        .wait_state("repackage.idle")
        .request(RUN, "menu=crate_col");

    t.step("Remove an asset",
           "The row tutorial_spare is selected. Removing it only takes it out of the list. The file on your PC is not "
           "deleted. \"Bring back removed assets\" in the \"Assets\" menu puts it back.")
        .target("repackage.asset.tutorial_spare")
        .focus("repackage.panel.list")
        .action("Press Del, or choose \"Remove selected\" in the \"Assets\" menu.")
        .missing("Clear the Filter box and look for tutorial_spare in the list.")
        .open(RUN, LIST ";load=" SPARE ";filter=;folder=all;select=tutorial_spare;watch=tutorial_spare")
        .on_state("repackage.watched_gone")
        .wait_state("repackage.idle")
        .request(RUN, "select=tutorial_spare;remove");

    t.step("Change the size of the preview",
           "Drag the handle under the picture to give more room to it or to the textures below. Double-click it to "
           "restore "
           "the normal size. RePackage remembers the size you choose.")
        .target("pane.repackage.assets")
        .focus("repackage.panel.list")
        .focus("repackage.panel.preview")
        .missing("The handle is the thin line under the picture when a texture is selected.")
        .open(RUN, LIST ";view=grid;folder=all;filter=;select=crate_col");

    t.step("Resize the side columns",
           "You can also resize the left and right columns. Move the mouse to the edge between a column and the "
           "middle, then drag. Double-click the edge to restore the normal width.")
        .target("pane.repackage.props")
        .focus("pane.repackage.tree")
        .focus("repackage.panel.right")
        .focus("repackage.panel.tree")
        .action("Drag the left edge of the right column.")
        .missing("The right column holds Properties and Advanced.")
        .open(RUN, LIST ";tab=properties");
}

// ================================================================================================ 5. Asset properties
RSR_TUTORIAL("repackage.properties", "repackage", "Asset properties and types",
             "What each line of an asset means, the asset types, and which game each type fits.")
{
    t.examples("repackage");
    t.unsaved("repackage.unsaved");

    t.step("Pick an asset to inspect", "The settings of the selected asset appear at the top of \"Properties\".")
        .target("repackage.asset.tutorial_items")
        .focus("repackage.panel.list")
        .focus("repackage.panel.right")
        .action("Click the datatable tutorial_items.")
        .missing("The assets are in the middle of the page.")
        .open(RUN, "open=" MANIFEST ";tab=properties;view=grid;folder=all;filter=;select=none")
        .on_state("repackage.selected_table")
        .press("repackage.asset.tutorial_items");

    t.step("Asset path",
           "\"Asset path\" is the name the game uses to find this asset inside the package. It starts from the asset "
           "folder. It usually ends in .rpak even when your source file does not. A long path is shortened. Click it "
           "to see all of it.")
        .target("repackage.asset_path")
        .focus("repackage.asset_details")
        .action("Leave the path as it is, because it must match the source file.")
        .missing("Asset path is in Properties when an asset is selected.")
        .open(RUN, LIST ";tab=properties;select=tutorial_items");

    t.step("Source file",
           "\"Source file\" is the real file on your PC. The icon beside it, \"Reveal in Explorer\", shows the file in "
           "Windows.")
        .target("kit.icon_button.reveal")
        .focus("repackage.asset_details")
        .missing("Source file is in Properties, below Asset path.")
        .open(RUN, LIST ";tab=properties;select=tutorial_items");

    t.step("Type",
           "\"Type\" tells RePackage how to pack the file. The 4-letter code is the name the game uses. For example, "
           "\"dtbl\" is a datatable and \"txtr\" is a texture. RePackage detects the type itself, so you rarely need "
           "to change it.")
        .target("repackage.asset_type")
        .focus("repackage.asset_details")
        .missing("Type is in Properties, below Source file.")
        .open(RUN, LIST ";tab=properties;select=tutorial_items");

    t.step("See the asset types",
           "The list shows every type RePackage knows. Do not pick a new type here, because this file is already "
           "recognised.")
        .target("repackage.asset_type")
        .focus("repackage.asset_details")
        .action("Click \"Type\" to see the whole list, then click away to close it.")
        .missing("Type is in Properties, below Source file.")
        .open(RUN, LIST ";tab=properties;select=tutorial_items")
        .on_state("repackage.type_list_opened")
        .press("repackage.asset_type");

    t.step("What the common types are",
           "A model (mdl_) is a 3D object, a rig (arig) is the skeleton that moves it, and a sequence (aseq) is an "
           "animation. A material (matl) says how a surface looks, using textures (txtr) and a shader (shdr), which is "
           "a program that runs on the graphics card (pixel, vertex, compute and more). A shader set (shds) is the "
           "pair of shaders a material uses. UI images (uimg), datatables (dtbl) and settings (stgs) hold menu "
           "pictures, tables and values.")
        .target("repackage.asset_type")
        .focus("repackage.asset_details")
        .missing("Type is in Properties, below Source file.")
        .open(RUN, LIST ";tab=properties;select=tutorial_items");

    t.step("Change the type",
           "\"Type\" comes from the file. The only other choice is \"Pack the file unchanged\", for a file the game "
           "should get exactly as it is. \"Size\" is the space the file takes on your disk.")
        .target("repackage.asset_versions")
        .focus("repackage.asset_details")
        .missing("These lines are in Properties, below Type.")
        .open(RUN, LIST ";tab=properties;select=tutorial_items");

    t.step("Files RePackage does not know",
           "If RePackage cannot recognise a file, this area shows \"Not recognised\" and the reason. The package "
           "cannot be built while such a file is in the list. If the file is itself an RPAK or STARPAK, first extract "
           "its assets in the ReSearch module.")
        .target("repackage.asset_versions")
        .focus("repackage.asset_details")
        .missing("These lines are in Properties, below Type.")
        .open(RUN, LIST ";tab=properties;select=tutorial_items");

    t.step("Which types fit which game",
           "Some types can be built for only 1 game. Models, rigs, sequences, settings, texture lists and 4A "
           "materials are for \"Apex Season 3\" only, and \"RUI\" is for \"TF|2\" only. Textures, materials, shaders, "
           "datatables and UI images can be built for both. RePackage tells you when a type does not fit.")
        .target("kit.segmented.pk-target")
        .focus("repackage.header")
        .focus("repackage.asset_details")
        .missing("The game switch is in the bar at the top of the page.")
        .open(RUN, LIST ";tab=properties;select=tutorial_items");
}

// ================================================================================================ 6. Companions
RSR_TUTORIAL_LESSON("repackage.has_material", "Add the example material")
{
    t.step("Add the example material",
           "This part needs the example material named crate in the list. It is a text file that names 2 textures.")
        .target("kit.button.Add files")
        .focus("repackage.panel.tree")
        .focus("repackage.panel.centre")
        .action("Click \"Do it for me\".")
        .path(MATERIAL)
        .missing("Add files is at the top of the left column.")
        .open(RUN, "empty")
        .on_state("repackage.has_material")
        .wait_state("repackage.idle")
        .request(RUN, "load=" MATERIAL);
}

RSR_TUTORIAL("repackage.companions", "repackage", "Linked files",
             "Assets that need other files, and how RePackage finds them.")
{
    t.examples("repackage");
    t.unsaved("repackage.unsaved");

    t.step("Some assets need other files",
           "A material needs textures. A model can need extra files that hold its mesh or physics. If one is missing, "
           "the package may not build, or the asset may not work in the game.")
        .target("repackage.find_companions")
        .focus("repackage.panel.centre")
        .missing("Find linked files is above the asset list.")
        .open(RUN, "empty;tab=properties;view=grid;folder=all;filter=");

    t.step("Add the example material",
           "The example material is named crate. It is a text file that lists the 2 crate textures. This list is only "
           "for learning, because the example has no real shader to build with.")
        .target("kit.button.Add files")
        .focus("repackage.panel.tree")
        .focus("repackage.panel.centre")
        .action("Click \"Do it for me\", or click \"Add files\" and pick the file below.")
        .path(MATERIAL)
        .missing("Add files is at the top of the left column.")
        .open(RUN, "folder=all;filter=")
        .on_state("repackage.has_material")
        .wait_state("repackage.idle")
        .request(RUN, "load=" MATERIAL);

    t.step("The textures were added too",
           "When you add a file, RePackage reads its links and looks for the linked files under the asset folder. "
           "Here it found the 2 crate textures and added them to the list.")
        .need("repackage.has_material", "This step needs the example material in the list.")
        .target("repackage.panel.list")
        .missing("The list is in the middle of the page.")
        .open(RUN, "folder=all;filter=;view=grid;select=none");

    t.step("Linked files",
           "\"Uses\" lists what an asset needs, and \"Used by\" lists what needs it. A linked file that is "
           "missing gets its own card at the top of \"Properties\".")
        .need("repackage.has_material", "This step needs the example material in the list.")
        .target("repackage.asset.crate")
        .focus("repackage.panel.list")
        .focus("repackage.panel.right")
        .action("Click the material named crate.")
        .missing("The assets are in the middle of the page.")
        .open(RUN, "tab=properties;view=grid;folder=all;filter=;select=none")
        .on_state("repackage.selected_material")
        .press("repackage.asset.crate");

    t.step("Reading a warning",
           "This example names a shader set that does not exist, so a card says \"Linked file not found\". This does "
           "not always block you, because the game may already have it from another package. You must decide whether "
           "that is the case.")
        .need("repackage.has_material", "This step needs the example material in the list.")
        .target("repackage.panel.right")
        .missing("The card is at the top of Properties in the right column.")
        .open(RUN, "tab=properties;select=crate");

    t.step("Find linked files",
           "Use \"Find linked files\" after you put missing files in the asset folder. RePackage reads every link "
           "again and adds what it can find.")
        .need("repackage.has_material", "This step needs the example material in the list.")
        .target("repackage.find_companions")
        .focus("repackage.panel.centre")
        .action("Click \"Find linked files\".")
        .missing("Find linked files is above the asset list.")
        .open(RUN, "folder=all;filter=")
        .on_state("repackage.discovered")
        .press("repackage.find_companions");

    t.step("Extra settings",
           "This section shows the settings written for this asset as text. RePackage fills them in, so you can "
           "usually leave this alone. For models, \"$animrigs\" lists rigs and \"$sequences\" lists animations.")
        .need("repackage.has_material", "This step needs the example material in the list.")
        .target("kit.section.Extra settings")
        .focus("repackage.panel.right")
        .action("Click \"Extra settings\" to open it.")
        .missing("Extra settings is in Properties when an asset is selected.")
        .open(RUN, "tab=properties;select=crate;close=Extra settings")
        .on_state("repackage.links_open")
        .press("kit.section.Extra settings");

    t.step("Apply settings",
           "If you edit this text, click \"Apply settings\" to use it. RePackage then checks the package again. If "
           "the text is not valid, you see a message and nothing changes.")
        .need("repackage.has_material", "This step needs the example material in the list.")
        .target("kit.button.Apply settings")
        .focus("repackage.panel.right")
        .missing("Apply settings is in Properties, inside Extra settings.")
        .open(RUN, "tab=properties;select=crate;section=Extra settings");
}

// ================================================================================================ 7. Textures
RSR_TUTORIAL("repackage.texture", "repackage", "Inspect a texture",
             "Zoom, colour channels, smaller copies and pixel values in the preview.")
{
    t.examples("repackage");
    t.unsaved("repackage.unsaved");

    t.step("Open a texture", "The preview shows the picture and basic facts about it, such as its size.")
        .target("repackage.asset.crate_col")
        .focus("repackage.panel.list")
        .focus("repackage.panel.preview")
        .action("Click the texture crate_col.")
        .missing("The assets are in the middle of the page.")
        .open(RUN, "open=" MANIFEST ";view=grid;folder=all;filter=;select=none")
        .on_state("repackage.selected_texture")
        .press("repackage.asset.crate_col");

    t.step("Zoom and move",
           "Turn the mouse wheel over the picture to zoom, and drag with the left mouse button to move it. Press F to "
           "fit it to the view, or 1 to see it at 100 percent.")
        .target("repackage.panel.preview")
        .action("Try the mouse wheel, then press F.")
        .missing("The picture is in the middle of the page when a texture is selected.")
        .open(RUN, LIST ";folder=all;filter=;select=crate_col");

    t.step("Colour channels",
           "A picture is stored as red, green and blue channels, often with a fourth called alpha. Alpha usually holds "
           "transparency or another mask. \"R\", \"G\", \"B\" and \"A\" show 1 channel, and \"RGB\" shows the full "
           "picture.")
        .target("kit.segmented.ch")
        .focus("repackage.panel.preview")
        .action("Click \"R\", then click \"RGB\" to go back.")
        .missing("The channel buttons are at the top of the preview when a texture is selected.")
        .open(RUN, LIST ";folder=all;filter=;select=crate_col")
        .press("kit.segment.ch.R")
        .wait(1.5f)
        .press("kit.segment.ch.RGB");

    t.step("Smaller copies",
           "Game textures include smaller copies of the same picture, called mips. The game uses them when the surface "
           "is far away. This strip lets you look at each one.")
        .target("textureinspector.mips")
        .focus("repackage.panel.preview")
        .action("Click a smaller picture, then click the first one to go back.")
        .missing("The strip is at the bottom left of the preview. It is hidden when the preview is very small.")
        .open(RUN, LIST ";folder=all;filter=;select=crate_col");

    t.step("Read a pixel", "Rest the mouse on the picture to read the exact colour values of the pixel under it.")
        .target("repackage.panel.preview")
        .missing("The picture is in the middle of the page when a texture is selected.")
        .open(RUN, LIST ";folder=all;filter=;select=crate_col");

    t.step("View options",
           "\"View options\" has more ways to look at the picture. You can show alpha, a checkerboard behind "
           "transparent areas, a pixel grid, and details with a histogram, a small chart of how the picture's values "
           "are spread from dark to bright. These options do not change your file.")
        .target("kit.icon_button.view")
        .focus("repackage.panel.preview")
        .action("Click the \"View options\" icon.")
        .missing("The icon is at the top right of the preview when a texture is selected.")
        .open(RUN, LIST ";folder=all;filter=;select=crate_col")
        .on_click();

    t.step("Export a copy",
           "\"Export\" saves a copy of the texture. You can choose a PNG of the current mip, \"Every mip as PNG\", or "
           "\"Original DDS\". Windows asks where to save it, and your source file stays the same. You do not need this "
           "for building.")
        .target("kit.icon_button.export")
        .focus("repackage.panel.preview")
        .missing("The Export icon is at the top right of the preview when a texture is selected.")
        .open(RUN, LIST ";folder=all;filter=;select=crate_col");
}

// ================================================================================================ 8. Problems
RSR_TUTORIAL_LESSON("repackage.has_errors", "Make a problem on purpose")
{
    t.step("Make a problem on purpose",
           "The next part needs a package with a problem. A space or an exclamation mark in the name is enough.")
        .target("repackage.package.name")
        .focus("repackage.panel.right")
        .action("Type my package! in \"Name\".")
        .missing("Name is in Properties, under Package.")
        .open(RUN, LIST ";tab=properties;select=none")
        .on_state("repackage.has_errors")
        .wait_state("repackage.idle")
        .type("repackage.package.name", "my package!");
}

RSR_TUTORIAL("repackage.fix", "repackage", "Fix problems before you build",
             "Read the issue box, understand the common messages and fix the problems.")
{
    t.examples("repackage");
    t.unsaved("repackage.unsaved");

    t.step("Make a problem on purpose",
           "A package name cannot contain a space or an exclamation mark, so RePackage will report a problem.")
        .target("repackage.package.name")
        .focus("repackage.panel.right")
        .action("Type my package! in \"Name\".")
        .missing("Name is in Properties, under Package.")
        .open(RUN, "open=" MANIFEST ";tab=properties;view=grid;folder=all;filter=;select=none")
        .on_state("repackage.has_errors")
        .wait_state("repackage.idle")
        .type("repackage.package.name", "my package!");

    t.step("Read the issue box",
           "The box describes each problem. This one says which characters the package name can use. The check runs by "
           "itself shortly after you stop typing.")
        .need("repackage.has_errors", "This step needs a package with a problem.")
        .target("repackage.issues")
        .focus("repackage.panel.right")
        .missing("The box is at the top of Properties while there is a problem.")
        .open(RUN, "tab=properties;select=none");

    t.step("Fix the name", "The box disappears once the problem is fixed.")
        .need("repackage.has_errors", "This step needs a package with a problem.")
        .target("repackage.package.name")
        .focus("repackage.panel.right")
        .action("Type my_first_pak in \"Name\".")
        .missing("Name is in Properties, under Package.")
        .open(RUN, "expect=" MANIFEST ";tab=properties;select=none")
        .on_state("repackage.example_name_checked")
        .wait_state("repackage.idle")
        .type("repackage.package.name", "my_first_pak");

    t.step("Problems with 1 asset",
           "Each message sits on the asset it belongs to. For example, \"The file was not found\" means the file was "
           "moved or deleted after you added it.")
        .target("repackage.panel.right")
        .focus("repackage.panel.list")
        .missing("Problems are listed at the top of Properties in the right column.")
        .open(RUN, LIST ";tab=properties;select=none");

    t.step("Common fixes",
           "\"Choose the asset folder\" means \"Asset folder\" is empty or wrong. \"Choose an output folder\" means "
           "\"Output\" is empty. \"Add at least one asset\" means the list is empty. \"Another asset has the same "
           "path\" means the same asset is in the list 2 times, so remove 1 of them.")
        .target("repackage.package")
        .focus("repackage.panel.right")
        .missing("Asset folder and Output are in Properties, under Package.")
        .open(RUN, LIST ";tab=properties;select=none");

    t.step("Files that do not match",
           "\"The list says\" one type \"but the file is\" another means the list is older than the file. Remove the "
           "asset and add it again. \"made for another game\" on a model means it needs converting first, which "
           "RePort does.")
        .target("repackage.asset_type")
        .focus("repackage.panel.right")
        .missing("Type is in Properties when an asset is selected.")
        .open(RUN, LIST ";tab=properties;select=crate_col");

    t.step("Colours in the folder list",
           "A coloured edge on a folder means that an asset inside needs attention. Yellow means there is something to "
           "check. Red means something has to be resolved before you build. Click the folder to see only its assets.")
        .target("repackage.panel.tree")
        .missing("The folders are in the left column.")
        .open(RUN, LIST ";folder=all;filter=");

    t.step("Run a full check",
           "Run a check before you build. RePackage does its own final check of the file contents during the build, "
           "so a damaged file can still stop it.")
        .target("kit.button.Check")
        .focus("repackage.header")
        .action("Click \"Check\".")
        .missing("Check is in the bar at the top of the page, left of Build RPAK.")
        .open(RUN, LIST ";tab=properties")
        .on_state("repackage.validated")
        .wait_state("repackage.idle")
        .request(RUN, "validate");
}

// ================================================================================================ 9. Package settings
RSR_TUTORIAL("repackage.settings", "repackage", "Package settings, game and streams",
             "Asset folder, output, game, STARPAK files and the program that builds.")
{
    t.examples("repackage");
    t.unsaved("repackage.unsaved");

    t.step("Show the package settings",
           "The package settings are easiest to reach in \"Properties\" when no asset is selected.")
        .target("kit.header_menu.Select")
        .focus("repackage.header")
        .focus("repackage.panel.right")
        .action("Press Esc, or choose \"Clear selection\" in the \"Select\" menu.")
        .missing("Select is in the bar at the top of the page, beside Assets.")
        .open(RUN, "open=" MANIFEST ";tab=properties;view=grid;folder=all;filter=;select=crate_col")
        .on_state("repackage.selected_none")
        .press("kit.header_menu.Select")
        .wait(0.6f)
        .press("repackage.menu.clear_selection");

    t.step("Asset folder",
           "\"Asset folder\" is the folder that asset paths start from. Click the value to type a path, or click the "
           "folder icon to choose one. Nothing is moved or copied. If you choose the wrong folder, RePackage reports "
           "that files are not found.")
        .target("repackage.package.path.root")
        .focus("repackage.package.browse.root")
        .focus("repackage.package")
        .missing("Asset folder is in Properties, under Package.")
        .open(RUN, LIST ";tab=properties;select=none");

    t.step("Output",
           "\"Output\" is the folder where the finished RPAK and STARPAK files go. Use a folder of your own rather "
           "than the game folder, and test the package before you put it in the game.")
        .target("repackage.package.path.out")
        .focus("repackage.package.browse.out")
        .focus("repackage.package")
        .missing("Output is in Properties, below Asset folder.")
        .open(RUN, LIST ";tab=properties;select=none");

    t.step("Choose the game",
           "With \"TF|2\", RePackage checks the list for TF|2. Some assets only fit 1 of the 2 games.")
        .target("kit.segmented.pk-target")
        .focus("repackage.header")
        .focus("repackage.panel.right")
        .action("Click \"TF|2\".")
        .missing("The game switch is in the bar at the top of the page.")
        .open(RUN, LIST ";version=8;tab=properties;select=crate_col")
        .on_state("repackage.version_7")
        .press("kit.segment.pk-target.TF|2");

    t.step("Go back to Apex", "You can switch as often as you like. This never changes your source files.")
        .target("kit.segmented.pk-target")
        .focus("repackage.header")
        .focus("repackage.panel.right")
        .action("Click \"Apex Season 3\".")
        .missing("The game switch is in the bar at the top of the page.")
        .open(RUN, LIST ";version=7;tab=properties;select=crate_col")
        .on_state("repackage.version_8")
        .press("kit.segment.pk-target.Apex Season 3");

    t.step("Open Streams",
           "Large texture data is not kept in the RPAK. It goes into STARPAK files, which the game reads when needed. "
           "This saves memory.")
        .target("kit.section.Streams")
        .focus("repackage.panel.right")
        .action("Click \"Streams\".")
        .missing("Streams is near the bottom of Properties.")
        .open(RUN, LIST ";version=8;tab=properties;select=none;close=Streams")
        .on_state("repackage.streams_open")
        .press("kit.section.Streams");

    t.step("Main and High resolution",
           "\"Main\" is the STARPAK for large textures. \"High resolution\" is a second STARPAK for the largest "
           "texture sizes. The names follow the package name, so you normally do not edit them.")
        .target("repackage.streams.mandatory")
        .focus("repackage.streams.optional")
        .focus("repackage.panel.right")
        .missing("Main and High resolution are in Properties, inside Streams.")
        .open(RUN, LIST ";tab=properties;select=none;section=Streams");

    t.step("The RePackage program",
           "ReSource comes with the program that builds the package, so there is nothing to set up. If it is ever "
           "missing, a line named \"RePackage.exe is missing\" appears here and lets you choose it.")
        .target("repackage.package")
        .missing("The package settings are in Properties, under Package.")
        .open(RUN, LIST ";tab=properties;select=none");

}

// ================================================================================================ 10. Manifest text
RSR_TUTORIAL("repackage.json", "repackage", "Read and edit the list as text",
             "The live text, editing it, and applying or reverting your changes.")
{
    t.examples("repackage");
    t.unsaved("repackage.unsaved");

    t.step("Open the live text",
           "\"Live\" shows the exact list RePackage will use. It updates when you change the package. You cannot type "
           "in it.")
        .target("kit.segmented.pk-tab")
        .focus("repackage.panel.right")
        .action("Click \"Advanced\".")
        .missing("Advanced is the second tab at the top of the right column.")
        .open(RUN, "open=" MANIFEST ";tab=properties;json=live;view=grid;folder=all;filter=;select=none")
        .on_state("repackage.manifest_tab")
        .press("kit.segment.pk-tab.Advanced");

    t.step("Find an asset in the text",
           "Select an asset to highlight its part of the list. \"_type\" is the asset type and \"_path\" is its name "
           "in the package.")
        .target("repackage.asset.tutorial_items")
        .focus("repackage.panel.list")
        .focus("repackage.panel.right")
        .action("Click an asset in the list.")
        .missing("The assets are in the middle of the page.")
        .open(RUN, LIST ";tab=manifest;json=live;folder=all;filter=;select=none")
        .on_state("repackage.selected")
        .press("repackage.asset.tutorial_items");

    t.step("When there is no preview",
           "If the package has problems, this area asks you to resolve them first. Go back to \"Properties\" to read "
           "the list of problems.")
        .target("repackage.json.live")
        .focus("repackage.panel.right")
        .missing("The text is in the Advanced tab in the right column.")
        .open(RUN, LIST ";tab=manifest;json=live");

    t.step("Switch to Edit",
           "\"Edit\" lets you change the list as text. You edit a copy, so the package does not change while you "
           "type.")
        .target("kit.segmented.pk-json-mode")
        .focus("repackage.panel.right")
        .action("Click \"Edit\".")
        .missing("Live and Edit are at the top right of the right column, in the Advanced tab.")
        .open(RUN, LIST ";tab=manifest;json=live")
        .on_state("repackage.json_edit")
        .press("kit.segment.pk-json-mode.Edit");

    t.step("Change the name in the text",
           "The package name is near the top, after \"name\". Keep the quotation marks and commas, because the "
           "text does not work without them.")
        .target("repackage.json.editor")
        .focus("repackage.panel.right")
        .action("Change my_first_pak after \"name\" to my_second_pak.")
        .missing("The text box is in the Advanced tab when Edit is on.")
        .open(RUN, LIST ";tab=manifest;json=edit;watch_text=my_second_pak")
        .on_state("repackage.json_as_asked")
        .wait_state("repackage.idle")
        .request(RUN, "json_name=my_second_pak");

    t.step("Revert or apply",
           "\"Revert\" discards your text changes. \"Apply\" loads your text as the current package. If the text is "
           "not a valid list, you see a message and the package stays as it was.")
        .target("repackage.json.revert")
        .focus("kit.button.Apply")
        .focus("repackage.panel.right")
        .action("Click \"Revert\".")
        .missing("Both buttons are under the text box when Edit is on.")
        .open(RUN, LIST ";tab=manifest;json=edit")
        .on_state("repackage.json_reverted")
        .press("repackage.json.revert");

    t.step("Save from here",
           "The save icon beside \"Live\" and \"Edit\" saves the list as a file. The tutorial \"Save and open lists\" "
           "explains saving.")
        .target("kit.icon_button.save-as")
        .focus("repackage.panel.right")
        .missing("The icon is at the top right of the right column, in the Advanced tab.")
        .open(RUN, LIST ";tab=manifest;json=live");
}

// ================================================================================================ 11. Save and open
RSR_TUTORIAL("repackage.save", "repackage", "Save and open lists",
             "Keep a package list for later, start a new one and open a saved one.")
{
    t.examples("repackage");
    t.unsaved("repackage.unsaved");

    t.step("Why save a list",
           "A saved list lets you build the same package again later. It holds the list and the settings but not the "
           "asset files, so keep those too.")
        .target("kit.header_menu.Package")
        .focus("repackage.header")
        .missing("Package is the first menu in the bar at the top of the page.")
        .open(RUN, "open=" MANIFEST ";tab=properties;view=grid;folder=all;filter=;select=none");

    t.step("Open the Package menu",
           "These commands also have shortcuts. \"New list\" is Ctrl+N, \"Open list...\" is Ctrl+O and \"Save "
           "list...\" is Ctrl+S.")
        .target("kit.header_menu.Package")
        .focus("repackage.header")
        .action("Click \"Package\".")
        .missing("Package is the first menu in the bar at the top of the page.")
        .open(RUN, LIST)
        .on_state("repackage.manifest_menu_opened")
        .press("kit.header_menu.Package");

    t.step("Save the list",
           "A Windows window asks for a name and a folder. RePackage does not save a list that still has problems. The "
           "tutorial never saves for you.")
        .target("kit.header_menu.Package")
        .focus("repackage.menu.save")
        .focus("repackage.header")
        .action("Choose \"Save list...\" in the \"Package\" menu, or press Skip step.")
        .missing("Save list... is in the Package menu at the top of the page.")
        .open(RUN, LIST)
        .on_state("repackage.saved");

    t.step("Start a new list",
           "\"New list\" clears the current list. RePackage asks first when the list has unsaved changes. Here it only "
           "clears the example list. Your own list is kept aside.")
        .target("kit.header_menu.Package")
        .focus("repackage.menu.new")
        .focus("repackage.header")
        .focus("repackage.panel.centre")
        .action("Choose \"New list\" in the \"Package\" menu.")
        .missing("New list is in the Package menu at the top of the page.")
        .open(RUN, LIST)
        .on_state("repackage.list_empty")
        .wait_state("repackage.idle")
        .request(RUN, "new");

    t.step("Open the example list",
           "\"Open list\" loads a saved list. The example file tutorial_manifest.json lists 3 example assets.")
        .target("kit.empty_state.pk-empty")
        .focus("repackage.panel.centre")
        .focus("repackage.header")
        .action("Click \"Do it for me\", or click \"Open list\" and pick the file below.")
        .path(MANIFEST)
        .missing("Open list is in the middle of the page while the list is empty, and in the Package menu.")
        .open(RUN, "empty;expect=" MANIFEST)
        .on_state("repackage.example_list")
        .wait_state("repackage.idle")
        .request(RUN, "open=" MANIFEST);

    t.step("The list is back",
           "The name, game, folders and assets all come from the list. RePackage looks for the files in the asset "
           "folder named there, so keep them in that folder.")
        .target("repackage.package")
        .focus("repackage.panel.centre")
        .focus("repackage.panel.right")
        .missing("The package settings are in Properties, under Package.")
        .open(RUN, LIST ";tab=properties;select=none");
}

// ================================================================================================ 11b. Change an RPAK
RSR_TUTORIAL("repackage.change", "repackage", "Change an RPAK you already have",
             "Put assets into a finished RPAK or take them out, and choose how to save it.")
{
    t.examples("repackage");
    t.unsaved("repackage.unsaved");

    t.step("No need to build everything again",
           "RePackage can put the assets of your list into an RPAK that is already built, or take assets out of it. An "
           "asset with the same path is replaced. Everything else in the RPAK stays.")
        .target("kit.header_menu.Change an RPAK")
        .focus("repackage.header")
        .missing("Change an RPAK is in the bar at the top of the page, beside Assets.")
        .open(RUN, LIST);

    t.step("Put the list in, or take the selected out",
           "\"Put the list into an RPAK\" uses the whole list. \"Take the selected out of an RPAK\" uses only the "
           "assets you selected. Point at a grey line to read what it still needs.")
        .target("kit.header_menu.Change an RPAK")
        .focus("repackage.header")
        .missing("Change an RPAK is in the bar at the top of the page, beside Assets.")
        .open(RUN, LIST);

    t.step("Which way to save",
           "\"Save patched copy...\" is the safe choice. It writes the whole package into a folder you choose and "
           "leaves the original alone. \"Save next patch file...\" writes only what changed, as a small numbered file "
           "that the game loads on top of the original. Use it for the package folder of a mod. \"Overwrite original "
           "(with backup)...\" changes the file itself and keeps a backup beside it. Packages of the game are never "
           "overwritten.")
        .target("kit.header_menu.Change an RPAK")
        .focus("repackage.header")
        .missing("The 3 ways are behind both lines of the menu Change an RPAK.")
        .open(RUN, LIST);
}

// ================================================================================================ 12. Build
RSR_TUTORIAL("repackage.build", "repackage", "Build, log and output",
             "What a build needs, how to read its log and what to do with the files.")
{
    t.examples("repackage");
    t.unsaved("repackage.unsaved");

    t.step("Before you build",
           "\"Build RPAK\" needs a name, an output folder, at least 1 asset and no open problems. The button is grey "
           "while RePackage is busy or when RePackage.exe is missing.")
        .target("kit.header.primary")
        .focus("repackage.header")
        .missing("Build RPAK is at the right end of the bar at the top of the page.")
        .open(RUN, "open=" MANIFEST ";tab=properties;view=grid;folder=all;filter=;select=none");

    t.step("Open the build log",
           "The build log is at the bottom of \"Advanced\". Before the first build, it says \"No build yet\".")
        .target("repackage.log.toggle")
        .focus("repackage.panel.right")
        .action("Click \"Build log\".")
        .missing("Build log is at the bottom of the Advanced tab in the right column.")
        .open(RUN, LIST ";tab=manifest;json=live;log=closed")
        .on_state("repackage.log_open")
        .press("repackage.log.toggle");

    t.step("The status text",
           "This text shows what RePackage is doing or did last. It says \"Building RPAK\" during a build and "
           "\"Updating\" during other work. Green text that starts with \"Built\" means the build worked, and red "
           "text means something went wrong. With nothing to report it says \"Ready\". Click the text to open the "
           "build log, or Properties when something has to be resolved.")
        .target("kit.header.log")
        .focus("repackage.header")
        .focus("repackage.panel.right")
        .action("Click the status text.")
        .missing("The text is left of Build RPAK. It is hidden when the window is narrow.")
        .open(RUN, "open=" MANIFEST ";tab=properties;log=closed")
        .on_state("repackage.log_open")
        .press("kit.header.log");

    t.step("Build",
           "A build writes files to the \"Output\" folder, which is inside the tutorial folder here. A moving line "
           "above "
           "the list shows that RePackage is working. The tutorial never builds for you.")
        .target("kit.header.primary")
        .focus("repackage.header")
        .focus("repackage.panel.centre")
        .focus("repackage.panel.right")
        .action("Click \"Build RPAK\" or press Ctrl+B. Press Skip step if you do not want to write files.")
        .missing("Build RPAK is at the right end of the bar at the top of the page.")
        .open(RUN, LIST ";tab=manifest;log=open")
        .on_state("repackage.build_finished");

    t.step("If it worked",
           "You see \"RPAK built\". Click \"Show\" on that message, or \"Open output\", to go to the file. You get 1 "
           "RPAK, and also STARPAK files if some textures are large enough to need them.")
        .target("repackage.open_output")
        .focus("repackage.panel.centre")
        .focus("repackage.header")
        .missing("Open output is above the asset list, on the right.")
        .open(RUN, LIST);

    t.step("Open the folder from the menu",
           "\"Open output folder\" in the \"Package\" menu does the same as \"Open output\". If there is no folder "
           "yet, the status text says \"The output folder does not exist yet\". Build once, or choose another "
           "\"Output\" folder.")
        .target("kit.header_menu.Package")
        .focus("repackage.menu.open_output")
        .focus("repackage.header")
        .action("Choose \"Open output folder\" in the \"Package\" menu, or press Skip step.")
        .missing("Open output folder is in the Package menu at the top of the page.")
        .open(RUN, LIST)
        .on_click("repackage.menu.open_output");

    t.step("If it failed",
           "You see \"RPAK build failed\", and \"Properties\" names the asset and the reason. Fix that asset and "
           "build again. The full build log is at the bottom of \"Advanced\".")
        .target("repackage.log.text")
        .focus("repackage.panel.right")
        .missing("The build log is at the bottom of the Advanced tab in the right column.")
        .open(RUN, LIST ";tab=manifest;log=open");

    t.step("If the build does not start",
           "RePackage stops at once when a setting is missing, and the status text tells you which one. \"Enter the "
           "package name and choose the output folder in Properties.\" means \"Name\" or \"Output\" is empty. \"RePackage.exe is "
           "missing\" means the program that builds was not found.")
        .target("repackage.package")
        .focus("repackage.panel.right")
        .focus("repackage.header")
        .missing("Name, Output and RePackage are in Properties, under Package.")
        .open(RUN, LIST ";tab=properties;select=none");

    t.step("If something else fails",
           "\"Could not finish. Your list is unchanged.\" means nothing was lost, so you can try again. \"Could not "
           "start. Check Python in Settings\" means Python, which RePackage needs, was not found.")
        .target("repackage.log.text")
        .focus("repackage.header")
        .focus("repackage.panel.right")
        .missing("The build log is at the bottom of the Advanced tab in the right column.")
        .open(RUN, LIST ";tab=manifest;log=open");

    t.step("Building again",
           "When you build with the same name again, RePackage keeps the older files until the new build works. If "
           "the build fails, the older files are in the folder of that build, beside its log.")
        .target("kit.header.primary")
        .focus("repackage.header")
        .missing("Build RPAK is at the right end of the bar at the top of the page.")
        .open(RUN, LIST);

    t.step("Use the package",
           "Keep the RPAK and its STARPAK files together. RePackage does not install them into the game. Copy them "
           "yourself, and keep a backup of any game file you replace.")
        .target("repackage.package.output_file")
        .focus("repackage.package")
        .missing("The path is in Properties, just below Output.")
        .open(RUN, LIST ";tab=properties;select=none");
}

// ================================================================================================ 13. Work faster
RSR_TUTORIAL("repackage.faster", "repackage", "Work faster", "Shortcuts, command search, text size and the short guide.")
{
    t.examples("repackage");
    t.unsaved("repackage.unsaved");

    t.step("Keyboard shortcuts",
           "Ctrl+N starts a new list, Ctrl+O opens one, Ctrl+S saves and Ctrl+B builds. Ctrl+A selects all assets, "
           "Esc clears the selection and Del removes the selected assets from the list. The shortcuts work when you "
           "are not typing in a box.")
        .open(RUN, "open=" MANIFEST ";tab=properties;view=grid;folder=all;filter=;select=none")
        .sharp();

    t.step("Switch tabs with Tab", "The Tab key switches between \"Properties\" and \"Advanced\".")
        .target("kit.segmented.pk-tab")
        .focus("repackage.panel.right")
        .action("Click an empty part of the page, then press Tab.")
        .missing("The 2 tabs are at the top of the right column.")
        .open(RUN, LIST ";tab=properties")
        .on_state("repackage.manifest_tab")
        .press("kit.segment.pk-tab.Advanced");

    t.step("Command search",
           "Command search finds actions by name. Press F3 or Ctrl F to open it, then type part of a name. Its "
           "RePackage group has actions such as \"Build RPAK\", \"Find linked files\", \"Case view\" and \"Show build "
           "log\".")
        .open(RUN, LIST)
        .sharp();

    t.step("The package summary",
           "This label shows the package name and whether the list is saved. Rest the mouse on it for the number of "
           "assets and their total size.")
        .target("repackage.header.summary")
        .focus("repackage.header")
        .focus("repackage.panel.right")
        .action("Click the label to go to the package settings.")
        .missing("The label is in the bar at the top of the page, before the game switch.")
        .open(RUN, LIST ";tab=manifest")
        .on_state("repackage.properties_tab")
        .press("repackage.header.summary");

    t.step("Open Appearance", "\"Appearance\" holds the text size of this page. It stays closed until you open it.")
        .target("repackage.appearance")
        .focus("repackage.panel.right")
        .action("Click \"Appearance\".")
        .missing("Appearance is at the bottom of Properties.")
        .open(RUN, LIST ";tab=properties;select=none;close=pk-appearance")
        .on_state("repackage.appearance_open")
        .press("repackage.appearance");

    t.step("Choose a text size",
           "\"Text size\" has 3 choices: 15, 16 and 19. A bigger number gives bigger text. RePackage remembers your "
           "choice, "
           "but a size you pick during this tutorial is undone when it ends.")
        .target("repackage.text_size")
        .focus("repackage.panel.right")
        .action("Click the box beside \"Text size\" and look at the choices.")
        .missing("Text size is at the bottom of Properties, inside Appearance.")
        .open(RUN, LIST ";tab=properties;select=none;section=pk-appearance")
        .on_click()
        .press("repackage.text_size");

    t.step("Reset the text size", "\"Reset\" restores the normal size, which is 19.")
        .target("kit.button.Reset")
        .focus("repackage.text_size")
        .focus("repackage.panel.right")
        .action("Click \"Reset\".")
        .missing("Reset is beside Text size, at the bottom of Properties, inside Appearance.")
        .open(RUN, LIST ";tab=properties;select=none;section=pk-appearance")
        .on_click();

    t.step("The short guide",
           "\"RePackage guide\" opens a small window named \"REPACKAGE GUIDE\" with a 4-line reminder of the workflow. "
           "Click outside the window to close it.")
        .target("kit.header_menu.Package")
        .focus("repackage.guide")
        .focus("repackage.header")
        .action("Choose \"RePackage guide\" in the \"Package\" menu.")
        .missing("RePackage guide is in the Package menu at the top of the page.")
        .open(RUN, LIST)
        .on_state("repackage.guide_opened")
        .press("kit.header_menu.Package")
        .wait(0.6f)
        .press("repackage.menu.guide");

    t.step("Credits",
           "\"Credits\" opens a small window named \"CREDITS\". It lists the people and projects behind RePackage and "
           "says "
           "where to find the full license notices. Click outside the window to close it.")
        .target("kit.header_menu.Package")
        .focus("repackage.credits")
        .focus("repackage.header")
        .action("Choose \"Credits\" in the \"Package\" menu.")
        .missing("Credits is the last item in the Package menu at the top of the page.")
        .open(RUN, LIST)
        .on_state("repackage.credits_opened")
        .press("kit.header_menu.Package")
        .wait(0.6f)
        .press("repackage.menu.credits");
}

// ================================================================================================ lessons
RSR_TUTORIAL_LESSON("repackage.has_table", "Add the example table")
{
    t.step("Add the example table", "This part needs the example table tutorial_items.csv in the list.")
        .target("kit.button.Add files")
        .focus("repackage.panel.tree")
        .focus("repackage.panel.centre")
        .action("Click \"Do it for me\".")
        .path(ITEMS)
        .missing("Add files is at the top of the left column.")
        .open(RUN, "empty;expect=" MANIFEST)
        .on_state("repackage.has_table")
        .wait_state("repackage.idle")
        .request(RUN, "load=" ITEMS);
}

RSR_TUTORIAL_LESSON("repackage.has_textures", "Load the example list")
{
    t.step("Load the example list", "This part needs the example table and the 2 example textures in the list.")
        .target("kit.button.Add files")
        .focus("repackage.panel.tree")
        .focus("repackage.panel.centre")
        .action("Click \"Do it for me\".")
        .path(MANIFEST)
        .missing("Add files is at the top of the left column.")
        .open(RUN, "folder=all;filter=")
        .on_state("repackage.has_textures")
        .wait_state("repackage.idle")
        .request(RUN, LIST);
}
} // namespace
