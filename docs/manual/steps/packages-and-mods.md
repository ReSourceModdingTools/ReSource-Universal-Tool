# Packages, mods and plugins

RePackage builds RPAK files, ReDeploy installs and checks mods and game plugins, and Mod browser finds, installs and publishes mods.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md).

## Jobs on this page

- [RePackage: around the window](#repackage-around-the-window)
- [RePackage: build your first package](#repackage-build-your-first-package)
- [RePackage: all the ways to add files](#repackage-all-the-ways-to-add-files)
- [RePackage: find, select and remove assets](#repackage-find-select-and-remove-assets)
- [RePackage: asset properties and types](#repackage-asset-properties-and-types)
- [RePackage: linked files](#repackage-linked-files)
- [RePackage: inspect a texture](#repackage-inspect-a-texture)
- [RePackage: fix problems before you build](#repackage-fix-problems-before-you-build)
- [RePackage: package settings, game and streams](#repackage-package-settings-game-and-streams)
- [RePackage: read and edit the list as text](#repackage-read-and-edit-the-list-as-text)
- [RePackage: save and open lists](#repackage-save-and-open-lists)
- [RePackage: build, log and output](#repackage-build-log-and-output)
- [RePackage: change an RPAK you already have](#repackage-change-an-rpak-you-already-have)
- [RePackage: work faster](#repackage-work-faster)
- [ReDeploy: switch a mod on or off](#redeploy-switch-a-mod-on-or-off)
- [ReDeploy: the list of mods](#redeploy-the-list-of-mods)
- [ReDeploy: looking inside a mod](#redeploy-looking-inside-a-mod)
- [ReDeploy: packs of mods](#redeploy-packs-of-mods)
- [ReDeploy: a map of everything installed](#redeploy-a-map-of-everything-installed)
- [ReDeploy: conflicts between mods](#redeploy-conflicts-between-mods)
- [ReDeploy: undo with history](#redeploy-undo-with-history)
- [ReDeploy: the installed plugins](#redeploy-the-installed-plugins)
- [ReDeploy: load order and missing plugins](#redeploy-load-order-and-missing-plugins)
- [ReDeploy: install and undo plugins](#redeploy-install-and-undo-plugins)
- [ReDeploy: build and set up plugins](#redeploy-build-and-set-up-plugins)
- [Mod browser: find and install a mod](#mod-browser-find-and-install-a-mod)
- [Mod browser: look after your mods](#mod-browser-look-after-your-mods)
- [Mod browser: publish your own mod](#mod-browser-publish-your-own-mod)

## RePackage: around the window

What each part of the page is for.

1. **What RePackage does.** The game reads its content from package files called RPAKs. An RPAK holds many assets, such as textures, models and tables, in 1 file. RePackage builds an RPAK from loose asset files on your PC.
2. **The asset folders.** Click a folder below the first row to show only its assets. This column shows the folders your package uses. The first row is the asset folder, the main folder that holds all your assets. RePackage uses it to work out the name of each asset inside the package.
3. **Show everything again.** Click the first row in the folder list. The list in the middle now shows only 1 folder. Click the top row, the asset folder, to show all assets again.
4. **The asset list.** Click an asset to select it. Each picture in the case is 1 asset that will go into the package. Its light shows the state. Green means ready, yellow means there is something to check, and red means it has to be resolved before you build.
5. **The preview.** Select a texture and its picture takes the middle of the page, with the other textures below it. Other asset types stay in the case, and Properties shows their type and size.
6. **The package summary.** This plate sums up the package. "Assets" is how many you have, "Source size" is how much space their files take, and "Target" is the game it is for. "Status" says "Ready" or shows how many problems there are to resolve. "Will build" is the file a build creates.
7. **Properties.** The right side holds the settings. "Properties" shows the selected asset first and the package settings below it: the package name, the asset folder and the output folder, where RePackage writes the finished files.
8. **The Advanced tab.** Click "Advanced" to read the list. "Advanced" shows the package as text: the list of every asset and its settings, and the build log below it. You never have to use it.
9. **The game.** This switch sets which game the package is for. "Apex Season 3" is for Season 3 Apex Legends. "TF|2" is for Titanfall 2. It does not convert your assets from one game to the other.
10. **Check and Build RPAK.** "Check" checks the list for problems without building anything. "Build RPAK" creates the package files in the output folder.

## RePackage: build your first package

1. **Start with an empty package.** This package is empty. "Add files" picks files from your PC. "Open list" loads a list you saved before. "New list" clears the page and starts a new list.
2. **Add the first file.** A CSV file is a table saved as plain text. RePackage does not move or copy the file. It only remembers where the file is.
3. **RePackage filled in the folders.** RePackage recognised the file as a datatable, which is a table the game can read. The file was in a folder named "datatable", so the folder above it became the "Asset folder". RePackage also chose an "Output" folder named "repak_output" next to the asset folder. You can change both.
4. **Name the package.** Click "Name" and type `my_first_pak`. This name becomes the file name of your package. Use letters, digits, underscores and hyphens, without spaces.
5. **Check the file it will make.** This line shows the full path of the package that will be built. It updates when you change the name or the output folder.
6. **Add the textures.** Now add 2 textures. A texture is a picture the game puts on a surface. RePackage reads textures as DDS files, an image format that graphics cards can use directly. You can add several files at once.
7. **Look at a texture.** Click the texture `crate_col`. The preview shows the picture, so you can make sure it is the right file.
8. **Check the asset details.** RePackage reads the file and works out its "Type", so you do not need to choose it. "Size" is the space the file takes on your disk.
9. **Check the package.** Click "Check". "Check" checks the name, the folders, each file and each asset type. It does not build a package. RePackage also checks in the background after each change.
10. **Read the result.** If there are problems, a box at the top of "Properties" lists each one. You must fix them before you can save or build. If there is no box, the check found nothing that blocks the build.
11. **Build the package.** Click "Build RPAK". Building writes new files to the output folder shown in "Properties". A new build replaces files with the same names there. If the build fails, the older files are still in the build's own folder.
12. **Read the build result.** A successful build shows "RPAK built". A failed build shows "RPAK build failed" and "Properties" gives the reason. The "Build log" is everything RePackage printed while it worked.
13. **Find your package.** "Open output" opens the output folder in Windows and selects the new RPAK. You may also see STARPAK files, which hold large texture data that the game loads when needed. Keep the STARPAK files with their RPAK.
14. **Your first package is done.** You named a package, added assets, checked them and learned how to build.

## RePackage: all the ways to add files

Buttons, menus, drag and drop, and files that are on disk but not in the list.

1. **3 ways to add files.** You can use the "Add files" button or the "Assets" menu, or drag files from Windows. All of them add to the same list. Source files stay where they are.
2. **The Add files button.** "Add files" is beside "Asset folder" at the top of the left column. It opens a Windows window where you pick files.
3. **The Assets menu.** Click "Assets" to open the menu. "Add files..." is at the top of this menu.
4. **Drag and drop.** You can drag files or whole folders from Windows onto any part of this page. RePackage looks inside a folder for files. While you drag, the list shows how many files you will add. Release the mouse to add them.
5. **Dropping a saved list.** If you drop a single saved list, RePackage opens it as the current list instead of adding it as an asset. Save your current list first if you want to keep it.
6. **Your own files are safe.** If you open your own list now, you get a message with an "Open" button to use later. Your source files are never changed.
7. **Files on disk that are not in the list.** Click "In the folder, not added" to see them. RePackage also looks through the asset folder. "In the folder, not added" counts the asset files that are there but not in your package. During the search, the row says "Looking for files".
8. **Add 1 of them.** The plus icon beside a file adds only that file. Use "Add all" with care in a large folder, because everything it adds goes into your package.
9. **Look again after changing files.** If another program puts new files in the asset folder, RePackage must look again. Choose "Look for new files" in the "Assets" menu. When "In the folder, not added" is open and lists files, it also has a "Look again" button.

## RePackage: find, select and remove assets

Filter, table view, selection and removal, for when your list gets long.

1. **Filter the list.** Type part of a name in the "Filter" box. The "Filter" box shows only assets whose name or path contains your text. The other rows are hidden, not removed from the package.
2. **Clear the filter.** Delete the text in the "Filter" box. An empty box shows every asset again. If an asset seems to be missing, check this box and the selected folder first.
3. **Switch to the table.** Click "Table". "Case" shows your assets as pictures, "Table" as rows. The table makes it easier to compare names and paths.
4. **Read the table columns.** "Asset path" is the asset's name inside the package. "Type" is the kind of asset.
5. **Arrange the columns.** Drag a header to move its column. Drag the line between 2 headers to change the width, or double-click it to fit the text. Right-click a header to show or hide columns, such as "Source file".
6. **Select 1 asset.** Click a row in the table. The selected asset appears in the preview and in "Properties".
7. **Select more than 1.** Hold Ctrl and click a second row. Hold Ctrl and click another row to add it to the selection, or click it again to take it out. Hold Shift and click to select every row between 2 rows.
8. **The active asset.** "Properties" shows how many assets are selected. It edits only the active one, which is the one you clicked last.
9. **Select or clear everything.** Click "Select" to open the menu. Ctrl+A does the same as "Select all", and Esc does the same as "Clear selection".
10. **The right-click menu.** Right-click a row. "Reveal source file" shows the file in Windows. "Copy asset path" copies the name used inside the package. "Remove from package" takes the asset out of the list.
11. **Remove an asset.** Press Del, or choose "Remove selected" in the "Assets" menu. Removing it only takes it out of the list. The file on your PC is not deleted. "Bring back removed assets" in the "Assets" menu puts it back.
12. **Change the size of the preview.** Drag the handle under the picture to give more room to it or to the textures below. Double-click it to restore the normal size. RePackage remembers the size you choose.
13. **Resize the side columns.** Drag the left edge of the right column. You can also resize the left and right columns. Move the mouse to the edge between a column and the middle, then drag. Double-click the edge to restore the normal width.

## RePackage: asset properties and types

What each line of an asset means, the asset types, and which game each type fits.

1. **Pick an asset to inspect.** The settings of the selected asset appear at the top of "Properties".
2. **Asset path.** Leave the path as it is, because it must match the source file. "Asset path" is the name the game uses to find this asset inside the package. It starts from the asset folder. It usually ends in .rpak even when your source file does not. A long path is shortened. Click it to see all of it.
3. **Source file.** "Source file" is the real file on your PC. The icon beside it, "Reveal in Explorer", shows the file in Windows.
4. **Type.** "Type" tells RePackage how to pack the file. The 4-letter code is the name the game uses. For example, "dtbl" is a datatable and "txtr" is a texture. RePackage detects the type itself, so you rarely need to change it.
5. **See the asset types.** Click "Type" to see the whole list, then click away to close it. The list shows every type RePackage knows. Do not pick a new type here, because this file is already recognised.
6. **What the common types are.** A model (mdl_) is a 3D object, a rig (arig) is the skeleton that moves it, and a sequence (aseq) is an animation. A material (matl) says how a surface looks, using textures (txtr) and a shader (shdr), which is a program that runs on the graphics card (pixel, vertex, compute and more). A shader set (shds) is the pair of shaders a material uses. UI images (uimg), datatables (dtbl) and settings (stgs) hold menu pictures, tables and values.
7. **Change the type.** "Type" comes from the file. The only other choice is "Pack the file unchanged", for a file the game should get exactly as it is. "Size" is the space the file takes on your disk.
8. **Files RePackage does not know.** If RePackage cannot recognise a file, this area shows "Not recognised" and the reason. The package cannot be built while such a file is in the list. If the file is itself an RPAK or STARPAK, first extract its assets in the ReSearch module.
9. **Which types fit which game.** Some types can be built for only 1 game. Models, rigs, sequences, settings, texture lists and 4A materials are for "Apex Season 3" only, and "RUI" is for "TF|2" only. Textures, materials, shaders, datatables and UI images can be built for both. RePackage tells you when a type does not fit.

## RePackage: linked files

Assets that need other files, and how RePackage finds them.

1. **Some assets need other files.** A material needs textures. A model can need extra files that hold its mesh or physics. If one is missing, the package may not build, or the asset may not work in the game.
2. **The textures were added too.** When you add a file, RePackage reads its links and looks for the linked files under the asset folder. Here it found the 2 crate textures and added them to the list.
3. **Linked files.** Click the material named crate. "Uses" lists what an asset needs, and "Used by" lists what needs it. A linked file that is missing gets its own card at the top of "Properties".
4. **Reading a warning.** "Linked file not found" on a card means that a named file is not in the asset folder. This does not always block you, because the game may already have it from another package. You must decide whether that is the case.
5. **Find linked files.** Click "Find linked files". Use "Find linked files" after you put missing files in the asset folder. RePackage reads every link again and adds what it can find.
6. **Extra settings.** Click "Extra settings" to open it. This section shows the settings written for this asset as text. RePackage fills them in, so you can usually leave this alone. For models, "$animrigs" lists rigs and "$sequences" lists animations.
7. **Apply settings.** If you edit this text, click "Apply settings" to use it. RePackage then checks the package again. If the text is not valid, you see a message and nothing changes.

## RePackage: inspect a texture

Zoom, colour channels, smaller copies and pixel values in the preview.

1. **Open a texture.** Click the texture `crate_col`. The preview shows the picture and basic facts about it, such as its size.
2. **Zoom and move.** Try the mouse wheel, then press F. Turn the mouse wheel over the picture to zoom, and drag with the left mouse button to move it. Press F to fit it to the view, or 1 to see it at 100 percent.
3. **Colour channels.** Click "R", then click "RGB" to go back. A picture is stored as red, green and blue channels, often with a fourth called alpha. Alpha usually holds transparency or another mask. "R", "G", "B" and "A" show 1 channel, and "RGB" shows the full picture.
4. **Smaller copies.** Click a smaller picture, then click the first one to go back. Game textures include smaller copies of the same picture, called mips. The game uses them when the surface is far away. This strip lets you look at each one.
5. **Read a pixel.** Rest the mouse on the picture to read the exact colour values of the pixel under it.
6. **View options.** Click the "View options" icon. "View options" has more ways to look at the picture. You can show alpha, a checkerboard behind transparent areas, a pixel grid, and details with a histogram, a small chart of how the picture's values are spread from dark to bright. These options do not change your file.
7. **Export a copy.** "Export" saves a copy of the texture. You can choose a PNG of the current mip, "Every mip as PNG", or "Original DDS". Windows asks where to save it, and your source file stays the same. You do not need this for building.

## RePackage: fix problems before you build

Read the issue box, understand the common messages and fix the problems.

1. **Make a problem on purpose.** Type a name with a space or a sign such as ! in it. A package name cannot contain a space or an exclamation mark, so RePackage will report a problem.
2. **Read the issue box.** The box describes each problem. This one says which characters the package name can use. The check runs by itself shortly after you stop typing.
3. **Fix the name.** Type `my_first_pak` in "Name". The box disappears once the problem is fixed.
4. **Problems with 1 asset.** Each message sits on the asset it belongs to. For example, "The file was not found" means the file was moved or deleted after you added it.
5. **Common fixes.** "Choose the asset folder" means "Asset folder" is empty or wrong. "Choose an output folder" means "Output" is empty. "Add at least one asset" means the list is empty. "Another asset has the same path" means the same asset is in the list 2 times, so remove 1 of them.
6. **Files that do not match.** "The list says" one type "but the file is" another means the list is older than the file. Remove the asset and add it again. "made for another game" on a model means it needs converting first, which RePort does.
7. **Colours in the folder list.** A coloured edge on a folder means that an asset inside needs attention. Yellow means there is something to check. Red means something has to be resolved before you build. Click the folder to see only its assets.
8. **Run a full check.** Click "Check". Run a check before you build. RePackage does its own final check of the file contents during the build, so a damaged file can still stop it.

## RePackage: package settings, game and streams

Asset folder, output, game, STARPAK files and the program that builds.

1. **Show the package settings.** Press Esc, or choose "Clear selection" in the "Select" menu. The package settings are easiest to reach in "Properties" when no asset is selected.
2. **Asset folder.** "Asset folder" is the folder that asset paths start from. Click the value to type a path, or click the folder icon to choose one. Nothing is moved or copied. If you choose the wrong folder, RePackage reports that files are not found.
3. **Output.** "Output" is the folder where the finished RPAK and STARPAK files go. Use a folder of your own rather than the game folder, and test the package before you put it in the game.
4. **Choose the game.** Click "TF|2". With "TF|2", RePackage checks the list for TF|2. Some assets only fit 1 of the 2 games.
5. **Go back to Apex.** Click "Apex Season 3". You can switch as often as you like. This never changes your source files.
6. **Open Streams.** Click "Streams". Large texture data is not kept in the RPAK. It goes into STARPAK files, which the game reads when needed. This saves memory.
7. **Main and High resolution.** "Main" is the STARPAK for large textures. "High resolution" is a second STARPAK for the largest texture sizes. The names follow the package name, so you normally do not edit them.
8. **The RePackage program.** ReSource comes with the program that builds the package, so there is nothing to set up. If it is ever missing, a line named "RePackage.exe is missing" appears here and lets you choose it.

## RePackage: read and edit the list as text

The live text, editing it, and applying or reverting your changes.

1. **Open the live text.** Click "Advanced". "Live" shows the exact list RePackage will use. It updates when you change the package. You cannot type in it.
2. **Find an asset in the text.** Click an asset in the list. Select an asset to highlight its part of the list. "_type" is the asset type and "_path" is its name in the package.
3. **When there is no preview.** If the package has problems, this area asks you to resolve them first. Go back to "Properties" to read the list of problems.
4. **Switch to Edit.** Click "Edit". "Edit" lets you change the list as text. You edit a copy, so the package does not change while you type.
5. **Change the name in the text.** Change my_first_pak after "name" to my_second_pak. The package name is near the top, after "name". Keep the quotation marks and commas, because the text does not work without them.
6. **Revert or apply.** Click "Revert". "Revert" discards your text changes. "Apply" loads your text as the current package. If the text is not a valid list, you see a message and the package stays as it was.
7. **Save from here.** The save icon beside "Live" and "Edit" saves the list as a file.

## RePackage: save and open lists

Keep a package list for later, start a new one and open a saved one.

1. **Why save a list.** A saved list lets you build the same package again later. It holds the list and the settings but not the asset files, so keep those too.
2. **Open the Package menu.** Click "Package". These commands also have shortcuts. "New list" is Ctrl+N, "Open list..." is Ctrl+O and "Save list..." is Ctrl+S.
3. **Save the list.** Choose "Save list..." in the "Package" menu. A Windows window asks for a name and a folder. RePackage does not save a list that still has problems.
4. **Start a new list.** Choose "New list" in the "Package" menu. "New list" clears the current list. RePackage asks first when the list has unsaved changes.
5. **The list is back.** The name, game, folders and assets all come from the list. RePackage looks for the files in the asset folder named there, so keep them in that folder.

## RePackage: build, log and output

What a build needs, how to read its log and what to do with the files.

1. **Before you build.** "Build RPAK" needs a name, an output folder, at least 1 asset and no open problems. The button is grey while RePackage is busy or when RePackage.exe is missing.
2. **Open the build log.** Click "Build log". The build log is at the bottom of "Advanced". Before the first build, it says "No build yet".
3. **The status text.** Click the status text. This text shows what RePackage is doing or did last. It says "Building RPAK" during a build and "Updating" during other work. Green text that starts with "Built" means the build worked, and red text means something went wrong. With nothing to report it says "Ready". Click the text to open the build log, or Properties when something has to be resolved.
4. **Build.** Click "Build RPAK" or press Ctrl+B. A moving line above the list shows that RePackage is working.
5. **If it worked.** You see "RPAK built". Click "Show" on that message, or "Open output", to go to the file. You get 1 RPAK, and also STARPAK files if some textures are large enough to need them.
6. **Open the folder from the menu.** Choose "Open output folder" in the "Package" menu. "Open output folder" in the "Package" menu does the same as "Open output". If there is no folder yet, the status text says "The output folder does not exist yet". Build once, or choose another "Output" folder.
7. **If it failed.** You see "RPAK build failed", and "Properties" names the asset and the reason. Fix that asset and build again. The full build log is at the bottom of "Advanced".
8. **If the build does not start.** RePackage stops at once when a setting is missing, and the status text tells you which one. "Enter the package name and choose the output folder in Properties." means "Name" or "Output" is empty. "RePackage.exe is missing" means the program that builds was not found.
9. **If something else fails.** "Could not finish. Your list is unchanged." means nothing was lost, so you can try again. "Could not start. Check Python in Settings" means Python, which RePackage needs, was not found.
10. **Building again.** When you build with the same name again, RePackage keeps the older files until the new build works. If the build fails, the older files are in the folder of that build, beside its log.
11. **Use the package.** Keep the RPAK and its STARPAK files together. RePackage does not install them into the game. Copy them yourself, and keep a backup of any game file you replace.

## RePackage: change an RPAK you already have

Put assets into a finished package or take them out.

1. **No need to build everything again.** RePackage can put the assets of your list into an RPAK that is already built, or take assets out of it. An asset with the same path is replaced. Everything else in the RPAK stays.
2. **Put the list in, or take the selected out.** "Put the list into an RPAK" uses the whole list. "Take the selected out of an RPAK" uses only the assets you selected. Point at a grey line to read what it still needs.
3. **Which way to save.** "Save patched copy..." is the safe choice. It writes the whole package into a folder you choose and leaves the original alone. "Save next patch file..." writes only what changed, as a small numbered file that the game loads on top of the original. Use it for the package folder of a mod. "Overwrite original (with backup)..." changes the file itself and keeps a backup beside it. Packages of the game are never overwritten.

## RePackage: work faster

Shortcuts, command search and text size.

1. **Keyboard shortcuts.** Ctrl+N starts a new list, Ctrl+O opens one, Ctrl+S saves and Ctrl+B builds. Ctrl+A selects all assets, Esc clears the selection and Del removes the selected assets from the list. The shortcuts work when you are not typing in a box.
2. **Switch tabs with Tab.** Click an empty part of the page, then press Tab. The Tab key switches between "Properties" and "Advanced".
3. **Command search.** Command search finds actions by name. Press F3 or Ctrl F to open it, then type part of a name. Its RePackage group has actions such as "Build RPAK", "Find linked files", "Case view" and "Show build log".
4. **The package summary.** Click the label to go to the package settings. This label shows the package name and whether the list is saved. Rest the mouse on it for the number of assets and their total size.
5. **Open Appearance.** Click "Appearance". "Appearance" holds the text size of this page.
6. **Choose a text size.** Click the box beside "Text size" and look at the choices. "Text size" has 3 choices: 15, 16 and 19. A bigger number gives bigger text. RePackage remembers your choice.
7. **Reset the text size.** Click "Reset". "Reset" restores the normal size, which is 19.

## ReDeploy: switch a mod on or off

See the installed mods, turn one on and undo it. To install the mods RUT makes itself, see [Mods that come with RUT](bundled-mods.md).

1. **What ReDeploy is for.** A mod is a folder of files that changes a game. A plugin is a DLL that adds features to the game itself. ReDeploy installs both, shows which mods conflict, and can undo a change when it kept a backup.
2. **The mods.** Each container is a mod, and the switch beside its number turns it on or off. The tag on the right shows its condition: Clean, its conflicts, Disabled or Skipped.
3. **Pick a mod.** Click a container to see the details of that mod.
4. **Mod details.** The ticket on the right shows the version, author, size and more.
5. **Switch it on.** Click Enable. Enable switches the mod on. The mod's own files stay as they are. ReDeploy only changes a small list named mods.vdf.
6. **Your change is on record.** History lists every change made with ReDeploy, newest first.
7. **Undo it.** Click Roll back. Roll back restores the files of that change to how they were. It needs a backup, and backups are off at first. See [undo with history](#redeploy-undo-with-history).
8. **Look for conflicts.** When 2 mods contain the same file, the game can only use one of them. All conflicts lists every such case and which mod wins. Yellow cables join the selected mod to the mods it conflicts with.
9. **The game folder.** ReDeploy uses the game folder from Settings, or one you pick with Browse. Close the game before you switch mods.

## ReDeploy: the list of mods

Filter, search and read the load order.

1. **The game folder.** This is the folder ReDeploy works with. Its mods and its plugins are on the 2 tabs of this page.
2. **Browse.** Browse picks another game folder, and ReDeploy remembers it.
3. **Show enabled mods.** Open More and click Show enabled mods. More has a line for each condition of a mod. Show enabled mods leaves only the mods that the game will load.
4. **Skipped mods.** Open More and click Show skipped mods. Skipped means that the game cannot load the mod at all, and the container says why, for example that its description file has no version. That is for the mod's author to fix.
5. **Back to all.** Open More and click Show all mods. Show all mods shows every mod again. Show all, beside the name of the filter above the containers, does the same.
6. **Search.** Type part of a mod's id or folder name. Ctrl F opens this field, and a long list of mods always shows it.
7. **Load order.** The number on a container is its place in the load order: 01 loads first. When 2 mods share a normal file, the one that loads first wins. A note above the containers repeats this.
8. **With the keyboard.** Click a container, then use the arrow keys to move between containers. Space switches the selected mod on or off right away.
9. **Rescan the folder.** Open File and click Rescan. If you change something in the folder yourself, press F5 or open File and click Rescan to read it again.
10. **The bottom line.** The bottom line says whether everything works or something needs attention. While the game is running it reminds you to close the game before you change anything.

## ReDeploy: looking inside a mod

Details, files, checks and problems of a mod.

1. **The details.** Playlists shows the game modes in which the mod's packages load. ConVars counts the game settings it adds. Files counts its files, and says after Validate whether they are fine.
2. **Files.** Click Show files, then Files. Files lists everything in the mod folder, sorted into groups.
3. **Read the file list.** Scope shows how the game uses a file. Mod files describe the mod or are packages. The game finds Search path files by their path. Override files replace a game file. Used from names the mod whose copy the game uses.
4. **Check for changed files.** Click Validate. Validate compares every file with the list that its mod was built with, to find damaged or edited files. This can take a while with big mods.
5. **Read the result.** The State column says Fine for files that match and Changed for files changed after the mod was built. Not known means that the mod's own list does not mention the file.
6. **Conflicts of this mod.** Click Conflicts. This tab shows only the conflicts that involve the selected mod.
7. **Issues.** Click Issues. Issues lists problems inside the mod.
8. **Memory.** Memory shows how much memory your mods' packages (.rpak files) take up all the time. With real mods you see a bar and sizes here.

## ReDeploy: packs of mods

The mods that come with RUT as a few large ones. The game sees 1 mod for each pack. In ReDeploy every part keeps its own switch.

1. **The packs.** ReSource Core holds what both games share. Titanfall 2 has Titans, Pilots, NPCs, Weapons, and HUD and Menus. Titanfall 1 has Titans, NPCs, Models, and HUD and Menus. Each pack needs only ReSource Core, so the packs of 1 game work without those of the other.
2. **See what would happen.** Close the game and run `universal_worker.py redeploy pack --game <game folder> --dry-run`. It writes nothing. It lists the packs with their parts, and names each mod that cannot go in with the reason.
3. **Make the packs.** Run the same command without `--dry-run`. What was on stays on and what was off stays off. Packs take no extra space, because they use the files of their parts. The parts move to `platform/RUT-mod-parts`. `--pack ReSource.TitanfallTwo.Titans` makes only that pack.
4. **Switch a part.** Click the switch of the part in ReDeploy, as with every mod. The pack is made again without it, and nothing has to be converted again. Pack in the details names the pack of a mod, and the search finds it too.
5. **Switch a whole pack.** Run `universal_worker.py redeploy disable --game <game folder> --mod ReSource.TitanfallTwo.Titans`. `enable` brings back the parts that were on before.
6. **Separate mods again.** Run `universal_worker.py redeploy unpack --game <game folder>`, or roll back the change in History.
7. **Your own mods.** They are never put in a pack. The packs and their parts are listed in `modules/ReDeploy/bundled/packs.json`. A new pack or part is a new entry there.

## ReDeploy: a map of everything installed

1 page with every mod and plugin, what each does and what needs what.

1. **Make the page.** Run `universal_worker.py redeploy map --game <game folder> --output <folder>`. It only reads the game folder. The output folder has to be outside it.
2. **Open index.html.** The map at the top shows what needs what. Below it is every mod and plugin with a search box and a filter for on and off. `installed-map.md` holds the same as text.
3. **Could probably go.** This list names test mods, old copies and backups with the reason for each. Nothing is removed or switched off.
4. **Add your own words.** Put a `notes.json` in the output folder to describe your own mods, for example `{"mods": {"MyMod": {"about": "What it does.", "group": "weapons", "needs": ["OtherMod"]}}}`. A mod without a note is described by what is in its files.
5. **Keep it up to date.** Run the same command again after you install or remove something.

## ReDeploy: conflicts between mods

Why mods conflict and how to solve it.

1. **What a conflict is.** A conflict means that 2 mods contain a file with the same path. The game uses one and ignores the other. This can be harmless, or it can leave a mod only half working.
2. **File conflict.** Click the File conflict row. The game finds this file by its path. The row names the winner, and Mods names every mod involved. Click the row to jump to the winner.
3. **Override file.** Click the Override file row. An Override file replaces a file of the game. These follow a priority, not the load order.
4. **Other kinds.** Duplicate id means that 2 mods use the same id. Same pak name means that 2 mods contain a package with the same name.
5. **Solve it.** Resolve conflict asks which mod wins each file that 2 mods change. Pick a mod and apply it, or switch off the mod you need less. The Override file conflict then disappears.
6. **Why the other row stays.** The File conflict row is still there, because the game can still find search path files of a mod that is switched off. To take them out completely, select the mod and click Remove.
7. **When you need both.** To use 2 conflicting mods together, their files have to be merged into 1 mod. The Mods column tells you which ones to look at.

## ReDeploy: undo with history

How backups and Roll back work.

1. **Every change is listed.** Changes to mods and to plugins are in the same list. To be able to undo them, switch on "Keep a backup of each install" in More or in Settings. It is off at first, because backups take space. Without a backup the old files are deleted once the change has worked. Files that RUT did not make are always kept, and "Put back" in the list returns them.
2. **Space.** Backups are compressed. The list shows the size of each one, and "Delete" beside it frees the space. "Compress backups" in More compresses those of older versions of RUT.
3. **Roll it back.** Click Roll back. Roll back undoes 1 change that has a backup. ReDeploy refuses if the files have changed again since then, so that newer work is not lost. In that case, undo the newer change first.
4. **After the undo.** The change now says Rolled back. The undo is a change too, so it is also in the list.
5. **If something goes wrong.** Messages appear at the top of the right side, and Dismiss closes them. The usual cause is that the game is still running. Close it and try again.
6. **Install a mod.** Add lists the mods and plugins that come with RUT. Mod folder at the end of the list accepts a mod folder, or an export folder that contains a mods folder. For a downloaded .zip press Plugin or .zip file. You can also drop a folder or a .zip on this page. ReDeploy shows the mods in a .zip one after another. It first shows which files would change. Nothing is written until you press Install.

## ReDeploy: the installed plugins

Read a plugin card, remove a plugin and undo it.

1. **Plugins.** A plugin is a DLL, a file of program code that the game loads when it starts. Plugins can add things that a mod cannot. ReDeploy lists them, installs and removes them, and can undo a change when it kept a backup.
2. **The plugins.** Each card is 1 plugin, in the order in which they load. It shows who installed the plugin, its name and what it does.
3. **The plugin loader.** The game itself loads only 1 plugin DLL. Plugin Loader takes that place and loads all the others. The card shows its state, and the cord joins it to the plugins it starts.
4. **Plugin details.** The ticket shows the slot, the name and who installed the plugin. The line below it shows where the file is in the game folder.
5. **Before you remove it.** This part shows what removing the plugin would do. Comes out names the files that leave the game. If the plugin had replaced an older file, you would also see what goes back in.
6. **Remove it.** Click Remove. Remove takes the DLL out and deletes its line in the load order.
7. **Undo it.** Click Roll back. Roll back in History restores the files of that change to how they were, when ReDeploy kept a backup. The plugin returns to its slot.
8. **The game folder.** ReDeploy uses the game folder from Settings, or one you pick with Browse. Close the game before you change plugins, and restart it afterwards.

## ReDeploy: load order and missing plugins

The order of the plugins, who installed them and what a missing file means.

1. **Load order.** The order comes from a small text file named plugins.txt, which is read from top to bottom. A plugin that needs another one must come after it.
2. **Who installed it.** "Other" means that a plugin was added by hand or by another program. ReDeploy shows it, but only removes what RUT installed.
3. **Why it cannot be removed.** When Remove is disabled, the text below it gives the reason.
4. **A missing file.** File missing means that the load order names a plugin whose DLL is not in the folder, so the game cannot load it. Install the DLL again, or delete its line in plugins.txt.
5. **The bottom line.** The bottom line shows what ReDeploy is doing. While the game is running it says that changes are blocked, because Windows does not allow a DLL that is in use to be replaced.

## ReDeploy: install and undo plugins

How plugins are installed, what is refused and how Roll back works.

1. **Install a plugin.** Press Add, then Plugin or .zip file at the end of the list. It asks for 1 or more DLL files, or a .zip with them, and adds them to the end of the load order. You can also drop them on this page. If a plugin needs another one, install the needed one first.
2. **The checks.** Before anything is written, ReDeploy checks that the file is a 64-bit Windows DLL and has the parts this game expects from a plugin. If not, the reason is shown and nothing changes.
3. **Updating a plugin.** Installing a DLL whose name is already installed replaces the old file. ReDeploy keeps the replaced file and puts it back if you remove the plugin later.
4. **Make a change.** Select a plugin and click Remove.
5. **Roll it back.** Click Roll back. Roll back undoes 1 change. ReDeploy refuses if the files have changed again since then, so that newer work is not lost. In that case, undo the newer change first.
6. **After the undo.** The change now says Rolled back. The undo is a change too, so it is also in the list.
7. **If something goes wrong.** Messages appear at the top of the right side, and Dismiss closes them. The usual cause is that the game is still running. Close it and try again.

## ReDeploy: build and set up plugins

For the plugins whose source comes with RUT, such as ReSource Graphics Debug and ReSource CPU Debug.

1. **Build.** Press Add. A plugin that is not built yet has Build beside it. Building needs the source of the game's SDK and Microsoft's C++ compiler. If RUT cannot find one of them, the message has a button to choose the folder.
2. **Install.** Once it is built, the same line has Install. Close the game first.
3. **Build again.** Select the installed plugin and press Build again. When RUT has another build than the game, "Install RUT's build" puts it into the game.
4. **Settings.** Select the plugin. Its settings are under its details, and each change is saved at once. If there are none yet, start the game once with the plugin. The game reads the settings when it starts, so change them while the game is closed.

## Mod browser: find and install a mod

1. **Look around.** Browse shows every mod of the community. Pick a section or tick categories on the left, or type a word in "Search mods". The button beside the search box sorts them, and the 2 buttons after it make the pictures large or small.
2. **Read about a mod.** Click its picture. The page shows what it does, the mods it needs and every version. Click a version to read what changed in it.
3. **Install it.** Click "Install". The button shows how far it is. RUT downloads the mod, unpacks it and installs it together with every mod it needs. Click the button again while it downloads to cancel. To get an older version, click "Install" beside that version.
4. **A mod with a plugin.** A plugin is a program that runs inside the game, so RUT asks first. "Install without the plugin" leaves it out.
5. **A mod you already have as an archive.** Click "Install from a file", or drop the archive on the page. ZIP, 7Z, RAR and TAR all work, and you never unpack anything yourself.

Close the game before you install, update or remove a mod.

## Mod browser: look after your mods

1. **See what you have.** Click "Installed". It also shows mods that did not come from the browser. "Show" on the left keeps only the ones that are on, off or have an update.
2. **Turn a mod off.** Click its switch. The mod stays on your PC and the game does not load it.
3. **Update.** "Update" is on every mod that has a newer version. "Update all" takes them all.
4. **Remove.** Click "Remove" or the bin. If another mod needs it, RUT asks first.

These are the same mods ReDeploy shows, so conflicts, checks and the history are there.

## Mod browser: publish your own mod

1. **Choose the mod folder.** Click "Publish", then "Mod folder", and choose the folder that has the `mod.vdf` file in it. RUT fills in the name, the version and the description.
2. **Choose a picture.** Any picture works. RUT makes it square and the right size. "Preview" shows your mod as others will see it.
3. **Fill in the rest.** Pick the categories, write what changed in this version and add the mods yours needs.
4. **Save the token of your team.** Make a team on the mod site, open its Service Accounts page, add an account and copy its token. Type the team name in "Team", paste the token and click "Save". You do this once. Windows keeps the token encrypted for your account.
5. **Publish.** Click "Publish". RUT packs the mod and sends it. A version can be published only once, so raise "Version" for the next one.

"Save as archive" makes the same archive on your PC without sending it.
