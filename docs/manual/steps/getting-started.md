# First start and the main window

Start RUT, let it find your game, and find your way around the window.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md).

## Jobs on this page

- [Start RUT for the first time](#start-rut-for-the-first-time)
- [The home page](#the-home-page)
- [The modules](#the-modules)
- [Go from module to module](#go-from-module-to-module)
- [The menus](#the-menus)
- [Find a command, a setting or an asset](#find-a-command-a-setting-or-an-asset)
- [The status bar and messages](#the-status-bar-and-messages)
- [Follow a job in the job log](#follow-a-job-in-the-job-log)
- [Take a tutorial](#take-a-tutorial)

## Start RUT for the first time

From the downloaded ZIP to a window that knows your game.

1. **What you need.** Windows 10 or 11, 64 bit, with a Direct3D 11 driver, and your own copy of the game. Python and .NET are in the ZIP.
2. **Extract everything.** Extract the whole ZIP into a folder that you can write to. Keep its folders together: the program needs the others.
3. **Start it.** Open `RUT/build/resource_universal.exe`.
4. **The game.** RUT looks for the game itself, and asks only when it does not find it. Then choose the folder of the game. With R5 Reloaded and R5 Valkyrie on your computer, choose the one you build for in the menu bar at the top. You can change the folders later in Settings, on the page Paths. See [Settings: game and tool paths](projects-and-settings.md#settings-game-and-tool-paths).
5. **The first start takes longer.** RUT reads the files of the game once, in the background. The status bar shows how far it is, and you can work meanwhile. Later starts read only what is new or changed.
6. **Where your work is.** RUT makes a folder beside its own, with the same name and the word Workspace behind it. It holds your settings, projects, logs and finished work. If RUT cannot write there, the folder is in your local app data.
7. **Extra programs.** Blender, Ghidra with JDK 21 or newer, RenderDoc and Nsight Systems are optional. Only the jobs that use them need them.

Without the window, `resource_universal.exe setup --game FOLDER` sets the game. A name works too: `setup --game r5r`. See [Command line](../command-line.md).

## The home page

Home is the first page, and every job can start here.

1. **Say what you want to do.** Type in "What do you want to do?". It searches the names and descriptions of all modules. Enter opens the first one it finds.
2. **Start at once.** "Open packages", "New project", "Open map" and "Port assets" start the 4 most used jobs.
3. **Go on where you were.** RECENT lists what you opened last. Click a line to open it again.
4. **Open a module.** Each card under MODULES opens 1 module.
5. **Keep your modules at hand.** Right-click a card and choose "Pin to tabs". The module then stays in the row at the top. "Unpin from tabs" takes it out.
6. **Learn a module.** TUTORIALS lists the lessons of every module.

## The modules

Each module does 1 kind of work.

| Module | What it is for | Steps |
|---|---|---|
| ReSearch | Browse packages and assets | [Finding and exporting](find-and-export.md) |
| RePort | Port and convert packages, models, shaders and materials | [Porting](porting.md) |
| RePackage | Build and edit RPAK packages | [Packages and mods](packages-and-mods.md) |
| ReIgnite | Edit particle effects | [Effects](effects.md) |
| Project | Your files, how they were made and what to make again | [Projects and settings](projects-and-settings.md) |
| ReMDL | Compile and inspect models | [Models](models.md) |
| ReShader | Design and generate shaders | [Materials](materials.md) |
| ReDesign | Design materials, camos and texture sheets | [Materials](materials.md) |
| ReBuild | Edit maps | [Making maps](maps.md) |
| ReInterface | Edit RUI layouts, widgets and use prompts | [Interface](interface.md) |
| ReLocalize | Load, compare, merge and check localization | [Interface](interface.md) |
| ReAudition | Audio banks and events | [Sound](sound.md) |
| ReDirect | Build in-game scenes with actors, animation and sound | [Interactions and scenes](interactions-and-scenes.md) |
| ReWire | Edit and check VScripts | [Scripts and weapons](scripts-and-weapons.md) |
| ReEngineer | Look inside programs, packages and other files | [Finding out what is wrong](diagnostics.md) |
| ReArmory | Weapon configurations, mods and stats | [Scripts and weapons](scripts-and-weapons.md) |
| ReDeploy | Install, order and remove mods and plugins | [Packages and mods](packages-and-mods.md) |
| Settings | Game folders, tools and appearance | [Projects and settings](projects-and-settings.md) |

Some tools are inside a module:

- RePaint, for camos and skins, and the texture sheets are in ReDesign.
- The parameters of shaders are in ReShader.
- The game's own RUI and the use prompts ("Prompts") are tabs of ReInterface, beside "Widget".
- The converter for models is a part of RePort.
- Plugins are in ReDeploy, in the same list as the mods.

ReSync, for networking scripts, has no window yet. See [Command line](../command-line.md#resync-networking-scripts).

## Go from module to module

The row at the top holds your modules.

1. **Open a module.** Click its name. "Home" at the left goes back to the home page, and "Settings" is at the right.
2. **See all of them.** Click "Modules". Type in "Filter modules" to find 1. Esc closes the list.
3. **Choose the look.** "Ribbon" and "Tabs" in that list change how the row looks. As tabs, the row shows the modules that you pinned, and "All modules" opens the rest. Right-click a tab and choose "Home" to go to the home page.
4. **Use the keyboard.** Ctrl 1 to Ctrl 9 open the first 9 modules.
5. **Make room.** The arrow behind the last menu hides the row and shows it again. "Module ribbon" in View does the same.

## The menus

The menus at the top are the same in every module. A module can add its own.

| Menu | What is in it |
|---|---|
| File | "Open packages...", "Save patched copy...", "Overwrite original (with backup)...", "Find missing packages...", "Exit" |
| Edit | "Find text", "Search all VScripts...", "Command palette", "Settings" |
| View | The module row, "Asset info", "Activity", "Status bar", the frame rate, the theme, "Reset layout" |
| Window | Every module, "New window", "Save layout" and "Load layout" |
| Tutorials | The lessons, "Skip tutorial" and "Reset all tutorial progress" |
| Help | "Shortcuts", "Controls", "RePackage guide", "About and credits" |

At the right end are the search, the running jobs, the bell with your messages and the gear for Settings.

## Find a command, a setting or an asset

1 search field reaches everything in RUT.

1. **Open it.** Press F3 or Ctrl F, or click "Search".
2. **Type a few letters.** Commands, settings and assets are in 1 list. If you see "Nothing matches. Try fewer letters.", type less.
3. **Run it.** Up and Down choose a line, and Enter runs it. On a setting, Enter changes its value, which the line shows.
4. **Search 1 kind.** Type `>` first for commands only, or `@` for the assets of the open packages. Tab changes the kind.
5. **Do several.** Shift Enter runs a line and keeps the list open. Alt Enter pins a line to the top.
6. **Close it.** Esc or F3.

Every key is in [Controls and shortcuts](../controls.md).

## The status bar and messages

The bar at the bottom says what RUT does now.

1. **Read it.** The keys that work here are at the left, the last message is in the middle and counts are at the right. A small bar shows the progress of a job.
2. **See the jobs.** Click the message. The list of running jobs opens, or it says "No running jobs.".
3. **Messages.** A message in the corner goes away after 4 seconds. An error stays until you close it with the x.
4. **Read them again.** The bell keeps the messages with their age. "Clear" empties the list.

## Follow a job in the job log

Porting, compiling, packing and building all write to 1 log. It shows what runs, how far it is and what failed.

1. **Open it.** Click the log button in the status bar. Its tip says "Open the job log". When the status bar is off, the button is in the menu bar.
2. **The strip.** While the log is closed, a job shows as 1 line at the bottom: its state, its name and how far it is. Click the line to open the log.
3. **Make it larger.** Drag its top edge.
4. **Read how far a job is.** RUT shows the step, how many items are done and failed, how long the job has run and about how long it still takes.
5. **Choose a job.** The list at the left holds the newest job and the earlier ones. Failed jobs are coloured.
6. **Look at 1 item.** "Everything" shows the whole job. Below it are its items: failed ones first, then those that run. "Find an item" searches them.
7. **See only what is wrong.** Click "Problems" for warnings, errors and stuck items. "All" shows every line again. "Search the log" finds a word.
8. **Follow it.** The text moves with the newest line. After you scroll up, "Go to the newest line and follow" goes back.
9. **Keep the text.** "Copy the lines on show" copies it, and "Open the log file" opens the file itself.
10. **At the end.** A finished job shows a table for each kind of work: how many, the average time and the slowest.
11. **Close it.** Click the x. The job goes on, and you can open the log again at any time, also after the job.

| State | What it means |
|---|---|
| Starting | The job begins |
| Working | It runs |
| Stuck | Nothing has moved for a long time. RUT tells you, but does not stop the job. |
| Done | It worked |
| Failed | It ended with an error. The log says which. |
| Crashed | The program of the job ended by itself |
| Cancelled | You stopped it |

The files are in the workspace, in `logs`, with 1 folder for each job. They are kept for 30 days and up to 2048 MB together, and the oldest go first. To change that, set `jobLogKeepDays` and `jobLogKeepMegabytes` in `universal-settings.json` in the workspace; `null` is no limit. The logs of running jobs always stay.

## Take a tutorial

Each module can show you its work on the page itself.

1. **Start.** The first time you open a module, RUT offers its tutorials. All of them are also on the home page and in the menu Tutorials.
2. **Leave.** "Skip tutorial" in the menu Tutorials ends it. You can go on with it later.
3. **Begin again.** "Reset all tutorial progress" makes every tutorial new.
