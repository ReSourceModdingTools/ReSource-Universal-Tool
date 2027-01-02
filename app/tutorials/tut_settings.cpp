// Settings tutorials: every page of Settings. Contract: research/tutorials/API.md. Ids and request handlers:
// application_settings and settings_tutorial in engine/imgui_gui_shell.cpp, DrawSettings in
// engine/alpha/preview_frame_rate.hpp, engine/keybindings.cpp for the Keymap page. settings.page shows a page and
// goes back to the page the user had. settings.guard puts the options on the pages back when the tutorial ends. The
// saved colorways and the key bindings are outside that guard, so those steps explain and do not ask for a change.
#include "foundation/ui_tutorial.hpp"

namespace
{
constexpr const char *kInList = "The list of pages is at the left of Settings.";
constexpr const char *kInSearch = "\"Search settings\" is above the list of pages in Settings.";
constexpr const char *kOnInterface = "This is on the Interface page of Settings. Scroll down if you cannot see it.";
constexpr const char *kOnTheme = "This is on the Theme page of Settings. Scroll down if you cannot see it.";
constexpr const char *kOnKeymap = "This is on the Keymap page of Settings.";
constexpr const char *kOnPaths = "This is on the Paths page of Settings. Scroll down if you cannot see it.";
constexpr const char *kOnExport = "This is on the Export page of Settings. Scroll down if you cannot see it.";
constexpr const char *kOnPreview = "This is on the Preview page of Settings. Scroll down if you cannot see it.";
constexpr const char *kOnBlender = "This is on the Blender page of Settings.";
constexpr const char *kOnFiles = "This is on the Files page of Settings.";
constexpr const char *kBody = "This is on the right side of Settings.";

RSR_TUTORIAL("settings.start", "settings", "Start here: set up RUT", "Find any option and check the paths RUT needs.")
{
    t.step("What Settings is for",
           "Settings holds the options that apply to all of RUT: how it looks, which keys it uses, where your game is "
           "and how files are exported. Options that this tutorial changes on these pages are restored when it ends.")
        .open("settings.guard")
        .open("settings.page", "Interface")
        .sharp();

    t.step("Pages",
           "The list on the left has 8 pages. Click one to show it on the right.")
        .open("settings.page", "Interface")
        .target("settings.category.Interface")
        .focus("settings.body")
        .missing(kInList);

    t.step("Start with the paths",
           "Paths shows where your game and a few helper programs are. RUT finds them by itself, so you only change a "
           "path when RUT did not find it or when you want another one.")
        .target("settings.category.Paths")
        .focus("settings.body")
        .action("Click \"Paths\".")
        .missing(kInList)
        .on_click()
        .press("settings.category.Paths");

    t.step("The game folder",
           "RUT builds for the marked game and finds its folder when it starts. Click the folder icon at the right to "
           "choose a folder yourself. You can also choose the game in the menu bar at the top. A choice you make now is "
           "reset when the tutorial ends, so make it again afterwards to keep it.")
        .open("settings.page", "Paths")
        .target("settings.path.Game folder")
        .missing(kOnPaths);

    t.step("Found or missing",
           "Each path has a label. \"Found\" means that the file is there. \"Missing\" means that RUT cannot find it. "
           "\"Optional\" means that RUT works without it, and only some features need it.")
        .open("settings.page", "Paths")
        .target("settings.path.Python")
        .missing(kOnPaths);

    t.step("Choose a theme", "The Theme page sets the colours of RUT.")
        .target("settings.category.Theme")
        .focus("settings.body")
        .action("Click \"Theme\".")
        .missing(kInList)
        .on_click()
        .press("settings.category.Theme");

    t.step("Dark, Light or Custom",
           "The change takes effect at once. Try another theme and look at the page. Your own theme comes back at the "
           "end.")
        .open("settings.guard")
        .open("settings.page", "Theme")
        .target("kit.segmented.theme")
        .action("Click another theme.")
        .missing(kOnTheme)
        .on_edit();

    t.step("Find an option by name",
           "You do not need to know which page an option is on. The search covers every page. Type a word, and only "
           "the matching options stay.")
        .open("settings.page", "Interface")
        .target("kit.search.##prefs-search")
        .focus("settings.body")
        .action("Type status bar.")
        .missing(kInSearch)
        .on_edit()
        .type("kit.search.##prefs-search", "status bar");

    t.step("Clear the search", "When the search is empty, the normal pages are shown again.")
        .target("kit.search.##prefs-search")
        .focus("settings.body")
        .action("Delete the text in the field.")
        .missing(kInSearch)
        .on_edit()
        .type("kit.search.##prefs-search", "");

    t.step("Saving",
           "Changes are saved automatically a moment after you make them. \"Save now\" saves at once and confirms with "
           "\"Settings saved\".")
        .target("settings.save_now")
        .missing("\"Save now\" is in Settings, near the list of pages.");

    t.step("What next",
           "When this tutorial is over, set your game folder on the Paths page. The other tutorials here explain each "
           "page.")
        .target("settings.category.Paths")
        .missing(kInList);
}

RSR_TUTORIAL("settings.interface", "settings", "Interface and tutorials", "Lists, the status bar and tutorial offers.")
{
    t.step("The Interface page", "This page has the options for lists, the status bar and tutorials.")
        .open("settings.guard")
        .open("settings.page", "Interface")
        .target("settings.category.Interface")
        .focus("settings.body")
        .missing(kInList);

    t.step("Full asset paths",
           "An asset is 1 item inside a game package. Its path works like a file path, for example the path of a "
           "model. With \"Show full asset paths in the browser\" on, ReSearch lists show the whole path.")
        .open("settings.guard")
        .open("settings.page", "Interface")
        .target("settings.interface.paths")
        .action("Click the option to change it.")
        .missing(kOnInterface)
        .on_edit();

    t.step("RUI package copies",
           "RUI is the format of game menus and screens. The same RUI can be in several packages. \"Show RUI package "
           "copies\" sets whether every copy is listed.")
        .open("settings.guard")
        .open("settings.page", "Interface")
        .target("settings.interface.rui_copies")
        .missing(kOnInterface);

    t.step("Status bar",
           "This shows or hides the bar along the bottom of the window. It shows messages and work in progress, so it "
           "is best to keep it on.")
        .open("settings.guard")
        .open("settings.page", "Interface")
        .target("settings.interface.status_bar")
        .action("Click \"Status bar\" and watch the bottom of the window.")
        .missing(kOnInterface)
        .on_edit()
        .sharp();

    t.step("Asset list as a table",
           "\"Asset list as a details table\" shows the ReSearch list with columns. When it is off, the list has a "
           "simpler layout.")
        .open("settings.guard")
        .open("settings.page", "Interface")
        .target("settings.interface.table")
        .missing(kOnInterface);

    t.step("Reset panel layout",
           "Panels can be moved and resized. This button returns them all to their original places. It does not delete "
           "files, but your current layout is lost, so click it only if you want that.")
        .open("settings.page", "Interface")
        .target("kit.button.Reset panel layout")
        .missing(kOnInterface);

    t.step("Tutorial offers",
           "With this on, RUT offers its tutorials the first time you open a module. Turn it off if you already know "
           "your way around.")
        .open("settings.page", "Interface")
        .target("settings.tutorials.offer")
        .missing(kOnInterface);

    t.step("Your progress",
           "The list below shows every module and how many of its tutorials you have finished. Click a module name to "
           "see them.")
        .open("settings.page", "Interface")
        .target("settings.tutorials.module.settings")
        .action("Click \"Settings\" in the list.")
        .missing(kOnInterface)
        .on_click()
        .press("settings.tutorials.module.settings");

    t.step("Start again",
           "\"Reset all tutorial progress\" marks every tutorial as not started and changes nothing else. Click it "
           "only if you want to begin again.")
        .open("settings.page", "Interface")
        .target("settings.tutorials.reset")
        .missing(kOnInterface);
}

RSR_TUTORIAL("settings.theme", "settings", "Theme and colours", "Themes, your own palette and list colours.")
{
    t.step("The Theme page",
           "RUT has a dark theme, a light theme and a custom theme with your own colours.")
        .open("settings.guard")
        .open("settings.page", "Theme")
        .target("kit.segmented.theme")
        .missing(kOnTheme)
        .sharp();

    t.step("Try Light", "Light is easier to read in a bright room.")
        .open("settings.guard")
        .open("settings.page", "Theme")
        .target("kit.segment.theme.Light")
        .action("Click \"Light\".")
        .missing(kOnTheme)
        .on_click()
        .press("kit.segment.theme.Light")
        .sharp();

    t.step("Try Dark", "Dark is easier on the eyes during long work and makes previews stand out.")
        .open("settings.guard")
        .open("settings.page", "Theme")
        .target("kit.segment.theme.Dark")
        .action("Click \"Dark\".")
        .missing(kOnTheme)
        .on_click()
        .press("kit.segment.theme.Dark")
        .sharp();

    t.step("Custom", "Custom uses the colours from \"Custom palette\" on this page.")
        .open("settings.guard")
        .open("settings.page", "Theme")
        .target("kit.segment.theme.Custom")
        .action("Click \"Custom\".")
        .missing(kOnTheme)
        .on_click()
        .press("kit.segment.theme.Custom")
        .sharp();

    t.step("Custom palette",
           "Each row sets the colour of 1 part of the window: Background, Panels, Text, Editor, Editor text and "
           "Dividers. The other rows, such as Models and Textures, are the colours of asset types. Click a colour to "
           "change it. This also switches the theme to Custom.")
        .open("settings.guard")
        .open("settings.page", "Theme")
        .target("kit.section.Custom palette")
        .missing(kOnTheme);

    t.step("Undo your colours",
           "\"Reset custom palette\" returns the custom colours to their defaults. RUT remembers your palette during "
           "this tutorial and restores it at the end.")
        .open("settings.guard")
        .open("settings.page", "Theme")
        .target("settings.theme.reset_palette")
        .missing(kOnTheme);

    t.step("More colors",
           "This section has more colour options. \"Theme\" is a list of ready-made looks. A colorway is a named set "
           "of colours. \"Customize colorway\" lets you change the accent, backgrounds and text, and \"Save colorway\" "
           "keeps the result. Changes in this section stay after the tutorial, so only look for now.")
        .open("settings.page", "Theme")
        .target("kit.section.More colors")
        .missing(kOnTheme);

    t.step("Colours in lists",
           "\"Table column colors\" gives each column of a list its own tint. \"Asset type colors\" sets a colour for "
           "each kind of asset. Both have a reset button. \"Restore default theme\" brings back the original look.")
        .open("settings.page", "Theme")
        .target("kit.section.More colors")
        .focus("settings.body")
        .missing(kOnTheme);
}

RSR_TUTORIAL("settings.keymap", "settings", "Keyboard shortcuts", "Look up, change, share and reset the keys.")
{
    t.step("The Keymap page",
           "A shortcut is a key or key combination that runs a command. This page lists all of them. This tutorial "
           "does not change your keys.")
        .open("settings.page", "Keymap")
        .target("settings.category.Keymap")
        .focus("settings.body")
        .missing(kInList);

    t.step("Find a shortcut",
           "The search finds actions by name or by key. Type part of the action's name, or a key such as Ctrl+Z to see "
           "what uses it.")
        .open("settings.page", "Keymap")
        .target("settings.keys.search")
        .focus("settings.body")
        .action("Type undo in \"Search actions or keys\".")
        .missing(kOnKeymap)
        .on_edit()
        .type("settings.keys.search", "undo");

    t.step("Read the table",
           "Each module has its own section. \"Action\" is what happens and \"Shortcut\" is the key. Rows marked "
           "\"(fixed)\" cannot be changed.")
        .open("settings.page", "Keymap")
        .target("settings.body")
        .missing(kBody);

    t.step("Change a key",
           "To change a key, click it in the Shortcut column and press the new keys. Esc cancels. Backspace leaves the "
           "action without a key. Right-click to add a second shortcut to the same action.")
        .open("settings.page", "Keymap")
        .target("settings.body")
        .missing(kBody);

    t.step("Keys used twice",
           "If another action uses the same key, the row says \"Also used by\" and its name. Choose a different key if "
           "you need both actions on the same page.")
        .open("settings.page", "Keymap")
        .target("settings.body")
        .missing(kBody);

    t.step("Reset 1 key", "A row you changed gets a reset button. It restores the default key of that action only.")
        .open("settings.page", "Keymap")
        .target("settings.body")
        .missing(kBody);

    t.step("Reset everything",
           "\"Reset all\" restores every default key. Your own changes are lost, so use \"Export...\" first if you "
           "want to keep them.")
        .open("settings.page", "Keymap")
        .target("settings.keys.reset")
        .missing(kOnKeymap);

    t.step("Save or share your keys",
           "\"Export...\" writes your keys to a file, and \"Import...\" reads such a file. Use them to take your keys "
           "to another computer.")
        .open("settings.page", "Keymap")
        .target("settings.keys.export")
        .focus("settings.keys.import")
        .missing(kOnKeymap);

    t.step("Presets",
           "The list next to the search has ready-made sets of keys. A preset is applied as soon as you choose it, so "
           "export your own keys first.")
        .open("settings.page", "Keymap")
        .target("settings.keys.preset")
        .missing(kOnKeymap);
}

RSR_TUTORIAL("settings.paths", "settings", "Game and tool paths", "What each path is for and when you need it.")
{
    t.step("Why paths matter",
           "RUT does a lot by itself, but some work needs your game files or another program. This page tells RUT "
           "where they are. Changes you make during this tutorial are undone at the end.")
        .open("settings.guard")
        .open("settings.page", "Paths")
        .target("settings.category.Paths")
        .focus("settings.body")
        .missing(kInList);

    t.step("Game folder",
           "Mark the game that you build for. Each game keeps its own folder, which RUT finds by itself in most cases. "
           "All of RUT follows the choice at once. When that game is not on this computer, RUT never uses the files of "
           "another game in its place.")
        .open("settings.page", "Paths")
        .target("settings.path.Game folder")
        .missing(kOnPaths);

    t.step("Source games",
           "RUT ports assets from your own files of older games. It finds an installed game by itself. Press Add folder to choose "
           "another folder with the game, its packed files or its unpacked files. The folder at the top counts first.")
        .open("settings.page", "Paths")
        .target("settings.path.Titanfall 2")
        .missing(kOnPaths);

    t.step("How to set a path",
           "Click the folder icon at the right of a field and choose the file or folder. You can also paste a path into "
           "the field. The label changes to \"Found\" when the path is right.")
        .open("settings.page", "Paths")
        .target("settings.path.Game folder")
        .missing(kOnPaths);

    t.step("Python", "Python is a programming language. Some RUT tools are Python scripts. RUT "
                     "brings its own Python, so leave this empty unless you want another one.")
        .open("settings.page", "Paths")
        .target("settings.path.Python")
        .missing(kOnPaths);

    t.step("Blender", "Blender is a free 3D modelling program. RUT can send models to it. Set its path in the Blender "
                      "panel.")
        .open("settings.page", "Paths")
        .target("settings.path.Blender")
        .missing(kOnPaths);

    t.step("Decoders",
           "A decoder reads compressed data. Some packages of later games need the Oodle library, and the Miles "
           "decoder plays game sound. RUT looks for both in the game folder. Files that use Zstd open without these.")
        .open("settings.page", "Paths")
        .target("settings.path.Oodle library")
        .focus("settings.path.Miles decoder")
        .missing(kOnPaths);

    t.step("Missing packages",
           "An open package can depend on other packages. When you have packages open in ReSearch, \"Find missing "
           "packages\" helps you find the ones it needs.")
        .open("settings.page", "Paths")
        .target("kit.button.Find missing packages")
        .missing(kOnPaths);
}

RSR_TUTORIAL("settings.export", "settings", "Export options", "Choose what is written when you export assets.")
{
    t.step("What export means",
           "Export writes assets from a game package to normal files on your disk. These options are the defaults for "
           "exports from ReSearch. Your own choices come back when this tutorial ends.")
        .open("settings.guard")
        .open("settings.page", "Export")
        .target("settings.category.Export")
        .focus("settings.body")
        .missing(kInList);

    t.step("Export scope",
           "The scope sets how much is written. \"Automatic\" lets RUT choose. \"Selected assets only\" writes only "
           "what you selected. \"Rig + animations\" also adds the skeleton and animations. \"All referenced assets\" "
           "adds everything the asset uses.")
        .open("settings.guard")
        .open("settings.page", "Export")
        .target("settings.export.scope")
        .missing(kOnExport);

    t.step("Model format",
           "\"Output format\" is the file type for models. \"Native files\" keeps the game format. CAST and SMD are for 3D "
           "programs. The QC choices also write the text file that a model compiler needs.")
        .open("settings.guard")
        .open("settings.page", "Export")
        .target("settings.export.model_format")
        .missing(kOnExport);

    t.step("Texture format",
           "A texture is an image used on a surface. PNG opens in any image program. DDS keeps the game's compression. "
           "\"Metadata JSON\" writes only information about the texture.")
        .open("settings.guard")
        .open("settings.page", "Export")
        .target("settings.export.texture_format")
        .action("Choose a format in the list.")
        .missing(kOnExport)
        .on_edit();

    t.step("Mips",
           "Mips are smaller copies of a texture, used when a surface is far away. \"Export all texture mips\" writes "
           "all of them. Leave it off if you only want the full-size image.")
        .open("settings.guard")
        .open("settings.page", "Export")
        .target("settings.export.mips")
        .action("Click the option to change it.")
        .missing(kOnExport)
        .on_edit();

    t.step("Export files unconverted",
           "This saves each file exactly as it is in the package. Normal work does not need it.")
        .open("settings.guard")
        .open("settings.page", "Export")
        .target("settings.export.raw")
        .missing(kOnExport);

    t.step("The preview matters",
           "Models are exported with the skin and level of detail (LOD) that you see in the preview, so check it "
           "before you export.")
        .open("settings.page", "Export")
        .target("settings.body")
        .missing(kBody);
}

RSR_TUTORIAL("settings.preview", "settings", "Preview options", "Frame rate, free roam and the 3D background.")
{
    t.step("The Preview page", "These options apply to the 3D views. Your own choices come back when this tutorial ends.")
        .open("settings.guard")
        .open("settings.page", "Preview")
        .target("settings.category.Preview")
        .focus("settings.body")
        .missing(kInList);

    t.step("VSync",
           "VSync matches the frame rate to your monitor's refresh. This prevents tearing and can reduce the work for "
           "the graphics card.")
        .open("settings.guard")
        .open("settings.page", "Preview")
        .target("settings.preview.vsync")
        .action("Click \"VSync\".")
        .missing(kOnPreview)
        .on_edit();

    t.step("Limit the frame rate",
           "\"Limit animation preview FPS\" sets the highest number of frames drawn per second (FPS). This option is "
           "off while VSync is on.")
        .open("settings.guard")
        .open("settings.page", "Preview")
        .target("settings.preview.limit")
        .missing(kOnPreview);

    t.step("Maximum FPS", "This is the value of the limit. A higher number looks smoother but uses more power.")
        .open("settings.guard")
        .open("settings.page", "Preview")
        .target("settings.preview.fps")
        .missing(kOnPreview);

    t.step("Free roam",
           "In free roam you fly through a 3D view with W, A, S and D. This option sets which mouse button you hold to "
           "look around.")
        .open("settings.guard")
        .open("settings.page", "Preview")
        .target("settings.preview.free_roam")
        .missing(kOnPreview);

    t.step("3D background", "This is the colour behind the model. Pick one that contrasts with the model.")
        .open("settings.guard")
        .open("settings.page", "Preview")
        .target("settings.preview.background")
        .missing(kOnPreview);
}

RSR_TUTORIAL("settings.programs", "settings", "Blender and file types", "Send models to Blender and open files from Windows.")
{
    t.step("The Blender page",
           "Blender is a free 3D modelling program. RUT can send a model to it directly, so you do not have to export "
           "and import files yourself.")
        .open("settings.page", "Blender")
        .target("settings.category.Blender")
        .focus("settings.body")
        .missing(kInList);

    t.step("Layout",
           "This switch sets how the Blender controls are arranged. It only changes the look. Your own choice comes "
           "back at the end.")
        .open("settings.guard")
        .open("settings.page", "Blender")
        .target("kit.segmented.blender-layout")
        .action("Click another layout.")
        .missing(kOnBlender)
        .on_edit();

    t.step("Connection settings",
           "\"Blender connection and transfer settings\" opens the connection options. You need Blender on this "
           "computer to use them, so this tutorial only shows where they are.")
        .open("settings.page", "Blender")
        .target("kit.button.Blender connection and transfer settings")
        .missing(kOnBlender);

    t.step("The Files page", "This page sets how RUT opens files from Windows.")
        .target("settings.category.Files")
        .focus("settings.body")
        .action("Click \"Files\".")
        .missing(kInList)
        .on_click()
        .press("settings.category.Files");

    t.step("File associations",
           "With a file association, double-clicking an RPAK, VPK or Miles bank file in Windows opens it in RUT. "
           "\"File associations...\" lets you set this up. It changes a Windows setting, so only use it if you want "
           "that.")
        .open("settings.page", "Files")
        .target("kit.button.File associations...")
        .missing(kOnFiles);
}
}
