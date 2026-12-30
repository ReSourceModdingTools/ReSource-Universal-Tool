// Home and shell tutorials: the Home page, the module ribbon and tabs, the all-modules grid, the menu bar, the command
// search, the status bar and notifications. Contract: research/tutorials/API.md. Ids and request handlers: home_page,
// module_grid_popup and shell_tutorial in app/universal.cpp; menu, status_bar and shell_tutorial in
// engine/imgui_gui_shell.cpp; engine/ui_command_palette.cpp. A step never waits for an action that leaves the Home page,
// because the tutorial could not see it. Pins, ribbon, status bar and popups go back when a tutorial ends.
#include "foundation/ui_tutorial.hpp"

namespace
{
constexpr const char *kOnHome = "This is on the Home page. Scroll down if you cannot see it.";
constexpr const char *kInRibbon = "This is in the module ribbon under the menu bar. In tabs mode, the tabs are shown "
                                  "there instead.";
constexpr const char *kInGrid = "This is in the \"All modules\" grid. Click \"Modules\" in the ribbon to open it.";
constexpr const char *kInMenuBar = "This is in the menu bar at the very top of the window.";
constexpr const char *kInMenuRight = "This is at the right end of the menu bar. It is hidden when the window is very "
                                     "narrow.";
constexpr const char *kInStatus = "The status bar runs along the bottom edge. \"Status bar\" in the View menu shows it.";
constexpr const char *kInPalette = "The command search box is near the top of the window. Press F3 or Ctrl F to open it.";
constexpr const char *kInModuleMenu = "Right-click a module to open this menu.";

RSR_TUTORIAL("home.start", "home", "Start here: find your way around", "What RUT does, what Home shows and how to get "
                                                                       "around.")
{
    t.step("Welcome to RUT",
           "RUT is short for ReSource Universal Tool. It opens, edits, converts and builds files for games based on "
           "the Source engine, such as TF|2 and Apex. The work is divided into modules, and each module has its own "
           "page for 1 kind of work, such as models, sound or maps.")
        .sharp();

    t.step("The Home page",
           "You are on Home, the best starting point when you are not sure where to go. From top to bottom it has a "
           "search field, quick actions, your recent project, every module and the list of tutorials.")
        .target("kit.search.##home-search")
        .missing(kOnHome)
        .sharp();

    t.step("Search for a module",
           "You do not need to know what a module is called. Type a word for what you want to do, and the cards below "
           "narrow to the modules that match by name, group or description.")
        .target("kit.search.##home-search")
        .focus("home.modules")
        .action("Click the field and type maps.")
        .missing(kOnHome)
        .on_edit()
        .type("kit.search.##home-search", "maps");

    t.step("Read a module card",
           "Each card shows the module's icon, its name and a short description. Clicking a card opens that module. "
           "Stay on Home for now.")
        .target("home.modules")
        .missing(kOnHome);

    t.step("Show every module again",
           "While there is text in the field, only matching modules are shown. Clear it to see them all.")
        .target("kit.search.##home-search")
        .focus("home.modules")
        .action("Delete the text in the field.")
        .missing(kOnHome)
        .on_edit()
        .type("kit.search.##home-search", "");

    t.step("Quick actions",
           "These 4 buttons are shortcuts to common starting points. \"Browse packages\" opens ReSearch, \"New project\" "
           "opens Project, \"Open map\" opens ReBuild and \"Port assets\" opens RePort. They only open the page. Nothing "
           "is created until you choose something there.")
        .target("home.quick")
        .missing(kOnHome);

    t.step("The module ribbon",
           "The ribbon stays on screen on every page. Each icon is a module, and the highlighted one is the page you "
           "are on. \"Home\" at the left always brings you back here.")
        .open("shell.layout.set", "ribbon")
        .target("shell.ribbon.home")
        .missing(kInRibbon)
        .sharp();

    t.step("Every module in 1 place",
           "\"Modules\" opens a grid of all modules, grouped by topic.")
        .open("shell.layout.set", "ribbon")
        .target("shell.ribbon.modules")
        .action("Click \"Modules\" in the ribbon.")
        .missing(kInRibbon)
        .on_state("shell.modules.grid.open")
        .request("shell.modules.grid.show");

    t.step("The grid",
           "The headings name each group, such as MODELS or EDITORS. Click a module to open it. Press Esc or click "
           "outside to close the grid.")
        .open("shell.modules.grid.show")
        .target("shell.modules.grid")
        .missing(kInGrid);

    t.step("Search for anything",
           "The search box in the menu bar finds commands, modules, settings and loaded assets. F3 or Ctrl F opens it "
           "from any page.")
        .target("shell.search")
        .action("Click \"Search\" in the menu bar.")
        .missing(kInMenuRight)
        .on_state("shell.palette.open")
        .request("shell.palette.show", "");

    t.step("The search box",
           "Type here, move through the results with the Up and Down keys, and press Enter to run the selected one. "
           "Esc closes the box. The \"Command search\" tutorial covers this in detail.")
        .open("shell.palette.show", "")
        .target("shell.palette")
        .missing(kInPalette);

    t.step("What is RUT doing now?",
           "The status bar runs along the bottom edge. Its middle part shows the last message or the work in progress. "
           "If RUT seems busy, look here first.")
        .open("shell.status.show")
        .target("shell.status.job")
        .missing(kInStatus);

    t.step("Tutorials for every module",
           "This list holds the tutorials of every module and shows how many you have finished. Each module has a "
           "\"Start here\" tutorial. Pick the module you need and begin with that one.")
        .target("home.tutorials")
        .missing(kOnHome);
}

RSR_TUTORIAL("home.page", "home", "The Home page in detail", "Search, quick actions, recent work and module cards.")
{
    t.step("The module search",
           "The field under \"What do you want to do?\" filters the module cards on this page. It searches module "
           "names, groups and descriptions, and ignores upper and lower case.")
        .target("kit.search.##home-search")
        .missing(kOnHome);

    t.step("Search by task",
           "Try a task instead of a name. Typing textures finds the module that packs texture sheets.")
        .target("kit.search.##home-search")
        .focus("home.modules")
        .action("Type textures in the field.")
        .missing(kOnHome)
        .on_edit()
        .type("kit.search.##home-search", "texture");

    t.step("Open the first match",
           "With the cursor in the field, Enter opens the first card still shown. It is the fastest way to a module "
           "when you know part of its name. You do not need to press Enter now.")
        .target("home.modules")
        .missing(kOnHome);

    t.step("The F3 hint",
           "The F3 at the right end of the field is a reminder. F3 opens the command search, which covers more than "
           "modules. To type in this field, click it.")
        .target("kit.search.##home-search")
        .missing(kOnHome);

    t.step("Clear the field", "When the field is empty, every module is shown.")
        .target("kit.search.##home-search")
        .focus("home.modules")
        .action("Delete the text in the field.")
        .missing(kOnHome)
        .on_edit()
        .type("kit.search.##home-search", "");

    t.step("Browse packages",
           "Game files are stored in packages, such as RPAK and VPK files. \"Browse packages\" opens ReSearch, where "
           "you can open packages and look inside them.")
        .target("home.quick")
        .missing(kOnHome);

    t.step("New project",
           "\"New project\" opens the Project page. A project keeps track of your files and the tools that made them. "
           "To create one, choose \"New project...\" in the Project menu on that page.")
        .target("home.quick")
        .missing(kOnHome);

    t.step("Open map and Port assets",
           "\"Open map\" opens ReBuild, the map editor. \"Port assets\" opens RePort, which converts files from "
           "another game version so that your game can use them.")
        .target("home.quick")
        .missing(kOnHome);

    t.step("Recent work",
           "RECENT shows the project file you used last and its folder. Click the row to open that project on the "
           "Project page.")
        .target("home.recent")
        .missing("The row under RECENT appears once RUT has a project file. There is none yet.");

    t.step("Module cards",
           "MODULES shows a card for each module. The coloured edge is the module's own colour, which you also see on "
           "its page. Click a card to open the module.")
        .target("home.modules")
        .missing(kOnHome);

    t.step("The card menu",
           "Right-click a card for more choices: pin the module to the tabs, switch between ribbon and tabs, or open "
           "the \"All modules\" grid.")
        .target("home.module.redesign")
        .action("Right-click the ReDesign card.")
        .missing(kOnHome)
        .on_state("shell.module_menu.open")
        .request("shell.module_menu.show", "redesign");

    t.step("Tutorials on Home",
           "TUTORIALS is the last part of the page. Click a module name to show its tutorials. The tutorial \"How "
           "tutorials work\" explains this list.")
        .target("home.tutorials")
        .missing(kOnHome);
}

RSR_TUTORIAL("home.ribbon", "home", "Module ribbon and tabs", "2 ways to show the modules, and how to hide the row.")
{
    t.step("Ribbon or tabs",
           "RUT can show its modules in 2 ways. The ribbon has a large icon for every module. Tabs are a thinner row "
           "with only the modules you pinned. Your own choice comes back when this tutorial ends.")
        .open("shell.layout.keep")
        .sharp();

    t.step("The ribbon",
           "Each entry is an icon with the module name under it. Click one to open that module. In a narrow window, "
           "the ribbon continues on a second row.")
        .open("shell.layout.set", "ribbon")
        .target("shell.ribbon.modules")
        .focus("shell.ribbon.home")
        .missing(kInRibbon)
        .sharp();

    t.step("The Home button", "\"Home\" is always the first entry. It opens the Home page from anywhere.")
        .open("shell.layout.set", "ribbon")
        .target("shell.ribbon.home")
        .missing(kInRibbon);

    t.step("Settings",
           "\"Settings\" is at the right end. It holds the options for all of RUT and has its own tutorials.")
        .open("shell.layout.set", "ribbon")
        .target("shell.ribbon.settings")
        .missing(kInRibbon);

    t.step("The right-click menu",
           "Every entry has a right-click menu with choices for that module and for the row.")
        .open("shell.layout.set", "ribbon")
        .target("shell.ribbon.redesign")
        .action("Right-click \"ReDesign\" in the ribbon.")
        .missing(kInRibbon)
        .on_state("shell.module_menu.open")
        .request("shell.module_menu.show", "redesign");

    t.step("Pin a module",
           "\"Pin to tabs\" adds the module to the row of tabs. If it is already pinned, the entry reads \"Unpin from "
           "tabs\". Pins only matter in tabs mode.")
        .open("shell.module_menu.show", "redesign")
        .target("shell.module_menu.pin")
        .missing(kInModuleMenu);

    t.step("Switch to tabs",
           "This entry switches the whole row. In ribbon mode it reads \"Show modules as tabs\".")
        .open("shell.module_menu.show", "redesign")
        .target("shell.module_menu.mode")
        .action("Click \"Show modules as tabs\".")
        .missing(kInModuleMenu)
        .on_state("shell.tabs")
        .request("shell.layout.set", "tabs");

    t.step("Tabs mode",
           "The row now shows your pinned modules and the module you are in. The \"All modules\" grid button at the "
           "end leads to the rest. There is no Home tab. To reach Home, right-click a tab and click \"Home\", or "
           "search for Home with F3 or Ctrl F.")
        .open("shell.layout.set", "tabs")
        .sharp();

    t.step("Hide the row",
           "The small arrow in the menu bar hides the whole row, which gives the page more room.")
        .target("kit.icon_button.module-visibility")
        .action("Click the arrow after the last menu.")
        .missing(kInMenuBar)
        .on_state("shell.collapsed")
        .request("shell.layout.set", "hidden");

    t.step("While the row is hidden",
           "A grid icon appears next to the arrow. It opens \"All modules\", so you can still switch pages.")
        .open("shell.layout.set", "hidden")
        .target("kit.icon_button.module-picker")
        .missing("The grid icon is in the menu bar next to the arrow. It is only there while the row is hidden.");

    t.step("Show the row again",
           "The same arrow brings the row back. So does \"Module ribbon\" in the View menu.")
        .target("kit.icon_button.module-visibility")
        .action("Click the arrow again.")
        .missing(kInMenuBar)
        .on_state("shell.ribbon")
        .request("shell.layout.set", "ribbon");

    t.step("Module keys",
           "Ctrl 1 to Ctrl 9 open the first 9 modules from the keyboard, in the same order as the ribbon.")
        .open("shell.layout.set", "ribbon")
        .target("shell.ribbon.modules")
        .missing(kInRibbon);
}

RSR_TUTORIAL("home.grid", "home", "The All modules grid", "Filter the modules, pin them and choose between ribbon and "
                                                          "tabs.")
{
    t.step("Open the grid", "The grid lists every module with a short description. You can open it from any page.")
        .open("shell.layout.set", "ribbon")
        .target("shell.ribbon.modules")
        .action("Click \"Modules\" in the ribbon.")
        .missing(kInRibbon)
        .on_state("shell.modules.grid.open")
        .request("shell.modules.grid.show");

    t.step("Groups",
           "Modules are grouped by the kind of work. BROWSE is for looking at game files. ASSETS, MODELS and SHADERS "
           "AND MATERIALS are for making and converting them. EDITORS change maps, interfaces, sound and scripts.")
        .open("shell.modules.grid.show")
        .target("shell.modules.grid")
        .missing(kInGrid);

    t.step("Filter the grid",
           "Type part of a name, description or group. Only the matches stay.")
        .open("shell.modules.grid.show")
        .target("kit.search.##module-filter")
        .action("Type audio in \"Filter modules\".")
        .missing(kInGrid)
        .on_edit()
        .type("kit.search.##module-filter", "audio");

    t.step("Open a module",
           "Clicking a name opens that module and closes the grid. Enter opens the first match. For now, stay here.")
        .open("shell.modules.grid.show")
        .target("shell.modules.grid")
        .missing(kInGrid);

    t.step("Pin from the grid",
           "The pin at the right of a module adds it to the tabs. Click it again to remove it. Pins you change here "
           "are restored when the tutorial ends.")
        .open("shell.layout.keep")
        .open("shell.modules.grid.show")
        .target("shell.modules.pin.redesign")
        .action("Click the pin next to ReDesign.")
        .missing("The pin is at the right of the ReDesign row in the grid. Clear \"Filter modules\" to see that row.")
        .on_click()
        .press("shell.modules.pin.redesign");

    t.step("Ribbon or Tabs",
           "This switch sets how modules are shown under the menu bar. \"Ribbon\" shows all of them. \"Tabs\" shows "
           "only the pinned ones.")
        .open("shell.layout.keep")
        .open("shell.modules.grid.show")
        .target("kit.segmented.##switcher")
        .action("Click \"Tabs\".")
        .missing(kInGrid)
        .on_state("shell.tabs")
        .request("shell.layout.set", "tabs");

    t.step("Back to the ribbon", "The change takes effect at once, so you can compare the 2 layouts.")
        .open("shell.layout.keep")
        .open("shell.modules.grid.show")
        .target("kit.segmented.##switcher")
        .action("Click \"Ribbon\".")
        .missing(kInGrid)
        .on_state("shell.ribbon")
        .request("shell.layout.set", "ribbon");

    t.step("More choices",
           "Right-click a module in the grid for the same menu as in the ribbon. Press Esc to close the grid.")
        .open("shell.modules.grid.show")
        .target("shell.modules.open.atlas")
        .missing(kInGrid);
}

RSR_TUTORIAL("home.menus", "home", "The menu bar", "What the File, Edit, View, Window, Help and Tutorials menus contain.")
{
    t.step("The menu bar",
           "The menus at the top are the same on almost every page. The File and Edit menus work on packages in "
           "ReSearch. Other modules have their own menus on their page.")
        .target("shell.menu.file")
        .missing(kInMenuBar)
        .sharp();

    t.step("Open the File menu", "Click a menu to open it. Press Esc or click elsewhere to close it.")
        .target("shell.menu.file")
        .action("Click \"File\".")
        .missing(kInMenuBar)
        .on_click()
        .press("shell.menu.file");

    t.step("The File menu",
           "\"Open packages...\" opens game packages. \"Save patched copy...\" writes your changes to a new file, "
           "which is the safe choice. \"Overwrite original (with backup)...\" replaces the opened file and keeps a "
           "backup. The save entries stay grey until there is a change to save.")
        .target("shell.menu.file")
        .missing(kInMenuBar);

    t.step("More in File",
           "The 2 unload entries close packages without deleting anything on disk. \"Locate dependencies...\" helps "
           "you find packages that an open package needs. \"Exit\" closes RUT.")
        .target("shell.menu.file")
        .missing(kInMenuBar);

    t.step("The Edit menu",
           "\"Find text\" searches the open text. \"Search all VScripts...\" searches the game scripts. \"Command "
           "palette\" opens the command search. \"Preferences\" opens Settings.")
        .target("shell.menu.edit")
        .action("Click \"Edit\" to look at the entries.")
        .missing(kInMenuBar)
        .on_click()
        .press("shell.menu.edit");

    t.step("The View menu",
           "View shows or hides parts of the window: \"Module ribbon\", \"Asset info\", \"Activity\" and \"Status "
           "bar\". A check mark means the part is shown. \"Asset info\" and \"Activity\" are panels on the ReSearch "
           "page.")
        .open("shell.view.keep")
        .target("shell.menu.view")
        .action("Click \"View\".")
        .missing(kInMenuBar)
        .on_click()
        .press("shell.menu.view");

    t.step("Frame rate and theme",
           "Further down in View you can set the preview frame rate and choose \"Dark\", \"Light\" or \"Custom\" "
           "colours. \"Theme and appearance...\" opens the page with all colour options. \"Reset layout\" puts moved "
           "panels back.")
        .target("shell.menu.view")
        .missing(kInMenuBar);

    t.step("The Window menu",
           "Window lists every module, so it is another way to switch pages. \"New window\" starts a second RUT "
           "window. \"Save layout\" stores where your panels are, and \"Load layout\" restores them.")
        .target("shell.menu.window")
        .action("Click \"Window\".")
        .missing(kInMenuBar)
        .on_click()
        .press("shell.menu.window");

    t.step("The Help menu",
           "\"Shortcuts\" opens the list of keys. \"Controls\" opens the preview settings, including the mouse button "
           "for free roam. \"RePackage guide\" opens the RePackage page. \"About and credits\" shows what RUT is built "
           "with.")
        .target("shell.menu.help")
        .action("Click \"Help\".")
        .missing(kInMenuBar)
        .on_click()
        .press("shell.menu.help");

    t.step("The Tutorials menu",
           "You can start any tutorial from this menu. Tutorials for the page you are on come first.")
        .target("shell.menu.tutorials")
        .missing(kInMenuBar);

    t.step("The right side",
           "At the right end are the search box, running jobs, notifications and a gear that opens Settings. The "
           "\"Status, jobs and notifications\" tutorial covers jobs and notifications.")
        .target("shell.search")
        .focus("kit.icon_button.jobs")
        .focus("kit.icon_button.bell")
        .focus("kit.icon_button.gear")
        .missing(kInMenuRight);
}

RSR_TUTORIAL("home.search", "home", "Command search", "Find and run commands, modules, settings and assets by typing.")
{
    t.step("Why use it",
           "RUT has many commands. With the command search you type a few letters instead of looking through menus, on "
           "any page.")
        .target("shell.search")
        .missing(kInMenuRight);

    t.step("Open it", "Press F3 or Ctrl F, or click the search box in the menu bar.")
        .target("shell.search")
        .action("Click \"Search\", or press F3.")
        .missing(kInMenuRight)
        .on_state("shell.palette.open")
        .request("shell.palette.show", "");

    t.step("Type a few letters",
           "You do not need to type a whole word. The best match is at the top of the list.")
        .open("shell.palette.show", "")
        .target("shell.palette.query")
        .focus("shell.palette")
        .action("Type atlas.")
        .missing(kInPalette)
        .on_edit()
        .type("shell.palette.query", "atlas");

    t.step("Choose a result",
           "The Up and Down keys move through the list, and Page Up and Page Down move further. Enter or a click runs "
           "a row. Do not run anything now, because it may leave this page.")
        .open("shell.palette.show", "atlas")
        .target("shell.palette")
        .missing(kInPalette);

    t.step("Only commands",
           "Start with > to see only commands. Assets and other results are hidden.")
        .open("shell.palette.show", "")
        .target("shell.palette.query")
        .focus("shell.palette")
        .action("Type > and then a word, such as > home.")
        .missing(kInPalette)
        .on_edit()
        .type("shell.palette.query", ">home");

    t.step("Only assets",
           "Start with @ to search the assets of the packages open in ReSearch. With no package open, this list is empty.")
        .open("shell.palette.show", "")
        .target("shell.palette.query")
        .focus("shell.palette")
        .action("Type @.")
        .missing(kInPalette)
        .on_edit()
        .type("shell.palette.query", "@");

    t.step("Change the kind with Tab",
           "Without > or @, the Tab key steps through the kinds of results. A small label at the right of the text "
           "shows the current kind.")
        .open("shell.palette.show", "")
        .target("shell.palette")
        .missing(kInPalette);

    t.step("Settings in the list",
           "Some rows are settings and show their current value at the right. Enter changes the value and keeps the "
           "box open, so you can see the result. \"Module switcher\" is an example.")
        .open("shell.palette.show", "Module switcher")
        .target("shell.palette")
        .missing(kInPalette);

    t.step("Keep it open or pin a row",
           "Shift Enter runs a row and keeps the box open. Alt Enter pins a row, so it is easy to find next time.")
        .open("shell.palette.show", "")
        .target("shell.palette")
        .missing(kInPalette);

    t.step("Nothing matches",
           "If you see \"Nothing matches. Try fewer letters.\", delete some letters or try another word for the task.")
        .open("shell.palette.show", "")
        .target("shell.palette")
        .missing(kInPalette);

    t.step("Close it", "Press Esc or F3, or click outside, to close the box. Closing it does not run anything.")
        .open("shell.palette.show", "")
        .target("shell.palette")
        .missing(kInPalette)
        .request("shell.palette.hide");
}

RSR_TUTORIAL("home.status", "home", "Status, jobs and notifications", "See what RUT is doing and read its messages.")
{
    t.step("The status bar",
           "The bar at the bottom tells you what is happening. The left side shows useful keys for the current page. "
           "Your own choice to show or hide the bar is restored at the end.")
        .open("shell.status.show")
        .target("shell.status.job")
        .missing(kInStatus)
        .sharp();

    t.step("The last message",
           "The middle shows the last message in dim text. The text is brighter while RUT is working. When packages "
           "are opening, a small bar shows the progress.")
        .open("shell.status.show")
        .target("shell.status.job")
        .missing(kInStatus);

    t.step("Counts",
           "The right end shows how many packages are open in ReSearch and how many assets they hold. If any assets "
           "are selected, it shows how many.")
        .open("shell.status.show")
        .target("shell.status.job")
        .missing(kInStatus)
        .sharp();

    t.step("Open Jobs", "A job is work that takes a while, such as opening packages. Click the message to see the jobs.")
        .open("shell.status.show")
        .target("shell.status.job")
        .action("Click the message in the status bar.")
        .missing(kInStatus)
        .on_click()
        .request("shell.jobs.show");

    t.step("The Jobs list",
           "The list shows the current work, or \"No running jobs.\" The jobs icon in the menu bar opens the same list "
           "and has a mark while RUT is working. Modules with longer jobs, such as RePort, also have their own list.")
        .target("kit.icon_button.jobs")
        .missing(kInMenuRight);

    t.step("Notifications",
           "When something finishes or goes wrong, a small message appears at the bottom right. Most messages "
           "disappear after 4 seconds. Errors stay until you close them with the x, so you cannot miss them.")
        .target("kit.icon_button.bell")
        .missing(kInMenuRight)
        .sharp();

    t.step("Read them later",
           "The bell keeps past messages. The number on it shows how many are new.")
        .target("kit.icon_button.bell")
        .action("Click the bell.")
        .missing(kInMenuRight)
        .on_click()
        .request("shell.notifications.show");

    t.step("The list of messages",
           "Each message shows its age, such as \"now\" or \"5 min\". \"Clear\" empties the list but does not undo "
           "anything. An empty list reads \"Nothing new.\"")
        .target("kit.icon_button.bell")
        .missing(kInMenuRight);

    t.step("The full log",
           "The Activity panel in ReSearch has the full text of recent messages. Copy text from it when you ask for "
           "help. \"Activity\" in the View menu shows or hides the panel, and \"Open Activity\" in Jobs opens it.")
        .module("research")
        .open("shell.activity.show")
        .target("shell.menu.view")
        .missing(kInMenuBar)
        .sharp();
}

RSR_TUTORIAL("home.tutorials", "home", "How tutorials work", "Start, leave, continue and repeat a tutorial.")
{
    t.step("What a tutorial does",
           "A tutorial highlights part of the page and explains it. The rest is dimmed but still works. You perform "
           "the real action yourself, and the tutorial moves on when it detects it.")
        .sharp();

    t.step("Let RUT do it",
           "Many steps have a \"Do it for me\" button that performs the action while you watch. Actions that write, "
           "install or delete files are always left to you.")
        .sharp();

    t.step("Example files",
           "When a tutorial needs files, it makes small example files in its own folder. Your files are not used. "
           "Settings and fields that the tutorial changed are restored when it ends.")
        .sharp();

    t.step("Where to find them",
           "TUTORIALS on Home lists the modules. The text at the right shows how many tutorials you have finished.")
        .target("home.tutorials")
        .missing(kOnHome);

    t.step("Show a module's tutorials", "Click a module name to show its tutorials. Click it again to hide them.")
        .target("home.tutorials.module.redesign")
        .focus("home.tutorials")
        .action("Click \"ReDesign\" in the list.")
        .missing(kOnHome)
        .on_click()
        .press("home.tutorials.module.redesign");

    t.step("Start, continue or run again",
           "Click a row to start that tutorial. If you left one early, you can continue where you stopped. You can "
           "repeat finished tutorials at any time. Do not start another one now, because that would end this tutorial.")
        .target("home.tutorials")
        .missing(kOnHome);

    t.step("The Tutorials menu",
           "The same lists are in the menu bar on every page. \"Skip tutorial\" in this menu ends the tutorial that is "
           "running. \"Reset all tutorial progress\" marks every tutorial as not started.")
        .target("shell.menu.tutorials")
        .missing(kInMenuBar);

    t.step("The first visit",
           "The first time you open a module, RUT offers its tutorials. You can turn this off in Settings, on the "
           "Interface page, under Tutorials.")
        .target("shell.menu.tutorials")
        .missing(kInMenuBar);
}
}
