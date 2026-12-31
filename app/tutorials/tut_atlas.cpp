// Atlas tutorials. Contract: research/tutorials/API.md. Ids and request handlers: modules/ReDesign/sheets/universal_atlas_ui.inl and
// modules/ReDesign/sheets/universal_atlas_panels.inl. Every tutorial works on its own temporary sheet, which the module opens on the first
// request and removes when the tutorial ends, so the user's sheets are never changed.
#include "foundation/ui_tutorial.hpp"

namespace
{
constexpr const char *kInBar = "This is in the bar at the top of the Sheets tab.";
constexpr const char *kInSecondBar = "This is in the second bar at the top of the Sheets tab, under the buttons.";
constexpr const char *kInFrames = "The frames list is on the left side of the Sheets tab.";
constexpr const char *kInCanvas = "The atlas canvas is in the middle of the Sheets tab. It needs a built preview.";
constexpr const char *kInPreview = "The preview pane is beside or below the atlas canvas.";
constexpr const char *kInFrameTab = "This is on the Frame tab on the right side. Select a frame to see it.";
constexpr const char *kInSheetTab = "This is on the Sheet tab on the right side. Scroll down if you cannot see it.";
constexpr const char *kInExportTab = "This is on the Save tab on the right side. Scroll down if you cannot see it.";
constexpr const char *kInPanel = "The command panel opens at the top of the right side of the Sheets tab.";
constexpr const char *kNeedIcons = "This step needs the example icons.";
constexpr const char *kNeedIconsBuilt = "This step needs the example icons and a built preview.";
constexpr const char *kNeedSpark = "This step needs the example spark frames.";
constexpr const char *kNeedSparkBuilt = "This step needs the example flipbook and a built preview.";

RSR_TUTORIAL("atlas.start", "atlas", "Start here: the Sheets tab of ReDesign", "See every part of the page and build a first sheet.")
{
    t.examples("atlas");

    t.step("What an atlas is",
           "A texture is an image the game draws on surfaces, menus or effects. An atlas is 1 large texture that holds "
           "many smaller images. The game finds each image by its rectangle: its position and size inside the atlas. "
           "This module builds the texture and the list of rectangles for you. More settings on the Sheets tab opens "
           "the controls these tutorials use.")
        .open("atlas.show", "all frame flipbook")
        .target("atlas.toolbar")
        .missing(kInBar)
        .sharp();

    t.step("2 kinds of atlas",
           "UI images are icons and menu pictures. A flipbook is a set of animation frames played one after another. "
           "Particles such as sparks, smoke and flashes use flipbooks. This button shows which kind the current sheet "
           "is.")
        .target("atlas.button.purpose")
        .focus("atlas.toolbar")
        .missing(kInBar);

    t.step("The empty page",
           "With no images loaded, the middle shows \"Put images on 1 sheet\". \"Add images\" lets you pick files. "
           "\"Add folder\" takes every supported image in a folder and its subfolders. You can also drop images or "
           "folders anywhere on this page.")
        .target("atlas.empty")
        .missing("The start page is in the middle. It is only shown while the sheet has no images.");

    t.step("Load the example icons",
           "This tour uses 6 small example icons. They go into a separate tutorial sheet, so your own work is not "
           "touched. The sheet is removed when the tutorial ends.")
        .target("atlas.empty")
        .action("Choose \"Do it for me\", or add the folder below yourself.")
        .path("atlas/icons")
        .missing("The start page is in the middle. It is only shown while the sheet has no images.")
        .on_state("atlas.has_icons")
        .wait_state("atlas.idle")
        .request("atlas.load", "atlas/icons");

    t.step("The frames list",
           "Every image you add appears here under \"FRAMES\". The module calls every image a frame, even an icon. "
           "Click a frame to select it.")
        .need("atlas.has_icons", kNeedIcons)
        .open("atlas.reveal", "icon_shield")
        .target("atlas.frame_card.icon_shield")
        .focus("atlas.frames")
        .action("Click icon_shield in the list.")
        .missing(kInFrames)
        .on_state("atlas.selection_changed")
        .wait_state("atlas.idle")
        .request("atlas.select", "icon_shield");

    t.step("The Frame tab",
           "The right side has 3 tabs, 1 for each icon in this strip. \"Frame\" describes the selected image: its "
           "picture, name, folder, tag and place in the order.")
        .need("atlas.has_icons", kNeedIcons)
        .open("atlas.show", "frame")
        .target("atlas.properties")
        .focus("atlas.tabs")
        .missing("The tabs are on the right side of the Sheets tab.");

    t.step("The Sheet tab",
           "A sheet is the atlas you are working on. The \"Sheet\" tab holds its name, texture profile, size and "
           "other settings.")
        .target("atlas.tabs")
        .focus("atlas.properties")
        .action("Click the second icon in the strip. Its tooltip says Sheet.")
        .missing("The tabs are on the right side of the Sheets tab.")
        .on_state("atlas.sheet_tab_open")
        .wait_state("atlas.idle")
        .request("atlas.show", "sheet");

    t.step("The Save tab",
           "This is the last step. It writes the finished atlas to a folder. Nothing is written until you click Save "
           "sheet.")
        .target("atlas.tabs")
        .focus("atlas.properties")
        .action("Click the third icon in the strip. Its tooltip says Save.")
        .missing("The tabs are on the right side of the Sheets tab.")
        .on_state("atlas.export_tab_open")
        .wait_state("atlas.idle")
        .request("atlas.show", "export");

    t.step("Build a preview",
           "\"Build preview\" packs your images into 1 sheet in memory. It only reads your images and writes no files, "
           "so you can use it as often as you like.")
        .need("atlas.has_icons", kNeedIcons)
        .target("atlas.build")
        .focus("atlas.canvas")
        .action("Click \"Build preview\".")
        .missing(kInBar)
        .on_state("atlas.built");

    t.step("The atlas canvas",
           "The area labelled \"Sheet\" shows the packed sheet, with a separate place for each icon. Move the mouse "
           "over an icon to read its name, size and position.")
        .need("atlas.icons_ready", kNeedIconsBuilt)
        .target("atlas.canvas")
        .missing(kInCanvas);

    t.step("The preview pane",
           "This pane has 2 views. \"Flipbook\" plays the frames in order. \"Inspector\" shows 1 image close up, down "
           "to single pixels.")
        .need("atlas.icons_ready", kNeedIconsBuilt)
        .open("atlas.show", "flipbook")
        .target("kit.segmented.mode")
        .focus("atlas.preview")
        .missing(kInPreview);

    t.step("The status",
           "This small label shows the state of the sheet, for example \"Not built\", \"Packing\", \"Ready\", "
           "\"Changed\" or \"Failed\". Click it to open the \"Log\" with the full message.")
        .open("atlas.show", "none")
        .target("atlas.status")
        .focus("atlas.properties")
        .action("Click the status label.")
        .missing(kInBar)
        .on_state("atlas.log_open")
        .press("atlas.status");

    t.step("Command panels",
           "The log and the lists behind \"Images\", \"Pack\" and \"View\" open here, at the top of the right side, so "
           "they never cover your work. Close them with the close button or the Escape key.")
        .open("atlas.show", "log")
        .target("kit.icon_button.close-panel")
        .focus("atlas.panel")
        .action("Click the close button of the panel.")
        .missing(kInPanel)
        .on_state("atlas.panel_closed")
        .wait_state("atlas.idle")
        .request("atlas.show", "none");

    t.step("The usual order",
           "Add images, choose the texture profile, build the preview, check it, then save the sheet. The next "
           "tutorials cover these steps 1 at a time.")
        .target("atlas.toolbar")
        .missing(kInBar)
        .sharp();
}

RSR_TUTORIAL("atlas.add", "atlas", "Add and remove images", "Which files work, how to add them and how to remove them.")
{
    t.examples("atlas");

    t.step("Which files work",
           "Atlas reads PNG, TGA, BMP, JPG, TIF, DDS and VTF files. PNG is the easiest choice, because it keeps "
           "transparency and loses no quality. DDS and VTF are texture formats used by games.")
        .open("atlas.show", "all frame flipbook")
        .target("atlas.empty")
        .missing("The start page is in the middle. It is only shown while the sheet has no images.");

    t.step("1 picture per file",
           "A file that holds several pictures, such as a TIF with many pages, is refused. Save each picture as its "
           "own file first.")
        .target("atlas.empty")
        .missing("The start page is in the middle. It is only shown while the sheet has no images.");

    t.step("The Add images button",
           "\"Add images\" opens a file window where you can select many files at once. Your files are only read, "
           "never moved or changed.")
        .target("atlas.frames.add")
        .focus("atlas.frames")
        .action("Click \"Add images\" and select the files in the folder below, or choose \"Do it for me\".")
        .path("atlas/icons")
        .missing("\"Add images\" is at the bottom of the frames list on the left.")
        .on_state("atlas.has_icons")
        .wait_state("atlas.idle")
        .request("atlas.load", "atlas/icons");

    t.step("Drag and drop",
           "You can also drag files or whole folders from Windows onto any part of this page. The page then shows "
           "\"Drop images or folders to add frames\". Subfolders are included. A file that is already in the sheet is "
           "not added twice.")
        .target("atlas.frames")
        .missing(kInFrames);

    t.step("The Images commands", "The \"Images\" button lists every command for your frames.")
        .open("atlas.show", "none")
        .target("atlas.button.images")
        .focus("atlas.properties")
        .action("Click \"Images\".")
        .missing(kInBar)
        .on_state("atlas.images_open")
        .press("atlas.button.images");

    t.step("What the list contains",
           "\"Add images...\" and \"Add folder...\" load more images. The other commands rename, group, remove and "
           "sort. \"Clear...\" empties the sheet after asking you to confirm. Grey commands need a selected frame "
           "first.")
        .open("atlas.show", "images")
        .target("atlas.panel")
        .missing(kInPanel);

    t.step("Select a frame to remove", "Commands work on the selected frame, which has a bright border.")
        .need("atlas.has_icons", kNeedIcons)
        .open("atlas.reveal", "icon_key")
        .target("atlas.frame_card.icon_key")
        .focus("atlas.frames")
        .action("Click icon_key in the frames list.")
        .missing(kInFrames)
        .on_state("atlas.selection_changed")
        .wait_state("atlas.idle")
        .request("atlas.select", "icon_key");

    t.step("Remove it",
           "\"Remove selected\" takes the frame out of the sheet. The Delete key does the same. The image file stays "
           "on your disk.")
        .need("atlas.has_icons", kNeedIcons)
        .open("atlas.show", "images")
        .target("atlas.images.remove")
        .focus("atlas.frames")
        .action("Click \"Remove selected\".")
        .missing(kInPanel)
        .on_state("atlas.frames_removed");

    t.step("Put it back",
           "There is no undo here, but you can add the file again. Files that are still in the sheet are skipped, so "
           "you can also add the whole folder.")
        .target("atlas.frames.add")
        .focus("atlas.frames")
        .action("Click \"Add images\" and pick the file below, or choose \"Do it for me\".")
        .path("atlas/icons/icon_key.png")
        .missing("\"Add images\" is at the bottom of the frames list on the left.")
        .on_state("atlas.frames_added")
        .wait_state("atlas.idle")
        .request("atlas.load", "atlas/icons");
}

RSR_TUTORIAL("atlas.first", "atlas", "Your first icon atlas", "Turn 6 separate pictures into a checked atlas, ready to "
                                                              "save.")
{
    t.examples("atlas");

    t.step("Add the icons", "Every atlas starts with images. Here are 6 small icons to practise with.")
        .open("atlas.show", "all sheet flipbook")
        .target("atlas.frames.add")
        .focus("atlas.frames")
        .action("Choose \"Do it for me\", or add the files in the folder below.")
        .path("atlas/icons")
        .missing("\"Add images\" is at the bottom of the frames list on the left.")
        .on_state("atlas.has_icons")
        .wait_state("atlas.idle")
        .request("atlas.load", "atlas/icons");

    t.step("Name the sheet",
           "\"Name\", under \"SHEET\", becomes the name of the files that are saved. It can have up to 64 letters, "
           "numbers, underscores and hyphens. A space becomes an underscore.")
        .open("atlas.show", "sheet")
        .target("atlas.sheet.name")
        .focus("atlas.properties")
        .action("Type a name such as my_icons.")
        .missing(kInSheetTab)
        .on_edit()
        .type("atlas.sheet.name", "my_icons");

    t.step("Choose the texture profile",
           "\"Texture profile\" decides which game files are written when you save. \"UI images\" is right for icons "
           "and menu pictures, and a new sheet starts with it.")
        .open("atlas.show", "sheet")
        .target("kit.segmented.purpose")
        .focus("atlas.properties")
        .missing(kInSheetTab);

    t.step("Leave the size on Automatic",
           "With \"Automatic\", the sheet starts at 64 x 64 pixels and doubles until everything fits. This is the "
           "right choice for most sheets.")
        .open("atlas.show", "sheet")
        .target("atlas.sheet.size")
        .focus("atlas.properties")
        .missing(kInSheetTab);

    t.step("Build", "The build reads your images, packs them and shows them on the canvas. No file is written.")
        .need("atlas.has_icons", kNeedIcons)
        .target("atlas.build")
        .focus("atlas.canvas")
        .action("Click \"Build preview\".")
        .missing(kInBar)
        .on_state("atlas.built");

    t.step("Check the result",
           "Every icon should be here, whole and sharp. The packer never turns, trims or resizes your images.")
        .need("atlas.icons_ready", kNeedIconsBuilt)
        .target("atlas.canvas.sheet")
        .focus("atlas.canvas")
        .missing(kInCanvas);

    t.step("Check the numbers",
           "Below the canvas you see the number of frames and the \"UV\" size of the selected icon. UV gives a "
           "position or size as a fraction of the sheet, from 0 to 1. Games use UV instead of pixels.")
        .need("atlas.icons_ready", kNeedIconsBuilt)
        .target("atlas.canvas.footer")
        .focus("atlas.canvas")
        .missing(kInCanvas);

    t.step("Check the names",
           "\"Image name\" is the name the game uses to find this image, so choose it with care. It starts as the "
           "file name without its extension.")
        .need("atlas.has_icons", kNeedIcons)
        .open("atlas.show", "frame")
        .target("atlas.frame.identity")
        .focus("atlas.properties")
        .missing(kInFrameTab);

    t.step("Change a name", "Only the name inside the atlas changes. Your file keeps its name.")
        .need("atlas.has_icons", kNeedIcons)
        .open("atlas.show", "frame")
        .target("atlas.frame.identity")
        .focus("atlas.properties")
        .action("Type a new name, for example menu_arrow.")
        .missing(kInFrameTab)
        .on_edit()
        .type("atlas.frame.identity", "menu_arrow");

    t.step("Changed means build again",
           "After a change, the status says \"Changed\" and the canvas is marked \"Settings changed\". The canvas "
           "still shows the last build, and saving stays locked until you build again.")
        .need("atlas.has_icons", kNeedIcons)
        .target("atlas.build")
        .focus("atlas.status")
        .action("Click \"Build preview\".")
        .missing(kInBar)
        .on_state("atlas.built");

    t.step("Ready to save",
           "The status says \"Ready\" and this button now says \"Save sheet\". It asks for a folder and then writes "
           "files, so leave it for now. A later tutorial shows what it writes.")
        .need("atlas.icons_ready", kNeedIconsBuilt)
        .target("kit.header.primary")
        .focus("atlas.status")
        .missing(kInBar);
}

RSR_TUTORIAL("atlas.canvas", "atlas", "Move around the atlas canvas", "Select, zoom, pan and switch the helper lines.")
{
    t.examples("atlas");

    t.step("Select on the canvas",
           "Click any icon on the canvas. It gets a bright outline and is also selected in the frames list.")
        .open("atlas.show", "all frame flipbook")
        .need("atlas.icons_ready", kNeedIconsBuilt)
        .target("atlas.canvas.sheet")
        .focus("atlas.frames")
        .action("Click an icon on the canvas.")
        .missing(kInCanvas)
        .on_state("atlas.selection_changed")
        .wait_state("atlas.idle")
        .request("atlas.select", "icon_shield");

    t.step("Select several",
           "Hold Ctrl and click to add or remove icons. Hold Shift and click to select every frame between 2 clicks, "
           "in list order.")
        .need("atlas.icons_ready", kNeedIconsBuilt)
        .target("atlas.canvas.sheet")
        .focus("atlas.frames")
        .action("Hold Ctrl and click a second icon.")
        .missing(kInCanvas)
        .on_state("atlas.several_selected")
        .wait_state("atlas.idle")
        .request("atlas.select", "icon_shield icon_star");

    t.step("Clear the selection",
           "While more than 1 frame is selected, this label shows how many. Click it to clear the selection.")
        .need("atlas.several_selected", "Select at least 2 icons first. Hold Ctrl and click them.")
        .target("atlas.frames.selected")
        .focus("atlas.frames")
        .action("Click the label that says how many are selected.")
        .missing("The label is above the frames list, beside the search box. It needs 2 or more selected frames.")
        .on_state("atlas.selection_cleared")
        .wait_state("atlas.idle")
        .request("atlas.clear_selection");

    t.step("Zoom", "Zoom in to see the sheet more closely. Small ruler marks appear around it.")
        .need("atlas.icons_ready", kNeedIconsBuilt)
        .target("atlas.canvas.sheet")
        .focus("atlas.zoom")
        .action("Hold Ctrl and turn the mouse wheel over the canvas.")
        .missing(kInCanvas)
        .on_state("atlas.canvas_zoomed")
        .set_float("atlas.zoom", 2.f);

    t.step("Pan", "Panning moves the sheet without changing the zoom.")
        .need("atlas.icons_ready", kNeedIconsBuilt)
        .target("atlas.canvas.sheet")
        .action("Hold the middle mouse button and drag.")
        .missing(kInCanvas)
        .on_state("atlas.canvas_panned")
        .wait_state("atlas.idle")
        .request("atlas.pan", "60 40");

    t.step("Fit again", "This label shows the zoom level. Click it to centre the sheet and return to 100%.")
        .target("atlas.zoom")
        .focus("atlas.canvas")
        .action("Click the zoom label.")
        .missing(kInSecondBar)
        .on_state("atlas.canvas_fitted")
        .wait_state("atlas.idle")
        .request("atlas.fit");

    t.step("Checkerboard",
           "\"Checkerboard\" draws a dark pattern behind the sheet, so you can see which parts are transparent. It "
           "only affects the view and is never saved.")
        .target("kit.icon_toggle.checker")
        .focus("atlas.canvas")
        .action("Click the grid button to turn the pattern off.")
        .missing(kInSecondBar)
        .on_click()
        .set_bool("kit.icon_toggle.checker", false);

    t.step("Image bounds",
           "\"Image bounds\" draws a thin line around every image. This helps when images have large transparent areas.")
        .target("kit.icon_toggle.bounds")
        .focus("atlas.canvas")
        .action("Click the button to turn the lines off.")
        .missing(kInSecondBar)
        .on_click()
        .set_bool("kit.icon_toggle.bounds", false);

    t.step("Padding and extrude overlay",
           "This shows the space reserved around each image. The tutorial about padding explains why it is needed. "
           "Zoom in if you cannot see the lines.")
        .target("kit.icon_toggle.padov")
        .focus("atlas.canvas")
        .action("Click the button to turn the overlay off.")
        .missing(kInSecondBar)
        .on_click()
        .set_bool("kit.icon_toggle.padov", false);

    t.step("The same switches in a list",
           "\"View\" lists these switches by name, plus \"Flipbook\", \"Texture inspector\" and \"Zoom to fit\".")
        .open("atlas.show", "none")
        .target("atlas.button.view")
        .focus("atlas.properties")
        .action("Click \"View\".")
        .missing(kInBar)
        .on_state("atlas.view_open")
        .press("atlas.button.view");

    t.step("Look closer", "Double-click an icon to open it in the texture inspector, where you can see single pixels.")
        .need("atlas.icons_ready", kNeedIconsBuilt)
        .open("atlas.show", "flipbook")
        .target("atlas.canvas.sheet")
        .focus("atlas.preview")
        .action("Double-click an icon on the canvas.")
        .missing(kInCanvas)
        .on_state("atlas.inspector_shown")
        .wait_state("atlas.idle")
        .request("atlas.show", "inspector");

    t.step("More room", "Ctrl+Space hides the side panes and gives the canvas the full width.")
        .target("atlas.canvas")
        .action("Press Ctrl+Space.")
        .missing(kInCanvas)
        .sharp()
        .on_state("atlas.maximized")
        .wait_state("atlas.idle")
        .request("atlas.maximize", "on");

    t.step("Bring the panes back", "The same keys show the side panes again.")
        .target("atlas.canvas")
        .action("Press Ctrl+Space again.")
        .missing(kInCanvas)
        .sharp()
        .on_state("atlas.panes_visible")
        .wait_state("atlas.idle")
        .request("atlas.maximize", "off");

    t.step("Resize the panes",
           "Thin bars separate the frames list, the canvas, the preview and the right side. Drag a bar to give 1 side "
           "more room.")
        .target("pane.atlas.frames")
        .focus("atlas.frames")
        .focus("atlas.canvas")
        .missing("The bar is at the right edge of the frames list. It is hidden while the canvas uses the full width.");
}

RSR_TUTORIAL("atlas.organise", "atlas", "Name, group and tag many images", "Use folders, tags, search and renaming on many "
                                                                           "images at once.")
{
    t.examples("atlas");

    t.step("Load both example sets", "This tutorial needs a longer list: 6 icons and 8 frames of a spark.")
        .open("atlas.show", "all frame flipbook")
        .target("atlas.frames")
        .action("Choose \"Do it for me\" to load them.")
        .missing(kInFrames)
        .on_state("atlas.has_icons_and_spark")
        .wait_state("atlas.idle")
        .request("atlas.load", "atlas/icons")
        .request("atlas.load", "atlas/spark");

    t.step("Automatic folders",
           "Files with a number at the end, such as spark_00 and spark_01, are put together in a folder marked \"auto "
           "grouped\". Everything else goes to \"unsorted\".")
        .need("atlas.has_icons_and_spark", "This step needs the example icons and spark frames.")
        .target("atlas.frames")
        .missing(kInFrames);

    t.step("Open and close a folder", "The number on the right of the row shows how many frames the folder holds.")
        .need("atlas.has_spark", kNeedSpark)
        .target("atlas.folder_row.spark")
        .focus("atlas.frames")
        .action("Click the spark row to close or open it.")
        .missing(kInFrames)
        .on_state("atlas.folder_toggled")
        .wait_state("atlas.idle")
        .request("atlas.fold", "spark");

    t.step("The coloured dot",
           "Amber means that some frames in the folder are not in the current preview. Green means that all of them are.")
        .need("atlas.has_spark", kNeedSpark)
        .target("atlas.folder_row.spark")
        .focus("atlas.frames")
        .missing(kInFrames);

    t.step("Find by name", "The search box limits the list to frames whose name contains your text.")
        .target("kit.search.##atlas-filter")
        .focus("atlas.frames")
        .action("Type star.")
        .missing("The search box is at the top of the frames list on the left.")
        .on_state("atlas.search_active")
        .type("kit.search.##atlas-filter", "star");

    t.step("Show everything again", "When the box is empty, all frames are shown.")
        .target("kit.search.##atlas-filter")
        .focus("atlas.frames")
        .action("Clear the text in the box.")
        .missing("The search box is at the top of the frames list on the left.")
        .on_state("atlas.search_empty")
        .type("kit.search.##atlas-filter", "");

    t.step("Select 2 icons", "You can put several frames into a folder at once. Select them first.")
        .need("atlas.has_icons", kNeedIcons)
        .open("atlas.reveal", "icon_heart")
        .target("atlas.frame_card.icon_heart")
        .focus("atlas.frames")
        .action("Click icon_heart, then hold Ctrl and click icon_shield.")
        .missing(kInFrames)
        .on_state("atlas.several_selected")
        .wait_state("atlas.idle")
        .request("atlas.select", "icon_heart icon_shield");

    t.step("Group them", "\"Group selected\" asks for a folder name.")
        .need("atlas.several_selected", "Select at least 2 frames first. Hold Ctrl and click them.")
        .open("atlas.show", "images")
        .target("atlas.images.group")
        .focus("atlas.panel")
        .action("Click \"Group selected\".")
        .missing(kInPanel)
        .on_state("atlas.group_open")
        .press("atlas.images.group");

    t.step("Name the folder",
           "The panel \"GROUP INTO FOLDER\" asks for a name. Folders only organise your list. They do not change the "
           "packed sheet or the names in the game.")
        .need("atlas.group_open", "Select frames and choose \"Group selected\" in the \"Images\" commands first.")
        .target("atlas.group.name")
        .focus("atlas.panel")
        .action("Type health, then click \"Group\".")
        .missing(kInPanel)
        .on_state("atlas.folder_changed")
        .type("atlas.group.name", "health")
        .wait_state("atlas.idle")
        .request("atlas.confirm", "group");

    t.step("Drag into a folder", "You can also drag a frame and drop it on a folder row.")
        .need("atlas.has_icons", kNeedIcons)
        .open("atlas.reveal", "icon_star")
        .target("atlas.frame_card.icon_star")
        .focus("atlas.frames")
        .action("Drag icon_star onto the row of your new folder.")
        .missing(kInFrames)
        .on_state("atlas.folder_changed")
        .wait_state("atlas.idle")
        .request("atlas.folder", "icon_star health");

    t.step("The Folder field",
           "\"Folder\" does the same from a list. \"Auto\" returns to automatic grouping and \"New folder...\" makes a "
           "new one.")
        .need("atlas.has_icons", kNeedIcons)
        .open("atlas.show", "frame")
        .target("atlas.frame.folder")
        .focus("atlas.properties")
        .action("Click the button beside \"Folder\".")
        .missing(kInFrameTab)
        .on_state("atlas.folder_list_open")
        .press("atlas.frame.folder");

    t.step("Tags",
           "A tag is a coloured mark for your own use, for example red for frames that need work. It is not saved.")
        .need("atlas.has_icons", kNeedIcons)
        .open("atlas.show", "frame")
        .target("atlas.frame.tag")
        .focus("atlas.properties")
        .action("Click the label beside \"Tag\".")
        .missing(kInFrameTab)
        .on_state("atlas.tag_list_open")
        .press("atlas.frame.tag");

    t.step("Pick a colour",
           "If several frames are selected, all of them get the colour. The mark appears in the corner of each frame.")
        .need("atlas.has_icons", kNeedIcons)
        .open("atlas.show", "frame tags")
        .target("atlas.frame.tag_colours")
        .focus("atlas.frames")
        .action("Click the red dot.")
        .missing(kInFrameTab)
        .on_state("atlas.tag_changed")
        .wait_state("atlas.idle")
        .request("atlas.tag", "Red");

    t.step("Filter by tag", "The filter shows only frames with the colours you tick.")
        .open("atlas.show", "nofilters")
        .target("kit.icon_button.filter")
        .focus("atlas.frames")
        .action("Click the filter button beside \"FRAMES\".")
        .missing("The filter button is at the top of the frames list on the left.")
        .on_state("atlas.filters_open")
        .wait_state("atlas.idle")
        .request("atlas.show", "filters");

    t.step("Show 1 colour", "Tick more colours to combine them. \"Untagged\" shows frames without a tag.")
        .open("atlas.show", "filters")
        .target("atlas.filter_tag.Red")
        .focus("atlas.frames")
        .action("Tick \"Red\".")
        .missing("The colours are under \"TAGS\" at the top of the frames list.")
        .on_state("atlas.tag_filter_on")
        .press("atlas.filter_tag.Red");

    t.step("End the filter",
           "A hidden frame is still part of the sheet, so the filter never changes what is built.")
        .open("atlas.show", "filters")
        .target("atlas.filter_show_all")
        .focus("atlas.frames")
        .action("Click \"Show all tags\".")
        .missing("\"Show all tags\" is under the colours. It is only shown while a colour is ticked.")
        .on_state("atlas.tag_filter_off")
        .press("atlas.filter_show_all");

    t.step("Select a range of frames", "You can rename many frames at once. Shift selects everything between 2 "
                                           "clicks.")
        .need("atlas.has_spark", kNeedSpark)
        .open("atlas.reveal", "spark_00")
        .target("atlas.frame_card.spark_00")
        .focus("atlas.frames")
        .action("Click spark_00, then hold Shift and click spark_07.")
        .missing(kInFrames)
        .on_state("atlas.several_selected")
        .wait_state("atlas.idle")
        .request("atlas.select_range", "spark_00 spark_07");

    t.step("Open Rename", "F2 opens the rename box on the right. With 1 frame selected, it renames only that one.")
        .need("atlas.several_selected", "Select at least 2 frames first. Hold Shift and click them.")
        .open("atlas.show", "images")
        .target("atlas.images.rename")
        .focus("atlas.panel")
        .action("Press F2, or click \"Rename selected\".")
        .missing(kInPanel)
        .on_state("atlas.rename_open")
        .press("atlas.images.rename");

    t.step("Give a new base name",
           "Every frame gets this name followed by a number. \"Start at\" sets the first number, and the line below "
           "shows the result.")
        .need("atlas.rename_open", "Select frames and press F2 first.")
        .target("atlas.rename.name")
        .focus("atlas.panel")
        .action("Type flash.")
        .missing(kInPanel)
        .on_edit()
        .type("atlas.rename.name", "flash");

    t.step("Confirm",
           "Your files on disk keep their names. The preview needs a new build, because the names are part of the atlas.")
        .need("atlas.rename_open", "Select frames and press F2 first.")
        .target("kit.button.Rename")
        .focus("atlas.frames")
        .action("Click \"Rename\".")
        .missing(kInPanel)
        .on_state("atlas.renamed")
        .wait_state("atlas.idle")
        .request("atlas.confirm", "rename");
}

RSR_TUTORIAL("atlas.order", "atlas", "Put frames in the right order", "Drag frames, type a position or sort by name.")
{
    t.examples("atlas");

    t.step("Why order matters",
           "A flipbook plays its frames in list order. If the order is wrong, the animation jumps.")
        .open("atlas.show", "all frame flipbook")
        .need("atlas.spark_ready", kNeedSparkBuilt)
        .target("atlas.frames")
        .missing(kInFrames);

    t.step("Drag a frame",
           "A dragged frame is placed in front of the frame you drop it on. If several frames are selected, they move "
           "together.")
        .need("atlas.has_spark", kNeedSpark)
        .open("atlas.reveal", "spark_07")
        .target("atlas.frame_card.spark_07")
        .focus("atlas.frames")
        .action("Drag spark_07 onto spark_00.")
        .missing(kInFrames)
        .on_state("atlas.order_changed")
        .wait_state("atlas.idle")
        .request("atlas.move_before", "spark_07 spark_00");

    t.step("Drag on the canvas",
           "The label \"Drag frames to reorder\" is a reminder that you can also drag on the canvas. The packed "
           "picture changes only after the next build.")
        .need("atlas.has_spark", kNeedSpark)
        .target("atlas.canvas")
        .missing(kInCanvas);

    t.step("Type the position", "\"Order\" shows the position of the selected frame. The first position is 1.")
        .need("atlas.has_spark", kNeedSpark)
        .open("atlas.show", "frame")
        .target("atlas.frame.order")
        .focus("atlas.frames")
        .action("Type 8 to send this frame to the end.")
        .missing(kInFrameTab)
        .on_state("atlas.order_changed")
        .wait_state("atlas.idle")
        .request("atlas.move_last", "spark_07");

    t.step("Sort by name",
           "This button sorts all frames by name. Give the numbers in your file names leading zeros, such as 02 and "
           "10. Without them, 10 comes before 2.")
        .need("atlas.has_spark", kNeedSpark)
        .target("kit.icon_button.order")
        .focus("atlas.frames")
        .action("Click the sort button beside the filter button.")
        .missing("The sort button is at the top of the frames list on the left.")
        .on_state("atlas.sorted")
        .wait_state("atlas.idle")
        .request("atlas.sort");

    t.step("Build again", "Build again to apply the new order.")
        .need("atlas.has_spark", kNeedSpark)
        .target("atlas.build")
        .focus("atlas.canvas")
        .action("Click \"Build preview\".")
        .missing(kInBar)
        .on_state("atlas.built");
}

RSR_TUTORIAL("atlas.edges", "atlas", "Padding, extrude and sRGB", "Keep neighbouring images from leaking into each other.")
{
    t.examples("atlas");

    t.step("Why images need space",
           "The graphics card blends neighbouring pixels when it draws a texture larger or smaller. If 2 images touch, "
           "the colour of one can leak into the edge of the other. This is called bleeding.")
        .open("atlas.show", "all sheet flipbook")
        .need("atlas.icons_ready", kNeedIconsBuilt)
        .target("atlas.canvas")
        .missing(kInCanvas);

    t.step("Padding", "\"Padding\" is the space, in pixels, kept free on every side of each image.")
        .target("atlas.padding")
        .action("Drag left or right on the number, or double-click it and type 8.")
        .missing(kInSecondBar)
        .on_edit()
        .set_int("atlas.padding", 8);

    t.step("Extrude",
           "\"Extrude\" fills part of that space with copies of the outermost pixels of the image, so blending at the "
           "edge finds the same colour. It can never be larger than the padding.")
        .target("atlas.extrude")
        .focus("atlas.padding")
        .action("Set this number to 8 as well.")
        .missing(kInSecondBar)
        .on_edit()
        .set_int("atlas.extrude", 8);

    t.step("Build with the new values", "The next build applies the new padding and extrude.")
        .need("atlas.has_icons", kNeedIcons)
        .target("atlas.build")
        .focus("atlas.canvas")
        .action("Click \"Build preview\".")
        .missing(kInBar)
        .on_state("atlas.built");

    t.step("Read the overlay",
           "When you zoom in, a grey line marks the edge of the padding and a coloured line shows how far the extrude "
           "reaches. Where an icon touches its own border, its edge colour is repeated outside it.")
        .need("atlas.icons_ready", kNeedIconsBuilt)
        .target("atlas.canvas.sheet")
        .focus("kit.icon_toggle.padov")
        .missing(kInCanvas)
        .set_bool("kit.icon_toggle.padov", true)
        .set_float("atlas.zoom", 3.f)
        .demo();

    t.step("Which values to use",
           "A new sheet starts with 4 for both. More padding is safer for images that are shown much smaller, but it "
           "takes up space on the sheet.")
        .target("atlas.padding")
        .focus("atlas.extrude")
        .missing(kInSecondBar);

    t.step("sRGB",
           "\"Uncompressed (sRGB)\" marks the texture as colours stored for a screen, which are converted to linear "
           "values when the texture is read. Keep it on for pictures and icons. Turn it off, which means linear, for "
           "textures that hold data instead of colours, such as masks.")
        .target("atlas.srgb")
        .missing(kInSecondBar);
}

RSR_TUTORIAL("atlas.size", "atlas", "Sheet size and efficiency", "Use automatic, fixed and custom sizes, and waste "
                                                                 "less space.")
{
    t.examples("atlas");

    t.step("Efficiency",
           "\"Efficiency\" is the share of the sheet filled by your images. The rest is empty but still uses memory in "
           "the game. The example icons fill about 29% of a 256 x 256 sheet.")
        .open("atlas.show", "all sheet flipbook")
        .need("atlas.icons_ready", kNeedIconsBuilt)
        .target("atlas.efficiency")
        .focus("atlas.canvas")
        .missing(kInSecondBar);

    t.step("The size button", "This button shows the current size. \"Auto\" means that the module chose it.")
        .open("atlas.show", "none")
        .target("atlas.button.size")
        .focus("atlas.properties")
        .action("Click the size button.")
        .missing(kInBar)
        .on_state("atlas.size_open")
        .press("atlas.button.size");

    t.step("Fixed sizes",
           "You can set a fixed square size here. If the images do not fit, the build stops and tells you. \"Custom "
           "and maximum...\" opens the full settings.")
        .open("atlas.show", "size")
        .target("atlas.panel")
        .missing(kInPanel);

    t.step("Sheet size", "The \"Sheet\" tab has the same choice. Click the button to see all sizes.")
        .open("atlas.show", "sheet")
        .target("atlas.sheet.size")
        .focus("atlas.properties")
        .action("Click the button beside \"Sheet size\".")
        .missing(kInSheetTab)
        .on_state("atlas.size_list_open")
        .press("atlas.sheet.size");

    t.step("Maximum",
           "\"Maximum\" is the largest size \"Automatic\" may grow to. The upper limit is 16384, the largest texture "
           "the graphics system accepts. Lower it if you want the build to stop instead of making a very large sheet.")
        .open("atlas.show", "sheet")
        .target("atlas.sheet.maximum")
        .focus("atlas.properties")
        .missing(kInSheetTab);

    t.step("Use a rectangle", "A sheet does not have to be square.")
        .open("atlas.show", "sheet")
        .target("atlas.sheet.custom")
        .focus("atlas.properties")
        .action("Tick \"Custom width and height\".")
        .missing(kInSheetTab)
        .on_state("atlas.custom_on")
        .set_bool("atlas.sheet.custom", true);

    t.step("Type width and height", "\"Width, height\" takes 2 numbers in pixels. 256 x 128 is half the area of the "
                                    "previous sheet.")
        .need("atlas.custom_on", "Tick \"Custom width and height\" on the \"Sheet\" tab first.")
        .open("atlas.show", "sheet")
        .target("atlas.sheet.custom_size")
        .focus("atlas.properties")
        .action("Enter 256 and 128.")
        .missing(kInSheetTab)
        .on_edit()
        .wait_state("atlas.idle")
        .request("atlas.custom_size", "256 128");

    t.step("Build and compare", "Watch \"Efficiency\" while you build.")
        .need("atlas.has_icons", kNeedIcons)
        .target("atlas.build")
        .focus("atlas.efficiency")
        .action("Click \"Build preview\".")
        .missing(kInBar)
        .on_state("atlas.built");

    t.step("Better use of space",
           "The same icons now fill about 57% of the sheet. A custom size never grows by itself. If you add images "
           "later, you may have to enter a larger one.")
        .need("atlas.icons_ready", kNeedIconsBuilt)
        .target("atlas.efficiency")
        .focus("atlas.canvas")
        .missing(kInSecondBar);

    t.step("Back to automatic", "Without the tick, the module chooses the size again.")
        .open("atlas.show", "sheet")
        .target("atlas.sheet.custom")
        .focus("atlas.properties")
        .action("Untick \"Custom width and height\".")
        .missing(kInSheetTab)
        .on_state("atlas.custom_off")
        .set_bool("atlas.sheet.custom", false);
}

RSR_TUTORIAL("atlas.flipbook", "atlas", "Make a particle flipbook", "Turn 8 pictures into an animation and set its "
                                                                    "speed and looping.")
{
    t.examples("atlas");

    t.step("What a flipbook is",
           "Like the corner of a paper flipbook, it shows frames in quick succession so that they look like movement. "
           "Particles in the game use this for sparks, fire and smoke.")
        .open("atlas.show", "all frame flipbook")
        .target("atlas.preview")
        .missing(kInPreview);

    t.step("Load the frames", "The example has 8 frames of a spark that grows and fades.")
        .target("atlas.frames.add")
        .focus("atlas.frames")
        .action("Choose \"Do it for me\", or add the files in the folder below.")
        .path("atlas/spark")
        .missing("\"Add images\" is at the bottom of the frames list on the left.")
        .on_state("atlas.has_spark")
        .wait_state("atlas.idle")
        .request("atlas.load", "atlas/spark");

    t.step("Open the texture profile", "The texture profile tells the module what kind of atlas to make.")
        .open("atlas.show", "none")
        .target("atlas.button.purpose")
        .focus("atlas.properties")
        .action("Click the texture profile button.")
        .missing(kInBar)
        .on_state("atlas.purpose_open")
        .press("atlas.button.purpose");

    t.step("Choose Flipbook", "This choice adds settings for time and looping.")
        .open("atlas.show", "purpose")
        .target("atlas.purpose.flipbook")
        .focus("atlas.panel")
        .action("Click \"Flipbook\".")
        .missing(kInPanel)
        .on_state("atlas.is_flipbook")
        .press("atlas.purpose.flipbook");

    t.step("The rules",
           "All frames of a flipbook must have the same width and height, and 1 flipbook holds at most 256 frames. If "
           "your frames differ in size, place them on canvases of equal size in an image editor first.")
        .target("atlas.frames")
        .missing(kInFrames);

    t.step("Build", "This packs the frames. You can play them afterwards.")
        .need("atlas.has_spark", kNeedSpark)
        .target("atlas.build")
        .focus("atlas.canvas")
        .action("Click \"Build preview\".")
        .missing(kInBar)
        .on_state("atlas.built");

    t.step("Play", "Click this button or press Shift+Space to play the flipbook.")
        .need("atlas.spark_ready", kNeedSparkBuilt)
        .open("atlas.show", "flipbook")
        .target("kit.icon_button.play")
        .focus("atlas.preview")
        .action("Click the play button.")
        .missing(kInPreview)
        .on_state("atlas.playing")
        .wait_state("atlas.idle")
        .request("atlas.play");

    t.step("Speed",
           "The letters fps mean frames per second. A higher number makes the animation look smoother and end sooner.")
        .need("atlas.spark_ready", kNeedSparkBuilt)
        .open("atlas.show", "flipbook")
        .target("kit.segmented.fps")
        .focus("atlas.preview")
        .action("Click \"24 fps\".")
        .missing(kInPreview)
        .on_state("atlas.duration_changed")
        .wait_state("atlas.idle")
        .request("atlas.fps", "24");

    t.step("Exact time",
           "\"Duration\" under \"SEQUENCE\" on the \"Sheet\" tab sets the length of the whole sequence in seconds. \"Duration\" on the "
           "\"Frame\" tab shows the time for 1 frame. Changing one changes the other.")
        .need("atlas.spark_ready", kNeedSparkBuilt)
        .open("atlas.show", "sheet")
        .target("atlas.sheet.duration")
        .focus("atlas.preview")
        .missing(kInSheetTab);

    t.step("Loop",
           "\"Loop\" starts again after the last frame. Turn it off for something that happens once, such as an "
           "explosion. The preview then stops on the last frame.")
        .need("atlas.spark_ready", kNeedSparkBuilt)
        .open("atlas.show", "flipbook")
        .target("atlas.flipbook.loop")
        .focus("atlas.preview")
        .action("Click \"Loop\" to switch it.")
        .missing(kInPreview)
        .on_state("atlas.loop_changed")
        .wait_state("atlas.idle")
        .request("atlas.loop");

    t.step("No build needed", "Changes to time and looping do not need a new build. They are used the next time you "
                              "save.")
        .target("atlas.status")
        .missing(kInBar);

    t.step("Scrub", "Scrubbing means moving through the frames by hand.")
        .need("atlas.spark_ready", kNeedSparkBuilt)
        .open("atlas.show", "flipbook")
        .target("atlas.flipbook.strip")
        .focus("atlas.preview")
        .action("Drag along the strip.")
        .missing(kInPreview)
        .on_state("atlas.scrubbed")
        .wait_state("atlas.idle")
        .request("atlas.scrub", "spark_04");

    t.step("Onion skin",
           "\"Onion skin\" shows the previous frame faintly behind the current one, so you can judge how far things "
           "move.")
        .need("atlas.spark_ready", kNeedSparkBuilt)
        .open("atlas.show", "flipbook")
        .target("atlas.flipbook.onion")
        .focus("atlas.preview")
        .action("Click \"Onion skin\".")
        .missing(kInPreview)
        .on_click()
        .set_bool("atlas.flipbook.onion", true);

    t.step("What the game gets",
           "For a flipbook, the game texture stores every frame as its own layer. A small animation file holds the "
           "order, time and looping. The packed sheet you see here is also saved as a PNG picture for your own use.")
        .need("atlas.spark_ready", kNeedSparkBuilt)
        .target("atlas.canvas")
        .missing(kInCanvas);
}

RSR_TUTORIAL("atlas.inspect", "atlas", "Check pixels in the Inspector", "Zoom to single pixels, check transparency and "
                                                                        "compare frames.")
{
    t.examples("atlas");

    t.step("Open the Inspector",
           "The inspector shows 1 frame close up. You can also open it by double-clicking a frame in the list or on "
           "the canvas.")
        .open("atlas.show", "all frame flipbook")
        .need("atlas.spark_ready", kNeedSparkBuilt)
        .target("kit.segmented.mode")
        .focus("atlas.preview")
        .action("Click \"Inspector\".")
        .missing(kInPreview)
        .on_state("atlas.inspector_shown")
        .wait_state("atlas.idle")
        .request("atlas.show", "inspector");

    t.step("Zoom and move",
           "Turn the wheel to zoom at the mouse position, without holding Ctrl. Drag to move. With the mouse over the "
           "image, press F to fit it or 1 for its real size.")
        .need("atlas.spark_ready", kNeedSparkBuilt)
        .open("atlas.show", "inspector")
        .target("textureinspector.canvas")
        .focus("atlas.preview")
        .missing(kInPreview);

    t.step("Pixel grid",
           "From 400% zoom, lines appear between the pixels and the pixel under the mouse is framed. Try zooming in "
           "that far.")
        .need("atlas.spark_ready", kNeedSparkBuilt)
        .open("atlas.show", "inspector")
        .target("textureinspector.canvas")
        .focus("atlas.preview")
        .missing(kInPreview);

    t.step("Channels",
           "An image is made of red, green and blue channels, plus alpha, which stores transparency. \"RGBA\" shows "
           "all of them. \"R\", \"G\", \"B\" and \"A\" show 1 at a time.")
        .need("atlas.spark_ready", kNeedSparkBuilt)
        .open("atlas.show", "inspector")
        .target("textureinspector.channel.A")
        .focus("atlas.preview")
        .action("Click \"A\" to see only the transparency.")
        .missing(kInPreview)
        .on_click()
        .press("textureinspector.channel.A");

    t.step("Compare",
           "\"Side by side\" puts the previous frame next to this one. \"Onion\" lays it on top, half transparent. "
           "\"Single\" turns comparing off.")
        .need("atlas.spark_ready", kNeedSparkBuilt)
        .open("atlas.show", "inspector")
        .target("textureinspector.compare.Side by side")
        .focus("atlas.preview")
        .action("Click \"Side by side\".")
        .missing(kInPreview)
        .on_click()
        .press("textureinspector.compare.Side by side");

    t.step("Details",
           "\"Size\" is the size of this image. \"Atlas UV\" is its rectangle in the sheet, as fractions from 0 to 1. "
           "\"Pixel\" shows the colour values under the mouse, from 0 to 255.")
        .need("atlas.spark_ready", kNeedSparkBuilt)
        .open("atlas.show", "inspector")
        .target("textureinspector.facts")
        .focus("atlas.preview")
        .missing(kInPreview);

    t.step("The view menu",
           "This button lists \"Fit to view\", \"Alpha\", \"Invert alpha\", \"Checkerboard\" and \"Pixel grid\". "
           "\"Mips\" lists the smaller copies of the texture, which games use when it is seen from a distance.")
        .need("atlas.spark_ready", kNeedSparkBuilt)
        .open("atlas.show", "inspector")
        .target("kit.icon_button.view")
        .focus("atlas.preview")
        .action("Click the view options button.")
        .missing(kInPreview)
        .on_click();

    t.step("Save 1 image",
           "The same menu has \"Export\". \"PNG of mip 0\" asks for a file name and saves the full size image. The "
           "other choices need a DDS file as source. You do not have to save anything now.")
        .need("atlas.spark_ready", kNeedSparkBuilt)
        .open("atlas.show", "inspector")
        .target("kit.icon_button.view")
        .focus("atlas.preview")
        .missing(kInPreview);

    t.step("Back to the flipbook", "The same 2 buttons bring the player back.")
        .open("atlas.show", "inspector")
        .target("textureinspector.mode.Flipbook")
        .focus("atlas.preview")
        .action("Click \"Flipbook\".")
        .missing(kInPreview)
        .on_state("atlas.flipbook_shown")
        .press("textureinspector.mode.Flipbook");
}

RSR_TUTORIAL("atlas.registry", "atlas", "The UI image limit", "How many UI images the game can hold, and how to stay "
                                                              "below the limit.")
{
    t.examples("atlas");

    t.step("A shared limit",
           "The game keeps a list of every UI image that is loaded. In Season 3 it has room for 8192 entries, shared "
           "by all atlases loaded at the same time.")
        .open("atlas.show", "all sheet flipbook")
        .target("atlas.sheet.registry")
        .focus("atlas.properties")
        .missing("\"UI image limit\" is on the Sheet tab. It is only shown for the texture profile UI images.");

    t.step("Open UI image limit", "Most small projects never need to change these settings.")
        .open("atlas.show", "sheet")
        .target("atlas.sheet.registry")
        .focus("atlas.properties")
        .action("Click \"UI image limit\".")
        .missing("\"UI image limit\" is on the Sheet tab. It is only shown for the texture profile UI images.")
        .on_state("atlas.registry_open")
        .press("atlas.sheet.registry");

    t.step("Used by other sheets",
           "Enter how many UI images other atlases already use. The build then stops if yours would not fit.")
        .open("atlas.show", "sheet registry")
        .target("atlas.sheet.registry_used")
        .focus("atlas.properties")
        .action("Enter 100.")
        .missing(kInSheetTab)
        .on_edit()
        .set_int("atlas.sheet.registry_used", 100);

    t.step("A higher limit",
           "\"Limit raised by a plugin\" allows 32768 UI images. The plugin is part of the mod Asset Limit "
           "Expansion. RUT ticks this by itself when a sheet does not fit without it and your game has the plugin. You can "
           "still change it. Everyone who uses your mod then needs that plugin too.")
        .open("atlas.show", "sheet registry")
        .target("atlas.sheet.registry_expanded")
        .focus("atlas.properties")
        .missing(kInSheetTab);

    t.step("Development mode",
           "The line \"Works in development mode only\" is a reminder, not a switch. The atlas only works while the "
           "game runs in development mode.")
        .open("atlas.show", "sheet registry")
        .target("atlas.sheet.registry_mode")
        .focus("atlas.properties")
        .missing(kInSheetTab);
}

RSR_TUTORIAL("atlas.sheets", "atlas", "Work on several sheets", "Keep icons and flipbooks separate, switch between "
                                                                "them and delete one.")
{
    t.examples("atlas");

    t.step("Start with 1 sheet",
           "The list under \"SHEETS\" shows all your sheets. Each one is a separate atlas with its own images, "
           "settings, preview and name. The first one gets the icons.")
        .open("atlas.show", "all sheet flipbook")
        .target("atlas.sheet.list")
        .focus("atlas.frames")
        .action("Choose \"Do it for me\" to load the example icons.")
        .missing(kInSheetTab)
        .on_state("atlas.has_icons")
        .wait_state("atlas.idle")
        .request("atlas.load", "atlas/icons");

    t.step("Give it a clear name", "A clear name helps you find the sheet again.")
        .need("atlas.has_icons", kNeedIcons)
        .open("atlas.show", "sheet")
        .target("atlas.sheet.name")
        .focus("atlas.sheet.list")
        .action("Type tutorial_icons.")
        .missing(kInSheetTab)
        .on_edit()
        .type("atlas.sheet.name", "tutorial_icons");

    t.step("Make a new sheet", "A new sheet starts empty. The first one is kept.")
        .open("atlas.show", "sheet")
        .target("kit.button.New sheet")
        .focus("atlas.sheet.list")
        .action("Click \"New sheet\".")
        .missing(kInSheetTab)
        .on_state("atlas.sheet_added")
        .wait_state("atlas.idle")
        .request("atlas.new_sheet");

    t.step("Fill it", "The second sheet gets the spark frames.")
        .target("atlas.frames.add")
        .focus("atlas.frames")
        .action("Choose \"Do it for me\" to load the spark frames.")
        .path("atlas/spark")
        .missing("\"Add images\" is at the bottom of the frames list on the left.")
        .on_state("atlas.has_spark")
        .wait_state("atlas.idle")
        .request("atlas.load", "atlas/spark");

    t.step("The list of sheets", "Click the button with the sheet name to open the list of all sheets.")
        .open("atlas.show", "none")
        .target("atlas.button.sheets")
        .focus("atlas.properties")
        .action("Click the button with the sheet name.")
        .missing(kInBar)
        .on_state("atlas.sheets_open")
        .press("atlas.button.sheets");

    t.step("Go back to the icons", "Your icons are still there. Nothing is lost when you switch.")
        .open("atlas.show", "sheets")
        .target("atlas.panel")
        .focus("atlas.frames")
        .action("Click \"tutorial_icons\", or the name you gave the first sheet.")
        .missing(kInPanel)
        .on_state("atlas.has_icons")
        .wait_state("atlas.idle")
        .request("atlas.switch_sheet", "atlas/icons");

    t.step("Delete a sheet",
           "\"Delete sheet\" removes the current sheet after asking you to confirm. When only 1 sheet is left, the "
           "button says \"Clear sheet\" and empties it.")
        .open("atlas.show", "sheet")
        .target("atlas.sheet.delete")
        .focus("atlas.properties")
        .action("Click \"Delete sheet\". It only opens the question.")
        .missing(kInSheetTab)
        .on_state("atlas.confirm_open");

    t.step("Confirm or cancel",
           "Check the name before you confirm. Your source images on disk are never touched, but the sheet and its "
           "settings would be gone.")
        .need("atlas.confirm_open", "Click \"Delete sheet\" on the \"Sheet\" tab first.")
        .target("kit.button.Cancel")
        .focus("atlas.panel")
        .action("Click \"Cancel\" to keep the sheet.")
        .missing(kInPanel)
        .on_state("atlas.panel_closed")
        .wait_state("atlas.idle")
        .request("atlas.show", "none");

    t.step("Sheets are not saved", "Sheets exist only while the program is open. Save every sheet you want to keep.")
        .open("atlas.show", "sheet")
        .target("atlas.sheet.list")
        .focus("atlas.properties")
        .missing(kInSheetTab);
}

RSR_TUTORIAL("atlas.fix", "atlas", "When a build fails", "Make a build fail on purpose 3 times and repair it.")
{
    t.examples("atlas");

    t.step("Learn from safe mistakes",
           "In this tutorial you make a build fail on purpose 3 times. Nothing can be damaged, because a build only "
           "reads your images.")
        .open("atlas.show", "all frame flipbook")
        .need("atlas.has_icons", kNeedIcons)
        .target("atlas.build")
        .missing(kInBar);

    t.step("2 images with the same name", "Another folder has a second file called icon_star.png. Add it to the sheet.")
        .need("atlas.has_icons", kNeedIcons)
        .target("atlas.frames.add")
        .focus("atlas.frames")
        .action("Choose \"Do it for me\", or add the file below.")
        .path("atlas/twin/icon_star.png")
        .missing("\"Add images\" is at the bottom of the frames list on the left.")
        .on_state("atlas.names_repeat")
        .wait_state("atlas.idle")
        .request("atlas.load", "atlas/twin/icon_star.png");

    t.step("Build it", "This build will fail.")
        .need("atlas.names_repeat", "This step needs 2 frames with the same name. Add atlas/twin/icon_star.png first.")
        .target("atlas.build")
        .focus("atlas.status")
        .action("Click \"Build preview\".")
        .missing(kInBar)
        .on_state("atlas.build_failed");

    t.step("Read the log", "The status says \"Failed\". The log explains why.")
        .open("atlas.show", "none")
        .target("atlas.status")
        .focus("atlas.properties")
        .action("Click the status label.")
        .missing(kInBar)
        .on_state("atlas.log_open")
        .press("atlas.status");

    t.step("The reason",
           "The message says \"2 images have the name\" and names the image. The game finds images by name, so 2 "
           "images cannot share 1 name.")
        .open("atlas.show", "log")
        .target("atlas.panel")
        .missing(kInPanel);

    t.step("Dismiss the message",
           "\"Clear the message\" removes the message and the \"Failed\" status. It does not repair anything, so the next "
           "build fails again until you fix the cause.")
        .open("atlas.show", "log")
        .target("atlas.log.dismiss")
        .focus("atlas.panel")
        .action("Click \"Clear the message\".")
        .missing("\"Clear the message\" is in the log. It is only shown while there is an error.")
        .on_state("atlas.no_error")
        .press("atlas.log.dismiss");

    t.step("Repair it", "The second star is selected. It needs its own name.")
        .open("atlas.select_file", "atlas/twin/icon_star.png")
        .target("atlas.frame.identity")
        .focus("atlas.properties")
        .action("Type another name, for example icon_star_b.")
        .missing(kInFrameTab)
        .on_state("atlas.names_unique")
        .type("atlas.frame.identity", "icon_star_b");

    t.step("Build again", "Every name is now used only once.")
        .need("atlas.names_unique", "2 frames still have the same name. Change 1 of them in \"Image name\".")
        .target("atlas.build")
        .focus("atlas.canvas")
        .action("Click \"Build preview\".")
        .missing(kInBar)
        .on_state("atlas.built");

    t.step("A sheet that is too small", "Next, choose a size that is too small for these icons.")
        .open("atlas.show", "size")
        .target("atlas.size.128 x 128")
        .focus("atlas.panel")
        .action("Click \"128 x 128\".")
        .missing(kInPanel)
        .on_state("atlas.size_fixed")
        .press("atlas.size.128 x 128");

    t.step("Build the small sheet", "The build stops, because a fixed size never grows.")
        .need("atlas.size_fixed", "Choose a fixed size with the size button at the top first.")
        .target("atlas.build")
        .focus("atlas.status")
        .action("Click \"Build preview\".")
        .missing(kInBar)
        .on_state("atlas.build_failed");

    t.step("Give it room", "The log says \"the images do not fit\". The automatic size solves this.")
        .open("atlas.show", "size")
        .target("atlas.size.Automatic")
        .focus("atlas.panel")
        .action("Click \"Automatic\".")
        .missing(kInPanel)
        .on_state("atlas.size_automatic")
        .press("atlas.size.Automatic");

    t.step("Build the automatic sheet", "The sheet grows until everything fits.")
        .need("atlas.size_automatic", "Choose \"Automatic\" with the size button at the top first.")
        .target("atlas.build")
        .focus("atlas.canvas")
        .action("Click \"Build preview\".")
        .missing(kInBar)
        .on_state("atlas.built");

    t.step("Frames of different sizes",
           "The last problem is in a flipbook. A new sheet gets the spark frames plus 1 frame that is larger.")
        .target("atlas.frames")
        .action("Choose \"Do it for me\" to prepare the sheet.")
        .missing(kInFrames)
        .on_state("atlas.has_odd_frame")
        .wait_state("atlas.idle")
        .request("atlas.new_sheet")
        .request("atlas.purpose", "flipbook")
        .request("atlas.load", "atlas/spark")
        .request("atlas.load", "atlas/odd/spark_big.png");

    t.step("Build the mixed frames", "The message will say that the frames \"must have the same size\".")
        .need("atlas.has_odd_frame", "This step needs the sheet from the step before. Go back and choose \"Do it for me\".")
        .target("atlas.build")
        .focus("atlas.status")
        .action("Click \"Build preview\".")
        .missing(kInBar)
        .on_state("atlas.build_failed");

    t.step("Take the odd frame out",
           "Remove the larger frame here. In your own work, you could also resize the picture in an image editor.")
        .need("atlas.has_odd_frame", "The larger frame is no longer in the sheet.")
        .open("atlas.select_file", "atlas/odd/spark_big.png")
        .target("atlas.frame_card.spark_big")
        .focus("atlas.frames")
        .action("Click spark_big in the frames list and press the Delete key.")
        .missing(kInFrames)
        .on_state("atlas.frames_removed");

    t.step("Build the repaired flipbook", "All frames have the same size again.")
        .need("atlas.has_spark", kNeedSpark)
        .target("atlas.build")
        .focus("atlas.canvas")
        .action("Click \"Build preview\".")
        .missing(kInBar)
        .on_state("atlas.built");

    t.step("Files that change",
           "The module checks your image files when you build and again when you save. If you edit an image in "
           "between, saving stops and asks for a new build, so an outdated picture never ends up in your sheet.")
        .target("atlas.status")
        .missing(kInBar);
}

RSR_TUTORIAL("atlas.export", "atlas", "Save the finished sheet", "Choose a folder, understand every file and save "
                                                                   "the sheet.")
{
    t.examples("atlas");

    t.step("Before you save",
           "The preview is what is saved, so it must be up to date. If you see \"The sheet changed. Build the "
           "preview, then save\", click the \"Build preview\" button below it.")
        .open("atlas.show", "all export flipbook")
        .need("atlas.icons_ready", kNeedIconsBuilt)
        .target("atlas.properties")
        .missing(kInExportTab);

    t.step("Pick a folder",
           "\"Folder\", under \"SAVE\", sets where the files go. Type a path, or use the button beside it to choose "
           "a parent folder. This tutorial uses a folder made for examples.")
        .open("atlas.show", "export")
        .target("atlas.export.folder")
        .focus("atlas.properties")
        .action("Choose \"Do it for me\" to fill in the tutorial folder.")
        .missing(kInExportTab)
        .on_state("atlas.output_in_workspace")
        .wait_state("atlas.idle")
        .request("atlas.output");

    t.step("Each sheet has its own folder",
           "When you save the same sheet again, the files in its folder are brought up to date. A folder of anything "
           "else is never changed: the sheet then goes into a new folder with a number at the end.")
        .open("atlas.show", "export")
        .target("atlas.export.folder")
        .focus("atlas.properties")
        .missing(kInExportTab);

    t.step("Files for you",
           "The list under \"FILES\" shows what will be written. The PNG file is the sheet as a normal picture. The "
           "file ending in .atlas.json lists every rectangle in readable text.")
        .open("atlas.show", "export")
        .target("atlas.export.writes")
        .focus("atlas.properties")
        .missing(kInExportTab);

    t.step("Files for the game",
           "The DDS file is the texture. The file in ui_image/atlases tells the game where each image is. A flipbook "
           "gets a file ending in .txan instead, with order, time and looping. The file build.json contains the "
           "packing instructions.")
        .open("atlas.show", "export")
        .target("atlas.export.writes")
        .focus("atlas.properties")
        .missing(kInExportTab);

    t.step("The evidence file",
           "The last file, .atlas-source-evidence.json, lists the full path of every source image and its SHA-256, a "
           "fingerprint of the file contents. It records which images the atlas was made from. The paths show folder "
           "names from your PC, so check the file before you share the folder.")
        .open("atlas.show", "export")
        .target("atlas.export.writes")
        .focus("atlas.properties")
        .missing(kInExportTab);

    t.step("Save",
           "This button writes the files. The tutorial never clicks it for you, and you can skip this step.")
        .need("atlas.export_ready", "This step needs a built preview and the tutorial folder as output.")
        .open("atlas.show", "export")
        .target("kit.button.Save sheet##export")
        .focus("atlas.export.folder")
        .action("Check the folder, then click \"Save sheet\".")
        .missing(kInExportTab)
        .on_state("atlas.exported");

    t.step("The result",
           "The card at the top of this tab shows how the last job went. \"The sheet is saved\" means that the files "
           "were written and your source images were checked once more.")
        .open("atlas.show", "export")
        .target("atlas.export.job")
        .focus("atlas.properties")
        .missing("The card is at the top of the Save tab. It appears after a build or a save.");

    t.step("Find the last saved sheet",
           "\"LAST SAVED\" at the bottom of this tab shows the folder of the last save. Use it to find the files "
           "again.")
        .need("atlas.exported", "This part appears after a save. You can skip it.")
        .open("atlas.show", "export")
        .target("atlas.export.last")
        .focus("atlas.properties")
        .missing("\"LAST SAVED\" is at the bottom of the Save tab. It appears after a save.");

    t.step("The quick way",
           "\"Save sheet\" at the top does the same in 1 step. A new sheet asks where to save and gets a folder with "
           "its name. A sheet that has a folder is saved there.")
        .target("kit.header.primary")
        .missing(kInBar);

    t.step("What comes next",
           "The game loads its content from RPAK files, which are packages of many assets. Open the saved build.json "
           "in RePackage to turn your atlas into an RPAK. To see it in the game, you also need the game itself.")
        .target("shell.ribbon.repackage")
        .missing("RePackage is in the row of modules at the top of the window.");
}

RSR_TUTORIAL("atlas.menus", "atlas", "Command panels and shortcuts", "Find every command quickly, by mouse or keyboard.")
{
    t.examples("atlas");

    t.step("Pack",
           "\"Pack\" groups the packing commands: \"Build preview\", the texture profile, \"Uncompressed (sRGB)\" "
           "and \"Sheet settings...\". For a flipbook it also has \"Loop\".")
        .open("atlas.show", "all frame flipbook")
        .target("atlas.button.pack")
        .focus("atlas.properties")
        .action("Click \"Pack\".")
        .missing(kInBar)
        .on_state("atlas.pack_open")
        .press("atlas.button.pack");

    t.step("Jump to the settings", "\"Sheet settings...\" opens the \"Sheet\" tab directly.")
        .open("atlas.show", "frame pack")
        .target("atlas.pack.settings")
        .focus("atlas.panel")
        .action("Click \"Sheet settings...\".")
        .missing(kInPanel)
        .on_state("atlas.sheet_tab_open")
        .press("atlas.pack.settings");

    t.step("More options",
           "\"More options\" contains details and commands that you need less often. Click it again to close it.")
        .need("atlas.has_icons", kNeedIcons)
        .open("atlas.show", "frame")
        .target("atlas.frame.more")
        .focus("atlas.properties")
        .action("Click \"More options\".")
        .missing(kInFrameTab)
        .on_state("atlas.more_open")
        .press("atlas.frame.more");

    t.step("Placement",
           "\"Placement\" shows the size of the image and its position in the packed sheet, in pixels from the top left "
           "corner. It appears once the image is part of a build.")
        .need("atlas.icons_ready", kNeedIconsBuilt)
        .open("atlas.show", "frame more")
        .target("atlas.frame.placement")
        .focus("atlas.canvas")
        .missing("This is under \"More options\" on the Frame tab on the right side.");

    t.step("The 4 small buttons",
           "These work on the selected frame. The eye opens it in the inspector and the bin removes it. The pencil "
           "renames it and the folder puts it into a folder. If several frames are selected, the last 3 work on all of "
           "them.")
        .need("atlas.has_icons", kNeedIcons)
        .open("atlas.show", "frame more")
        .target("atlas.frame.actions")
        .focus("atlas.properties")
        .missing("This is under \"More options\" on the Frame tab on the right side.");

    t.step("Source",
           "\"Source\" shows the full path of the picture on your disk. Use it to find the file you want to edit.")
        .need("atlas.has_icons", kNeedIcons)
        .open("atlas.show", "frame more")
        .target("atlas.frame.source")
        .focus("atlas.properties")
        .missing("This is under \"More options\" on the Frame tab on the right side.");

    t.step("UI image limit",
           "\"UI image limit\" shows which limit this sheet is made for: \"Limit of the game\", or \"Raised by a "
           "plugin\". You change it on the \"Sheet\" tab.")
        .need("atlas.has_icons", kNeedIcons)
        .open("atlas.show", "frame more")
        .target("atlas.frame.registry")
        .focus("atlas.properties")
        .missing("This is under \"More options\" on the Frame tab. It is only shown for the texture profile UI "
                 "images.");

    t.step("Shortcuts",
           "F2 renames and Delete removes the selected frames. Shift+Space plays the flipbook. Ctrl+Space gives the "
           "canvas the full width. The bar at the bottom shows the most useful shortcuts.")
        .target("atlas.hints")
        .missing("The hints are in the bar at the bottom of the window.");

    t.step("Other modules", "This button lists all modules, so you can go from Atlas to another one.")
        .target("atlas.modules")
        .missing(kInBar);

    t.step("Command search",
           "Press F3 or Ctrl F to open command search. Type part of a command, for example sheet, to find what you "
           "need without the mouse.");
}

RSR_TUTORIAL_LESSON("atlas.has_icons", "Load the example icons")
{
    t.step("Load the example icons", "These 6 small icons were made for this tutorial. They go into the tutorial sheet.")
        .open("atlas.show", "all")
        .target("atlas.frames.add")
        .focus("atlas.frames")
        .action("Choose \"Do it for me\", or add the files in the folder below.")
        .path("atlas/icons")
        .missing("\"Add images\" is at the bottom of the frames list on the left.")
        .on_state("atlas.has_icons")
        .wait_state("atlas.idle")
        .request("atlas.load", "atlas/icons");
}

RSR_TUTORIAL_LESSON("atlas.icons_ready", "Load and build the example icons")
{
    t.step("Load the example icons", "These 6 small icons were made for this tutorial. They go into the tutorial sheet.")
        .open("atlas.show", "all")
        .target("atlas.frames.add")
        .focus("atlas.frames")
        .action("Choose \"Do it for me\", or add the files in the folder below.")
        .path("atlas/icons")
        .missing("\"Add images\" is at the bottom of the frames list on the left.")
        .on_state("atlas.has_icons")
        .wait_state("atlas.idle")
        .request("atlas.load", "atlas/icons");

    t.step("Build the preview", "This packs the icons in memory. No file is written.")
        .target("atlas.build")
        .focus("atlas.canvas")
        .action("Click \"Build preview\".")
        .missing(kInBar)
        .on_state("atlas.icons_ready");
}

RSR_TUTORIAL_LESSON("atlas.has_spark", "Load the example spark")
{
    t.step("Load the spark frames", "These 8 frames of a spark were made for this tutorial. They go into the tutorial "
                                    "sheet.")
        .open("atlas.show", "all")
        .target("atlas.frames.add")
        .focus("atlas.frames")
        .action("Choose \"Do it for me\", or add the files in the folder below.")
        .path("atlas/spark")
        .missing("\"Add images\" is at the bottom of the frames list on the left.")
        .on_state("atlas.has_spark")
        .wait_state("atlas.idle")
        .request("atlas.load", "atlas/spark");
}

RSR_TUTORIAL_LESSON("atlas.spark_ready", "Load and build the example flipbook")
{
    t.step("Load the spark frames", "These 8 frames of a spark were made for this tutorial. They go into the tutorial "
                                    "sheet.")
        .open("atlas.show", "all")
        .target("atlas.frames.add")
        .focus("atlas.frames")
        .action("Choose \"Do it for me\", or add the files in the folder below.")
        .path("atlas/spark")
        .missing("\"Add images\" is at the bottom of the frames list on the left.")
        .on_state("atlas.has_spark")
        .wait_state("atlas.idle")
        .request("atlas.load", "atlas/spark");

    t.step("Choose the flipbook profile", "A flipbook plays its frames one after another.")
        .open("atlas.show", "purpose")
        .target("atlas.purpose.flipbook")
        .focus("atlas.panel")
        .action("Click \"Flipbook\".")
        .missing(kInPanel)
        .on_state("atlas.is_flipbook")
        .press("atlas.purpose.flipbook");

    t.step("Build the preview", "This packs the frames in memory. No file is written.")
        .target("atlas.build")
        .focus("atlas.canvas")
        .action("Click \"Build preview\".")
        .missing(kInBar)
        .on_state("atlas.spark_ready");
}

RSR_TUTORIAL_LESSON("atlas.has_icons_and_spark", "Load both example sets")
{
    t.step("Load the icons and the spark", "The tutorial sheet gets 6 icons and 8 spark frames.")
        .open("atlas.show", "all")
        .target("atlas.frames")
        .action("Choose \"Do it for me\" to load them.")
        .missing(kInFrames)
        .on_state("atlas.has_icons_and_spark")
        .wait_state("atlas.idle")
        .request("atlas.load", "atlas/icons")
        .request("atlas.load", "atlas/spark");
}

RSR_TUTORIAL_LESSON("atlas.export_ready", "Prepare the sheet")
{
    t.step("Load the example icons", "Saving needs a finished sheet. Start with the 6 example icons.")
        .open("atlas.show", "all")
        .target("atlas.frames.add")
        .focus("atlas.frames")
        .action("Choose \"Do it for me\", or add the files in the folder below.")
        .path("atlas/icons")
        .missing("\"Add images\" is at the bottom of the frames list on the left.")
        .on_state("atlas.has_icons")
        .wait_state("atlas.idle")
        .request("atlas.load", "atlas/icons");

    t.step("Build the preview", "Only a sheet with an up to date preview can be saved.")
        .target("atlas.build")
        .focus("atlas.canvas")
        .action("Click \"Build preview\".")
        .missing(kInBar)
        .on_state("atlas.icons_ready");

    t.step("Use the tutorial folder", "The files go to a folder made for examples, separate from your own work.")
        .open("atlas.show", "export")
        .target("atlas.export.folder")
        .focus("atlas.properties")
        .action("Choose \"Do it for me\" to fill in the tutorial folder.")
        .missing(kInExportTab)
        .on_state("atlas.output_in_workspace")
        .wait_state("atlas.idle")
        .request("atlas.output");
}
} // namespace
