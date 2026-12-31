# Packages, mods and plugins

RePackage builds RPAK files, ReDeploy installs and checks mods and game plugins.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md).

## Jobs on this page

- [RePackage: build your first package](#repackage-build-your-first-package)
- [RePackage: all the ways to add files](#repackage-all-the-ways-to-add-files)
- [RePackage: find, select and remove assets](#repackage-find-select-and-remove-assets)
- [RePackage: asset properties and types](#repackage-asset-properties-and-types)
- [RePackage: companions and links](#repackage-companions-and-links)
- [RePackage: inspect a texture](#repackage-inspect-a-texture)
- [RePackage: fix problems before you build](#repackage-fix-problems-before-you-build)
- [RePackage: package settings, versions and streams](#repackage-package-settings-versions-and-streams)
- [RePackage: read and edit the manifest](#repackage-read-and-edit-the-manifest)
- [RePackage: save and open manifests](#repackage-save-and-open-manifests)
- [RePackage: build, log and output](#repackage-build-log-and-output)
- [ReDeploy: looking inside a mod](#redeploy-looking-inside-a-mod)
- [ReDeploy: conflicts between mods](#redeploy-conflicts-between-mods)
- [ReDeploy: undo with history](#redeploy-undo-with-history)
- [ReDeploy: install and undo plugins](#redeploy-install-and-undo-plugins)
- [ReDeploy: build and set up plugins](#redeploy-build-and-set-up-plugins)

## RePackage: build your first package

1. **Start with an empty package.** This package is empty. "Add files" picks files from your PC. "Open manifest" loads a list you saved before. "New manifest" clears the page and starts a new list.
2. **Add the first file.** A CSV file is a table saved as plain text. RePackage does not move or copy the file. It only remembers where the file is.
3. **RePackage filled in the folders.** RePackage recognised the file as a datatable, which is a table the game can read. The file was in a folder named "datatable", so the folder above it became the "Asset root". RePackage also chose an "Output" folder named "`repak_output`" next to the asset root. You can change both.
4. **Name the package.** Click "Name" and type `my_first_pak`. This name becomes the file name of your package. Use letters, digits, underscores and hyphens, without spaces.
5. **Check the file it will make.** This line shows the full path of the package that will be built. It updates when you change the name or the output folder.
6. **Add the textures.** Now add 2 textures. A texture is a picture the game puts on a surface. RePackage reads textures as DDS files, an image format that graphics cards can use directly. You can add several files at once.
7. **Look at a texture.** Click the texture `crate_col`. The preview shows the picture, so you can make sure it is the right file.
8. **Check the asset details.** "File format" and "File version" describe the file you added. "Output version" is the version the asset gets inside the package. RePackage works these out from the file, so you do not need to type them.
9. **Validate the package.** Click "Validate". "Validate" checks the name, the folders, each file and each asset type. It does not build a package. RePackage also checks in the background after each change.
10. **Read the result.** If there are problems, a box at the top of "Properties" lists each one. You must fix them before you can save or build. If there is no box, the check found nothing that blocks the build.
11. **Build the package.** Building writes new files to the output folder shown in "Properties". If files with the same names are already there, RePackage first copies them to its runs folder as a backup.
12. **Read the build result.** A successful build shows "RPAK built". A failed build shows "RPAK build failed". The "Build log" is the text RePackage printed while it worked, and it holds the reason for a failure.
13. **Find your package.** "Open output" opens the output folder in Windows and selects the new RPAK. You may also see STARPAK files, which hold large texture data that the game loads when needed. Keep the STARPAK files with their RPAK.
14. **Your first package is done.** You named a package, added assets, checked them and learned how to build.

## RePackage: all the ways to add files

Buttons, menus, drag and drop, and files that are on disk but not in the list.

1. **3 ways to add files.** You can use the "Add files" button or the "Assets" menu, or drag files from Windows. All of them add to the same list. Source files stay where they are.
2. **The Add files button.** "Add files" is beside "Asset root" at the top of the left column. It opens a Windows window where you pick files.
3. **The Assets menu.** Click "Assets" to open the menu. "Add files..." is at the top of this menu.
4. **Drag and drop.** You can drag files or whole folders from Windows onto any part of this page. RePackage looks inside a folder for files. While you drag, the list shows how many files you will add. Release the mouse to add them.
5. **Dropping a manifest.** If you drop a single manifest file, RePackage opens it as the current list instead of adding it as an asset. Save your current list first if you want to keep it.
6. **Your own files are safe.** If you open your own manifest now, you get a message with an "Open" button to use later. Your source files are never changed.
7. **Files on disk that are not in the list.** Click "On disk, not in manifest" to see them. RePackage also looks through the asset root. "On disk, not in manifest" counts the asset files that are there but not in your package. During the search, the row says "Scanning asset root".
8. **Add 1 of them.** The plus icon beside a file adds only that file. Use "Add all" with care in a large folder, because everything it adds goes into your package.
9. **Look again after changing files.** If another program puts new files in the asset root, RePackage must look again. Choose "Rescan asset root" in the "Assets" menu. When "On disk, not in manifest" is open and lists files, it also has a "Rescan" button.

## RePackage: find, select and remove assets

Filter, table view, selection and removal, for when your list gets long.

1. **Filter the list.** Type part of a name in the "Filter" box. The "Filter" box shows only assets whose name or path contains your text. The other rows are hidden, not removed from the package.
2. **Clear the filter.** Delete the text in the "Filter" box. An empty box shows every asset again. If an asset seems to be missing, check this box and the selected folder first.
3. **Switch to the table.** Click "Table". "Case" shows your assets as pictures, "Table" as rows. The table makes it easier to compare versions and paths.
4. **Read the table columns.** "File format" and "File version" describe the source file. "Type" is the kind of asset. "Output version" is the version written to the package. "Asset path" is the asset's name inside the package.
5. **Arrange the columns.** Drag a header to move its column. Drag the line between 2 headers to change the width, or double-click it to fit the text. Right-click a header to show or hide columns, such as "Source file".
6. **Select 1 asset.** Click a row in the table. The selected asset appears in the preview and in "Properties".
7. **Select more than 1.** Hold Ctrl and click a second row. Hold Ctrl and click another row to add it to the selection, or click it again to take it out. Hold Shift and click to select every row between 2 rows.
8. **The active asset.** "Properties" shows how many assets are selected. It edits only the active one, which is the one you clicked last.
9. **Select or clear everything.** Click "Select" to open the menu. Ctrl+A does the same as "Select all", and Esc does the same as "Clear selection".
10. **The right-click menu.** Right-click a row. "Reveal source file" shows the file in Windows. "Copy asset path" copies the name used inside the package. "Remove from manifest" takes the asset out of the list.
11. **Remove an asset.** Press Del, or choose "Remove selected" in the "Assets" menu. Removing it only takes it out of the list. The file on your PC is not deleted.
12. **Change the size of the preview.** Drag the handle under the picture to give more room to it or to the textures below. Double-click it to restore the normal size. RePackage remembers the size you choose.
13. **Resize the side columns.** Drag the left edge of the right column. You can also resize the left and right columns. Move the mouse to the edge between a column and the middle, then drag. Double-click the edge to restore the normal width.

## RePackage: asset properties and types

What each line of an asset means, the asset types, and which game each type fits.

1. **Pick an asset to inspect.** The settings of the selected asset appear at the top of "Properties".
2. **Asset path.** Leave the path as it is, because it must match the source file. "Asset path" is the name the game uses to find this asset inside the package. It starts from the asset root. It usually ends in .rpak even when your source file does not. A long path is shortened. Click it to see all of it.
3. **Source file.** "Source file" is the real file on your PC. The icon beside it, "Reveal in Explorer", shows the file in Windows.
4. **Type.** "Type" tells RePackage how to pack the file. The 4-letter code is the name the game uses. For example, "dtbl" is a datatable and "txtr" is a texture. RePackage detects the type itself, so you rarely need to change it.
5. **See the asset types.** Click "Type" to see the whole list, then click away to close it. The list shows every type RePackage knows. Do not pick a new type here, because this file is already recognised.
6. **What the common types are.** A model (mdl_) is a 3D object, a rig (arig) is the skeleton that moves it, and a sequence (aseq) is an animation. A material (matl) says how a surface looks, using textures (txtr) and a shader (shdr), which is a program that runs on the graphics card (pixel, vertex, compute and more). A shader set (shds) is the pair of shaders a material uses. UI images (uimg), datatables (dtbl) and settings (stgs) hold menu pictures, tables and values.
7. **Formats and versions.** "File format" is the kind of file you added. "File version" is the version found in that file. "Output version" is the version the package will contain. "Checking" means RePackage is still reading the file.
8. **Unverified assets.** If RePackage cannot recognise a file, this area shows "Unverified" and the reason. The package cannot be built while such a file is in the list. If the file is itself an RPAK or STARPAK, first extract its assets in the ReSearch module.
9. **Which types fit which game.** Some types can be built for only 1 game version. Models, rigs, sequences, settings, texture lists and 4A materials are for "Apex Season 3, v8" only, and "RUI" is for "TF|2, v7" only. Textures, materials, shaders, datatables and UI images can be built for both. "Validate" tells you when a type does not fit.

## RePackage: companions and links

Assets that need other files, and how RePackage finds them.

1. **Some assets need other files.** A material needs textures. A model can need extra files that hold its mesh or physics. RePackage calls these companion files. If one is missing, the package may not build, or the asset may not work in the game.
2. **The textures were added too.** When you add a file, RePackage reads its links and looks for the linked files under the asset root.
3. **Companions and references.** Click a material. "Companions and references" lists the files that belong to an asset. Yellow lines warn about links RePackage could not find under the asset root. "None found" means there is nothing to list for this asset.
4. **Reading a warning.** A warning does not always block you, because the linked asset may already be in another package that the game loads. You must decide whether that is the case.
5. **Find companions.** Click "Find companions". Use "Find companions" after you put missing files in the asset root. RePackage reads every link again and adds what it can find.
6. **Links and extra fields.** Click "Links and extra fields" to open it. This section shows the extra settings written for this asset, as JSON text. For models, "$animrigs" lists rigs and "$sequences" lists animations. RePackage fills in supported links itself, so you can usually leave this alone.
7. **Apply fields.** If you edit this text, click "Apply fields" to use it. RePackage then checks the list again. The text must be 1 JSON object, which starts with { and ends with }. Otherwise you see "Extra fields must be a valid JSON object." and nothing changes.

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
4. **Problems with 1 asset.** Some messages start with "Row" and a number, which is the asset's place in the list. For example, "source not found at logical path" means the file is not where the asset path says it is.
5. **Common fixes.** "Choose an existing asset root" means "Asset root" is empty or wrong. "Choose an output folder" means "Output" is empty. "Add at least one asset" means the list is empty. "duplicate asset path" means the same asset is in the list 2 times, so remove 1 of them.
6. **Files that do not match.** "Declared asset type does not match detected" means the "Type" setting is wrong. Remove the asset and add it again. "conversion may be required" on a model means its files come from another game version. Convert them first, because RePackage only packs files.
7. **Colours in the folder list.** A coloured edge on a folder means that an asset inside needs attention. Yellow means there is something to check. Red means something has to be resolved before you build. Click the folder to see only its assets.
8. **Run a full check.** Click "Validate". Validate before you build. RePackage does its own final check of the file contents during the build, so a damaged file can still stop it.

## RePackage: package settings, versions and streams

Asset root, output, game version, STARPAK files and the program that builds.

1. **Show the package settings.** Press Esc, or choose "Clear selection" in the "Select" menu. The package settings are easiest to reach in "Properties" when no asset is selected.
2. **Asset root.** "Asset root" is the folder that asset paths start from. Click the value to type a path, or click the folder icon to choose one. Nothing is moved or copied. If you choose the wrong folder, RePackage reports that sources are not found.
3. **Output.** "Output" is the folder where the finished RPAK and STARPAK files go. Use a folder of your own rather than the game folder, and test the package before you put it in the game.
4. **Choose the game version.** Click "TF|2, v7". With "TF|2, v7", RePackage checks the list for TF|2. The "Output version" of some assets changes, because each game expects its own versions.
5. **Go back to Apex.** Click "Apex Season 3, v8". You can switch as often as you like. This never changes your source files.
6. **Open Streams.** Click "Streams". Large texture data is not kept in the RPAK. It goes into STARPAK files, which the game reads when needed. This saves memory.
7. **Mandatory and Optional.** "Mandatory" is the main STARPAK. "Optional" is a second STARPAK for the largest texture sizes. These are the paths written inside the package, and RePackage writes the real files beside the RPAK. The paths follow the package name, so you normally do not edit them.
8. **The RePackage program.** "Found" means the program that builds the package is ready. If it says "Missing", click "Fix" and choose RePackage.exe. "Build RPAK" is unavailable until the program is found.
9. **Packer override.** Leave "Packer override" empty to use the program that comes with ReSource. Fill it in only if you want to use another copy of RePackage.exe.

## RePackage: read and edit the manifest

The live manifest, editing it as text, and applying or reverting your changes.

1. **Open the live manifest.** Click "Manifest JSON". "Live" shows the exact manifest RePackage will use. It updates when you change the package. You cannot type in it.
2. **Find an asset in the text.** Click an asset in the list. Select an asset to highlight its part of the manifest. "`_type`" is the asset type and "`_path`" is its name in the package.
3. **When there is no preview.** If the package has problems, this area asks you to resolve them first. Go back to "Properties" to read the list of problems.
4. **Switch to Edit.** Click "Edit". "Edit" lets you change the manifest as text. You edit a copy, so the package does not change while you type.
5. **Change the name in the text.** Change `my_first_pak` after "name" to `my_second_pak`. The package name is near the top, after "name". Keep the quotation marks and commas, because JSON does not work without them.
6. **Revert or apply.** Click "Revert". "Revert" discards your text changes. "Apply JSON" loads your text as the current package. If the text is not a valid manifest, you see a message and the package stays as it was.
7. **Save from here.** The save icon beside "Live" and "Edit" saves the manifest as a file.

## RePackage: save and open manifests

Keep a package list for later, start a new one and open a saved one.

1. **Why save a manifest.** A saved manifest lets you build the same package again later. It holds the list and the settings but not the asset files, so keep those too.
2. **Open the Manifest menu.** Click "Manifest". These commands also have shortcuts. "New manifest" is Ctrl+N, "Open manifest..." is Ctrl+O and "Save manifest..." is Ctrl+S.
3. **Save the manifest.** A Windows window asks for a name and a folder. RePackage does not save a list that still has problems.
4. **Start a new manifest.** Choose "New manifest" in the "Manifest" menu. "New manifest" clears the current list at once without asking, so save your list before you use it. Your own list is kept aside.
5. **The list is back.** The name, version, folders and assets all come from the manifest. RePackage looks for the files in the asset root named there, so keep them in that folder.

## RePackage: build, log and output

What a build needs, how to read its log and what to do with the files.

1. **Before you build.** "Build RPAK" needs a name, an output folder, at least 1 asset and no open problems. The button is grey while RePackage is busy or when RePackage.exe is missing.
2. **Open the build log.** Click "Build log". The build log is at the bottom of "Manifest JSON". Before the first build, it says "No build yet".
3. **The status text.** Click the status text. This text shows what RePackage is doing or did last. It says "Building RPAK" during a build and "Updating manifest" during other work. Green text that starts with "Built" means the build worked, and red text means something went wrong. With nothing to report it says "Ready". Click the text to open the build log, or Properties when something has to be resolved.
4. **Build.** Click "Build RPAK" or press Ctrl+B. A moving line above the list shows that RePackage is working.
5. **If it worked.** You see "RPAK built". Click "Show" on that message, or "Open output", to go to the file. You get 1 RPAK, and also STARPAK files if some textures are large enough to need them.
6. **Open the folder from the menu.** "Open output folder" in the "Manifest" menu does the same as "Open output". If there is no folder yet, the status text says "The output folder does not exist yet". Build once, or choose another "Output" folder.
7. **If it failed.** You see "RPAK build failed", and the status text says "Build failed". The first line of the log starts with "Error". The last lines usually name the asset and the reason. Fix that asset and build again.
8. **If the build does not start.** RePackage stops at once when a setting is missing, and the status text tells you which one. "Enter the package name and output folder in Properties." means "Name" or "Output" is empty. "Choose RePackage.exe in Properties." means the program that builds was not found.
9. **If the manifest engine fails.** The manifest engine is a small helper program that reads your files and updates the list. "Manifest engine failed; previous session retained." means your list stays as it was, so you can try again. "Could not start the manifest engine" means Python, which runs the helper, was not found. The README file that comes with the tool explains how to set it up.
10. **Backups of older builds.** When you build with the same name again, RePackage first copies the older output files to its own runs folder. The manifest and log of each build are also kept there.
11. **Use the package.** Keep the RPAK and its STARPAK files together. RePackage does not install them into the game. Copy them yourself, and keep a backup of any game file you replace.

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

## ReDeploy: conflicts between mods

Why mods conflict and how to solve it.

1. **What a conflict is.** A conflict means that 2 mods contain a file with the same path. The game uses one and ignores the other. This can be harmless, or it can leave a mod only half working.
2. **File conflict.** Click the File conflict row. The game finds this file by its path. The row names the winner, and Mods names every mod involved. Click the row to jump to the winner.
3. **Override file.** Click the Override file row. An Override file replaces a file of the game. These follow a priority, not the load order.
4. **Other kinds.** Duplicate id means that 2 mods use the same id. Same pak name means that 2 mods contain a package with the same name.
5. **Solve it.** Resolve conflict asks which mod wins each file that 2 mods change. Pick a mod and apply it, or switch off the mod you need less. The Override file conflict then disappears.
6. **Why the other row stays.** The File conflict row is still there, because the game can still find search path files of a mod that is switched off. To take them out completely, select the mod and click Remove. Roll back brings it back.
7. **When you need both.** To use 2 conflicting mods together, their files have to be merged into 1 mod. The Mods column tells you which ones to look at.

## ReDeploy: undo with history

How backups and Roll back work.

1. **Every change is kept.** Before each change, ReDeploy copies the files it will touch into a backup folder. Changes to mods and to plugins are in the same list. More has a line that opens each backup folder.
2. **Roll it back.** Click Roll back. Roll back undoes 1 change. ReDeploy refuses if the files have changed again since then, so that newer work is not lost. In that case, undo the newer change first.
3. **After the undo.** The change now says Rolled back. The undo is a change too, so it is also in the list.
4. **If something goes wrong.** Messages appear at the top of the right side, and Dismiss closes them. The usual cause is that the game is still running. Close it and try again.
5. **Install a mod.** Add lists the mods and plugins that come with RUT. Mod folder at the end of the list accepts a mod folder, or an export folder that contains a mods folder. For a downloaded .zip press Plugin or .zip file. You can also drop a folder or a .zip on this page. ReDeploy shows the mods in a .zip one after another. It first shows which files would change. Nothing is written until you press Install.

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
