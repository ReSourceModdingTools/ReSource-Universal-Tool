# Projects and settings

A project keeps the parts of a mod together and shows what is out of date. Settings holds the options for all of RUT.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md).

## Jobs on this page

- [Projects: your first project](#projects-your-first-project)
- [Projects: move around the graph](#projects-move-around-the-graph)
- [Projects: connect and disconnect](#projects-connect-and-disconnect)
- [Projects: graph, Cards and Table](#projects-graph-cards-and-table)
- [Projects: details of a node](#projects-details-of-a-node)
- [Projects: what is out of date](#projects-what-is-out-of-date)
- [Projects: your own project](#projects-your-own-project)
- [Projects: batch workflow](#projects-batch-workflow)
- [Settings: find your way](#settings-find-your-way)
- [Settings: interface and tutorials](#settings-interface-and-tutorials)
- [Settings: theme and colours](#settings-theme-and-colours)
- [Settings: keyboard shortcuts](#settings-keyboard-shortcuts)
- [Settings: game and tool paths](#settings-game-and-tool-paths)
- [Settings: export options](#settings-export-options)
- [Settings: preview options](#settings-preview-options)
- [Settings: blender and file types](#settings-blender-and-file-types)

## Projects: your first project

Read a project, move a node, disconnect a wire, connect it again and undo.

1. **What a project is.** A project keeps track of your files and what you did with them. If a file changes, Project shows which results must be made again.
2. **A file is a node.** Each box is a node. This node is a picture file, an image node. A file in a project is also called an asset.
3. **A tool is a node too.** This node is a tool job. The Atlas tool read the pictures at its left and combined them into 1 bigger picture.
4. **Results are at the right.** The files a tool made are at its right, so you read the graph from left to right.
5. **Move a node.** Drag an image node to another place, then release the mouse button. You can move nodes wherever you like. This only changes the layout of the graph, not your files.
6. **Disconnect a wire.** Drag the end of a wire off the Atlas node and release it over an empty place. The line between 2 nodes is a wire. It shows which file the tool reads. To disconnect it, drag its end off the tool.
7. **What changed.** The job now says "Wires changed". Nothing was run and no file was changed. The new wires are used the next time you run the job.
8. **Connect it again.** Drag from the dot at the right of an image node to the Atlas node. The dot at the right of a file node is its output port. Drag from it to a tool to connect them.
9. **Undo.** Put the pointer over the graph and press Ctrl+Z. Each move and each wire change is 1 undo step. Ctrl+Z works while the pointer is over the graph.
10. **Look at a file.** Click the `icon_star.png` node. The panel at the right shows the details of the node you click.
11. **Run what is out of date.** This button runs the jobs whose results are out of date.

## Projects: move around the graph

Pan, zoom, select, frame and group nodes.

1. **Pan.** Drag an empty place of the graph. Drag an empty place to move the whole graph. Dragging with the middle mouse button does the same, even over a node.
2. **Zoom.** Turn the mouse wheel over the graph. Turn the mouse wheel to zoom in and out.
3. **See everything again.** Click the frame button. F or Home brings all nodes back into view. This button does the same.
4. **Select a node.** Click this Atlas node. Click a node to select it. Its wires stand out and its details appear at the right.
5. **Select more nodes.** Hold Shift or Ctrl and click to add a node to the selection or remove it. Hold Shift or Ctrl and drag over an empty place to select nodes with a box. Ctrl+A selects all. Selected nodes move together.
6. **Show only 1 node.** Double-click an image node. Double-click a node to show only that node and what belongs to it. In a large project this is easier to read.
7. **Go back to all nodes.** Put the pointer over the graph and press F. F shows all nodes again.
8. **Group a workflow.** Put the pointer over the graph, press Tab. A workflow is a set of nodes joined by wires. Tab draws a frame around each workflow, or removes the frames.
9. **Menus.** Right-click a node, then an empty place. Right-click to open a menu. On a node it has "Focus selection" and "Automatic position". On an empty place it has "Frame all", "Show every node" and "Arrange automatically".
10. **The Node menu.** Click "Node". The "Node" menu at the top also has many of these actions, such as "Undo", "Redo" and "Frame all".

## Projects: connect and disconnect

Add a file to a job, replace a file and learn which wires are fixed.

1. **An unused file.** No wire leaves an image node. It is in the project, but no job reads it.
2. **Add it to a job.** Drag from the dot at the right of an image node to the Atlas node that made icons.dds. A tool that reads a list of files can take another one. While you drag, nodes that cannot take the wire are dimmed.
3. **Select a wire.** Click the wire from an image node to the Atlas node. You can also disconnect a wire with the keyboard. First select the wire.
4. **Delete the wire.** Keep the pointer over the graph and press Delete. Press Delete to disconnect the selected wire. This removes only the wire, never the file.
5. **Replace a file.** Drag from an image node to the end of a wire. If you drop a wire on an input that already has one, the new file replaces the old file as that input.
6. **Drop on an empty place.** Drag from the dot of an image node to an empty place. Press Escape to close the list. If you release a new wire over an empty place, a search list opens. There you choose what to connect it to.
7. **Fixed wires.** Some wires cannot be moved. They are thinner and end in a small bar. The Atlas tool writes to a folder and picks the file names itself, so its output wires are fixed. Point at a wire to read why.
8. **Output wires.** Some tools write to a file that you name. You can drag the output wire of such a tool to another file that was made by a tool. A file that no tool made cannot be overwritten this way.
9. **Files that name other files.** Some files hold the name of another file, for example a material that names its texture. If you move such a wire, RUT edits that file, so do this only when you want the file to change. Undo restores it.
10. **Undo and redo.** Put the pointer over the graph and press Ctrl+Z. Ctrl+Z undoes a change. Ctrl+Shift+Z or Ctrl+Y redoes it.
11. **Restore the original wires.** Right-click a tool node and choose "Restore recorded wires". The job then has the wires it had when it ran.

## Projects: graph, Cards and Table

See the same files in 3 ways and find a file by name.

1. **3 views.** This switch changes how the project is shown. The files stay the same.
2. **Cards.** Click "Cards". Cards shows only the files, not the tools. Textures have a small picture.
3. **Find a file.** Type part of what you are looking for. Type part of a name to see only the files that match.
4. **Clear the filter.** Delete the text in the field. Empty the field to see all files again.
5. **From a card to the graph.** Click a card to select the file. Double-click it to show that file in the graph.
6. **Table.** Click "Table". Table shows 1 file per row, with "Asset", "Type", "Status" and "Inputs". "Inputs" is the number of files it was made from.
7. **Search the table.** The same field works in the table. Double-click a row to show the file in the graph.
8. **Back to the graph.** Click "Graph". The graph shows how files and tools are connected.

## Projects: details of a node

Use the Node, History and Verification tabs.

1. **A tool job.** For a job, the panel shows the action, the status, the start time, and the inputs and outputs.
2. **Run again.** "Run again" runs this job once more.
3. **Run from here.** This button runs the job and then each job that uses its results.
4. **Copy command.** Every job runs as a command. This button copies that command, so you can use it in a terminal.
5. **A file.** For a file, the panel shows a preview, the status and the nodes that depend on it.
6. **Send to.** "Send to" opens the file in another module. RUT checks the file first. The buttons work only when the status is Ready.
7. **File verification.** RUT stores a SHA-256 for each file. This is a code calculated from the contents of the file. If the contents change, the code changes too.
8. **Depends on and Used by.** "Depends on" lists what this file was made from. "Used by" lists what was made from it.
9. **The History tab.** Click the History tab. History lists the jobs that belong to the file. Click a job to open it. "All jobs" lists every job in the project.
10. **The Verification tab.** Click the Verification tab. Verification shows the recorded SHA-256 code of the file and its current one. If they differ, the file has changed.
11. **Refresh file status.** This button checks all files again. Use it after you change files outside RUT.

## Projects: what is out of date

Find changed files and decide what to run again.

1. **Status colours.** Each node has a status. The row above the graph explains the colours: Ready, Edited, Needs rerun, Running and Failed.
2. **An edited file.** This picture has changed since the project recorded it. RUT calls this "Edited outside RUT".
3. **What that means for results.** badges.dds was made from the old picture, so it says "Needs rerun".
4. **A result that is up to date.** icons.dds does not use the edited picture, so it stays Ready. You only rerun what is needed.
5. **Compare.** Click "Compare". "Compare" opens the Verification tab. There you see that the recorded code and the current code differ.
6. **Keep this edit.** If you want to keep the edit, "Keep this edit" records the file as it is now. If the edit was a mistake, put the old file back and refresh the status.
7. **Run outdated jobs.** The button at the top counts the jobs that are out of date. It asks before it runs them.
8. **Run from here.** Shift+R with the pointer over the graph runs the selected node and everything after it. The Node menu has this action too.
9. **Failed jobs.** A job that did not finish correctly has the status Failed. Select it to read its details, fix the cause, then use "Run again".

## Projects: your own project

Create a project, bring in files and add tools.

1. **The Project menu.** Click "Project". "New project..." creates a project file. "Open project..." opens an existing project. "Refresh file status" checks all files.
2. **A project fills itself.** You do not have to add each file by hand. When you use a tool in another module, its job is recorded in the open project.
3. **The Add menu.** Click "Add". "Import assets..." adds files. "Import folder..." adds a whole folder. This menu also lists the tools.
4. **Drop files.** You can also drag files from Windows Explorer and drop them on Project.
5. **Add node.** This list shows the tools you can use. Click a tool to open its module. Do the work there, and the job appears in the graph.
6. **Search the list.** Type part of what you are looking for. Type part of a name to find a tool.
7. **Clear the search.** Delete the text in the field. Empty the field to see all tools again.
8. **Search from the graph.** This button, or Shift+A with the pointer over the graph, puts the text cursor in the search field at the left.
9. **Jobs.** Click this job. Jobs lists what was run. Click a job to select it in the graph.
10. **When a project is empty.** An empty project shows "Start a project" with the buttons "Import assets", "Import folder" and "Open project". Begin with "Import assets".

## Projects: batch workflow

Run the same steps on many files.

1. **What it is for.** Click the Batch workflow tab. A batch workflow sends many files through the same tools. You set it up here and run it as 1 job.
2. **Choose the files.** "Choose source files..." picks files. The button below it picks a whole folder.
3. **Sources.** Each line is the path of 1 file or folder. You can type or paste paths here.
4. **Steps.** These are the tools to run, in order, separated by commas. With auto, RUT chooses the steps for your files.
5. **Output folder.** The results go to this folder. Leave it empty to get a new folder beside the project.
6. **Jobs at the same time.** This is how many jobs may run at the same time. With auto, RUT chooses the number.
7. **Prepare workflow.** This writes a workflow file next to the project file. It is only a plan, so nothing is converted yet.
8. **Open workflow.** "Open workflow..." opens a plan you made earlier.
9. **Run the plan.** When a plan is open, "Run workflow" appears below it. It writes the results. "Stage options and routing" lets you edit the plan first. While it runs, "Cancel workflow" stops it.
10. **Changed wires.** A workflow uses the wires you changed in the graph. It cannot use a moved output wire, because it always writes to its own new folder.
11. **The Workflow menu.** Click "Workflow". The "Workflow" menu has the same actions.

## Settings: find your way

The 8 pages, the search and saving.

1. **What Settings is for.** Settings holds the options that apply to all of RUT: how it looks, which keys it uses, where your game is and how files are exported.
2. **Pages.** The list on the left has 8 pages: "Interface", "Theme", "Keymap", "Paths", "Export", "Preview", "Blender" and "Files". Click one to show it on the right.
3. **Start with the paths.** Click "Paths". Paths shows where your game and a few helper programs are. RUT finds them by itself, so you only change a path when RUT did not find it or when you want another one.
4. **The game.** RUT builds for R5 Reloaded or R5 Valkyrie. The marked game is the chosen one. RUT looks for both when it starts. Click the folder icon at the right to choose a folder yourself.
5. **Find an option by name.** You do not need to know which page an option is on. The search covers every page. Type a word, and only the matching options stay.
6. **Saving.** Changes are saved automatically a moment after you make them. "Save now" saves at once and confirms with "Settings saved".

## Settings: interface and tutorials

1. **Full asset paths.** Click the option to change it. An asset is 1 item inside a game package. Its path works like a file path, for example the path of a model. With "Show full asset paths in the browser" on, ReSearch lists show the whole path.
2. **RUI package copies.** RUI is the format of game menus and screens. The same RUI can be in several packages. "Show RUI package copies" sets whether every copy is listed.
3. **Status bar.** Click "Status bar" and watch the bottom of the window. This shows or hides the bar along the bottom of the window. It shows messages and work in progress, so it is best to keep it on.
4. **Asset list as a table.** "Asset list as a details table" shows the ReSearch list with columns. When it is off, the list has a simpler layout.
5. **Reset panel layout.** Panels can be moved and resized. This button returns them all to their original places. It does not delete files, but your current layout is lost, so click it only if you want that.
6. **Tutorial offers.** With this on, RUT offers its tutorials the first time you open a module. Turn it off if you already know your way around.
7. **Your progress.** The list below shows every module and how many of its tutorials you have finished. Click a module name to see them.
8. **Start again.** "Reset all tutorial progress" marks every tutorial as not started and changes nothing else.

## Settings: theme and colours

Themes, your own palette and list colours.

1. **The Theme page.** RUT has a dark theme, a light theme and a custom theme with your own colours.
2. **Try Light.** Click "Light". Light is easier to read in a bright room.
3. **Try Dark.** Click "Dark". Dark is easier on the eyes during long work and makes previews stand out.
4. **Custom.** Click "Custom". Custom uses the colours from "Custom palette" on this page.
5. **Custom palette.** Each row sets the colour of 1 part of the window: Background, Panels, Text, Editor, Editor text and Dividers. The other rows, such as Models and Textures, are the colours of asset types. Click a colour to change it. This also switches the theme to Custom.
6. **Undo your colours.** "Reset custom palette" returns the custom colours to their defaults.
7. **More colors.** This section has more colour options. "Theme" is a list of ready-made looks. A colorway is a named set of colours. "Customize colorway" lets you change the accent, backgrounds and text, and "Save colorway" keeps the result.
8. **Colours in lists.** "Table column colors" gives each column of a list its own tint. "Asset type colors" sets a colour for each kind of asset. Both have a reset button. "Restore default theme" brings back the original look.

## Settings: keyboard shortcuts

Look up, change, save and share keys.

1. **The Keymap page.** A shortcut is a key or key combination that runs a command. This page lists all of them.
2. **Find a shortcut.** The search finds actions by name or by key. Type part of the action's name, or a key such as Ctrl+Z to see what uses it.
3. **Read the table.** Each module has its own section. "Action" is what happens and "Shortcut" is the key. Rows marked "(fixed)" cannot be changed.
4. **Change a key.** To change a key, click it in the Shortcut column and press the new keys. Esc cancels. Backspace leaves the action without a key. Right-click to add a second shortcut to the same action.
5. **Keys used twice.** If another action uses the same key, the row says "Also used by" and its name. Choose a different key if you need both actions on the same page.
6. **Reset 1 key.** A row you changed gets a reset button. It restores the default key of that action only.
7. **Reset everything.** "Reset all" restores every default key. Your own changes are lost, so use "Export..." first if you want to keep them.
8. **Save or share your keys.** "Export..." writes your keys to a file, and "Import..." reads such a file. Use them to take your keys to another computer.
9. **Presets.** The list next to the search has ready-made sets of keys. A preset is applied as soon as you choose it, so export your own keys first.

## Settings: game and tool paths

What each path is for and when you need it.

1. **Why paths matter.** RUT does a lot by itself, but some work needs your game files or another program. This page tells RUT where they are.
2. **Games.** Each game has its own row with its folder. Mark the game that you build for. You can also choose it in the menu bar at the top, from every module. All of RUT follows at once: lists, previews, checks, builds and installs. A job that already runs keeps the game it was started for. RUT finds the folders by itself in most cases. Its paks folder, or the Win64 folder inside paks, also works. When the chosen game is not on this computer, RUT says so and never uses the files of another game in its place. A project or map remembers its game. When you open one that was made for another game, RUT asks whether to switch or to change it.
3. **Source games.** RUT ports assets from your own files of older games. It finds an installed game by itself. Press Add folder to choose another folder: the installed game, its packed files (VPK, RPAK and sound banks) or its unpacked files. You can choose several folders for 1 game. The label says what was found inside.
4. **How to set a path.** Click the folder icon at the right of a field and choose the file or folder. You can also paste a path into the field. The label changes to "Found" when the path is right.
5. **Python.** Python is a programming language. Some RUT tools are Python scripts. RUT brings its own Python, so leave this empty unless you want another one.
6. **Blender.** Blender is a free 3D modelling program. RUT can send models to it. Set its path in the Blender panel.
7. **Decoders.** A decoder reads compressed data. Some packages of later games need the Oodle library, and the Miles decoder plays game sound. RUT looks for both in the game folder. Files that use Zstd open without these.
8. **Missing packages.** An open package can depend on other packages. When you have packages open in ReSearch, "Find missing packages" helps you find the ones it needs.

Which copy of a file counts when several folders have it:

- Your folders come before the installed game, in the order of the list. The arrow moves a folder up.
- Inside 1 folder, an unpacked file comes before a packed one.
- RUT only looks in the folders you chose and in the installed game. It does not search the PC for unpacked files.
- Chosen folders are only read. Links that lead out of them are not followed, and no program in them is run.
- RUT and its command line use the same folders. A folder given on the command line is used alone.

## Settings: export options

Choose what is written when you export assets.

1. **What export means.** Export writes assets from a game package to normal files on your disk. These options are the defaults for exports from ReSearch.
2. **Export scope.** The scope sets how much is written. "Automatic" lets RUT choose. "Selected assets only" writes only what you selected. "Rig + animations" also adds the skeleton and animations. "All referenced assets" adds everything the asset uses.
3. **Model format.** "Output format" is the file type for models. "Native files" keeps the game format. CAST and SMD are for 3D programs. The QC choices also write the text file that a model compiler needs.
4. **Texture format.** Choose a format in the list. A texture is an image used on a surface. PNG opens in any image program. DDS keeps the game's compression. "Metadata JSON" writes only information about the texture.
5. **Mips.** Click the option to change it. Mips are smaller copies of a texture, used when a surface is far away. "Export all texture mips" writes all of them. Leave it off if you only want the full-size image.
6. **Export files unconverted.** This saves each file exactly as it is in the package. Normal work does not need it.
7. **The preview matters.** Models are exported with the skin and level of detail (LOD) that you see in the preview, so check it before you export.

## Settings: preview options

Frame rate, free roam and the 3D background.

1. **The Preview page.** These options apply to the 3D views.
2. **VSync.** Click "VSync". VSync matches the frame rate to your monitor's refresh. This prevents tearing and can reduce the work for the graphics card.
3. **Limit the frame rate.** "Limit animation preview FPS" sets the highest number of frames drawn per second (FPS). This option is off while VSync is on.
4. **Maximum FPS.** This is the value of the limit. A higher number looks smoother but uses more power.
5. **Free roam.** In free roam you fly through a 3D view with W, A, S and D. This option sets which mouse button you hold to look around.
6. **3D background.** This is the colour behind the model. Pick one that contrasts with the model.

## Settings: blender and file types

Send models to Blender and open files from Windows.

1. **The Blender page.** Blender is a free 3D modelling program. RUT can send a model to it directly, so you do not have to export and import files yourself.
2. **Layout.** Click another layout. This switch sets how the Blender controls are arranged. It only changes the look.
3. **Connection settings.** "Blender connection and transfer settings" opens the connection options.
4. **The Files page.** Click "Files". This page sets how RUT opens files from Windows.
5. **File associations.** With a file association, double-clicking an RPAK, VPK or Miles bank file in Windows opens it in RUT. "File associations..." lets you set this up. It changes a Windows setting, so only use it if you want that.
