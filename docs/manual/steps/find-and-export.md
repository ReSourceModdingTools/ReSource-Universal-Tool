# Finding, viewing and exporting game assets

ReSearch opens the packages of a game, shows what is in them and exports it.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md).

## Jobs on this page

- [Find, view and export an asset](#find-view-and-export-an-asset)
- [Open and close packages](#open-and-close-packages)
- [Find assets: search, types and selection](#find-assets-search-types-and-selection)
- [The details table](#the-details-table)
- [Look at textures](#look-at-textures)
- [Materials and shaders](#materials-and-shaders)
- [Look at 3D models](#look-at-3d-models)
- [Play animations](#play-animations)
- [Tables, text and small edits](#tables-text-and-small-edits)
- [Listen to sounds](#listen-to-sounds)
- [Effects and game menus](#effects-and-game-menus)
- [The info panel](#the-info-panel)
- [Export 1 or many assets](#export-1-or-many-assets)

## Find, view and export an asset

Open a package, find an asset, look at it and save it as normal files.

1. **What ReSearch is for.** ReSearch lets you look inside game packages. You can view textures, models and materials, listen to sounds, read text, and save any of it as files for other programs.
2. **What a package is.** A game keeps thousands of files packed together in large files called packages. Their names end in .rpak or .vpk. Each item inside is an asset, for example 1 texture or 1 model.
3. **Open a package.** The plus opens packages. Opening a package never changes it.
4. **The asset list.** Every asset in your open packages has a row here. Some rows show a long code that starts with 0x. The package stores no name for those assets, only that number, which is called a GUID.
5. **Search.** Type part of a name. Type part of a name to narrow the list.
6. **Select the asset.** Click its row. Click an asset to select it and show it in the middle.
7. **The preview.** The middle shows the selected asset. Other assets are shown as a picture, a 3D model, a table, text or a sound.
8. **The info panel.** The right side shows information about the selected asset and has buttons for working with it.
9. **Export it.** Click Export, then confirm the folder. Export saves the asset as normal files. RUT asks for a folder first. Choose that folder.
10. **What was saved.** The files are in the folder you chose. Beside that folder is a report that ends in .export-report.json. It lists what was saved and anything that went wrong.
11. **Clear the search.** Empty the box to see every asset again.

## Open and close packages

Which files ReSearch opens, how to add more, view only 1 and close them.

1. **Files you can open.** ReSearch opens .rpak and .vpk packages, .mbnk sound banks and .wav sounds. You choose files, not a folder. In the file window, hold Ctrl to choose several at once.
2. **RPAK and VPK.** An RPAK holds assets in the form the game uses, such as models and textures. A VPK is more like a zip file, with file names and folders inside. A VPK is split into parts. Always open the part that ends in `_dir.vpk`.
3. **The package list.** Each open package has a row under PACKAGES.
4. **Add a second package.** Opening another package adds it to the list. A package that is already open is not opened twice.
5. **Drag and drop.** You can also drag packages from a Windows folder and drop them anywhere in this window. This does the same as the plus.
6. **View only 1 package.** With many packages open, the list gets long. Click a package row to show only its assets.
7. **Show everything again.** Click the same row again, or click All packages.
8. **The right-click menu.** Right-click a package row for more choices. "Show only this package" does the same as a click. "Package details" shows facts about the package. "Unload" closes it, and "Unload all" closes every package.
9. **Unload is safe.** Unload only closes the package in ReSearch and frees memory. The file on your disk stays. If a package has unsaved changes, save them before you unload it.
10. **With a game installed.** A game keeps its packages in its own folders. In Apex Season 3, the RPAK files are in paks, Win64, and the VPK files are in vpk. Large textures and models also need the .starpak files, so open the RPAK where it is and do not move it.

## Find assets: search, types and selection

Search by name or number, show only some types, and select many assets at once.

1. **Search by name.** Type part of a name. The search covers asset names and package file names. Upper and lower case do not matter.
2. **Search by GUID.** Type the GUID in the search box. You can find assets without a name by their GUID.
3. **How many are shown.** This line shows how many assets are in the list now and how many are open in total.
4. **Show only textures.** Click Textures. Each of these small buttons shows 1 kind of asset. Only kinds found in your open packages appear.
5. **Show all kinds.** Click All. All turns off the kind filter. It does not clear the search box.
6. **Every type.** Click "...". The "..." button lists every type with its own check box. You can also use "Show all" and "Hide all", show the full path of each asset, and change the size of the thumbnails.
7. **Clear the filters.** If an asset seems to be missing, the usual reason is a search text or a hidden type.
8. **Select the asset.** Click its row. A normal click selects 1 asset and clears the previous selection.
9. **Select more.** Hold Ctrl and click another row. Hold Ctrl and click to add or remove 1 asset. Hold Shift and click to select everything in between. Ctrl+A selects every asset shown in the list.
10. **Be careful with double-clicks.** Double-clicking a row starts an export. RUT asks for a folder first, so you can still cancel.

## The details table

View assets in a wide table, sort them, and work with groups of packages.

1. **Open the table.** Click the table icon, called Details table. The list is good for browsing. The table is better for comparing, because it shows the facts about each asset in columns.
2. **Rows and columns.** Each row is 1 asset. Click a column title to sort by it, and click again to reverse the order. Right-click a title to show more columns: Version, GUID and Package.
3. **Search in the table.** Type part of a name. This box works like the search in the list. Both share the same text.
4. **Table options.** Click Options. Options has "Show full paths", "Show RUI package copies" and "Hide silent events". RUI is the game's format for menus and on-screen displays. The last option hides sound events that make no sound.
5. **Choose types.** This menu shows and hides types. It also tells you how many of them are shown now.
6. **Choose packages.** This menu limits the search to 1 package or includes all of them.
7. **Package groups.** Click the group to open or close it. Open packages are grouped as "Loaded RPAKs", "Loaded VPKs" and "Other sources". Open a group to see its files. Each file has an Unload button, which closes the package but keeps the file on disk.
8. **Back to the list.** Click "Thumbnail rows". "Thumbnail rows" brings back the list with thumbnails.

## Look at textures

Zoom, view single colour channels and smaller sizes, and use the classic view.

1. **What a texture is.** A texture is an image the game applies to a surface. Some textures hold the visible colours. Others store data about the surface, for example how rough it is or which way its small details face.
2. **Select a texture.** Click its row.
3. **Zoom and move.** Turn the mouse wheel over the picture. Turn the mouse wheel over the picture to zoom, and drag to move it. Zoom in far enough to see single pixels.
4. **View 1 channel.** Click R. An image is made of channels: R is red, G is green, B is blue and A is alpha, which often means how opaque a pixel is. You can view each channel on its own.
5. **All channels again.** Click RGBA. RGBA shows all channels together.
6. **Smaller copies.** A texture usually also holds smaller copies of itself, called mips. The game uses a smaller copy when the surface is far away. Click a copy to view it.
7. **Facts about the texture.** Here you see the size, the format and other facts about the texture.
8. **Classic view.** Click "Classic view (layers)". The classic view is a simpler way to view a texture. It can also step through layers. A texture with several layers opens in it automatically.
9. **Alpha in the classic view.** Click the check box. This check box shows or ignores transparency. The checker pattern behind the picture makes the transparent parts easy to see.
10. **Back to the inspector.** Click "Texture inspector". The inspector is the better choice for most textures.

## Materials and shaders

View a material on a ball or a cube, find its textures and learn what shaders are.

1. **What a material is.** A material tells the game how a surface looks. It names its shaders and the textures they use. A shader is a program that runs on the graphics card. One kind, the pixel shader, works out the colour of each pixel.
2. **Select the asset.** Click its row.
3. **Change the shape.** Click the link to change the shape. The material is shown on a ball or a cube. The link names the shape you get next.
4. **Change it back.** Click the link again. A ball is good for judging shine. A cube is good for flat sides and corners.
5. **What it is made of.** The Details tab has "Dependencies", the assets this material needs, such as its textures and its shader set. "Used by" is the reverse: the assets that need this one.
6. **Find the shader set.** Click its row. A shader set ties together the 2 main shaders of a material. The vertex shader works out where the corner points of the model go on screen. The pixel shader works out the colours.
7. **Reading shaders.** A package holds shaders in compiled form, so the text you see is made from that compiled code and is not the original source. To change or build shaders, use the ReShader module.

## Look at 3D models

Turn a model around, change how it is drawn, and see its bones, collision and facts.

1. **Select the asset.** Click the row. A model is a 3D shape, usually made of many small triangles.
2. **Look around.** Drag in the preview to turn the view. Turn the mouse wheel to move closer or further away.
3. **Frame.** Click the Frame button. If you get lost, this button brings the whole model back into view.
4. **Wireframe.** Click the Wireframe button. Wireframe draws only the edges of the triangles. It shows how detailed a model is.
5. **Textured.** Click the Textured button. Textured is the normal look with all materials. Solid shows the shape without them.
6. **Collision.** Click the "Collision geometry" button. Collision geometry is a simpler, invisible shape. The game uses it to stop players and bullets.
7. **Collision off.** Click the "Collision geometry" button again. Turn it off to see the normal model again.
8. **Model facts.** This tab counts triangles, bones, materials, skins and more. If a model has body groups, which are parts you can swap, you choose them here.
9. **Its materials.** The Materials tab lists the materials the model uses.
10. **Missing materials.** If a model looks plain or grey, its materials are often in another package. Open that package too, and the model can find them.
11. **Save a picture.** "Save PNG" saves the preview as an image. RUT asks where to put it.

## Play animations

Bones, sequences, the timeline and playback speed.

1. **Select a model.** This model has bones. A bone moves the part of the model attached to it. All the bones together are called a skeleton or rig.
2. **Show the bones.** Click the Bones button. The bones are drawn as lines on top of the model.
3. **Open the sequences.** A sequence is an animation the model can play, such as standing, walking or waving.
4. **Play a sequence.** Click the first sequence. Click a row to play that sequence on the model.
5. **Find a sequence.** Type part of a name. Large models can have hundreds of sequences. Type part of a name here to narrow the list.
6. **Pause.** Click the pause button. The bar under the model works like a video player. The Space key also plays and pauses.
7. **Move through time.** Drag this bar to view any moment. The time and the frame number are beside it.
8. **Slow motion.** Change the speed. Speed 1 is normal. Smaller numbers are slower.
9. **Bind pose.** Click "Bind pose" under the model. The bind pose is the pose the model was built in, before any animation. "Bind pose" in the bar turns the animation off.
10. **Send to Blender.** Blender is a free 3D program. "Send to Blender" sends the model with the sequences you mark in the Sequences tab.

## Tables, text and small edits

Read a data table, change a value as a draft, and read text from a VPK.

1. **Select the table.** Click its row. A data table is a list of values the game reads, like a small spreadsheet.
2. **Change a value.** Change a number in the table. You can change values here. The change is only a draft, and the package on your disk stays as it is until you save.
3. **Pending changes.** Click the button to see the choices. This button counts your drafts. Click it to open a small window with the ways to save them.
4. **How to save.** "Save patched RPak" can write a new copy, which is the safe choice. "Overwrite original" changes the package you opened. Never overwrite the files of a game without a backup.
5. **Undo a draft.** Click "Reset draft". "Reset draft" restores the value from the package. The info panel lists every draft under "Patch drafts".
6. **Read a text file.** Packages also hold text, such as scripts and settings.
7. **Search in the text.** Open the Edit menu at the top and choose "Find text". A search box opens for the text you are reading. Upper and lower case do not matter.

## Listen to sounds

Play a sound and learn about sound banks.

1. **Select the sound.** A sound plays as soon as you select it, so check your volume first.
2. **The player.** Use Play and Pause to listen again. Stop returns to the start.
3. **Volume and Loop.** Volume only changes what you hear in RUT, not the file. Loop repeats the sound.
4. **Sound banks.** Games keep their sounds in banks. A bank file ends in .mbnk, and the sound data is in .mstr files beside it. Open the .mbnk with the plus, and each sound event becomes a row.
5. **Silent events.** Some events in a bank make no sound of their own. To hide them, use "Hide silent events" under Options in the details table.

## Effects and game menus

Play a particle effect, and learn how to open a RUI, the game's menu format.

1. **Select the effect.** A particle effect draws many small images to create water, fire or smoke.
2. **Watch it.** The effect plays in the middle. Drag to turn the view.
3. **Pause it.** Click the pause button. The bar under the effect has controls to play, pause, restart and repeat it.
4. **Play it again.** Click the play button. Click play to continue. The restart button beside it starts the effect from the beginning.
5. **Effect facts.** The info panel shows facts under "Particle effect". An effect can start other effects, which are listed under "Child hierarchy".
6. **Edit in ReIgnite.** "Edit in ReIgnite" opens the effect in the module that can change it.
7. **What a RUI is.** A RUI is a menu, a sign or part of the game's on-screen display. In a package, it is an asset of the type ui. It is stored as compiled code and data, not as a picture.
8. **Decompile & Preview RUI.** Select a ui asset from a game package, and the info panel shows "Decompile & Preview RUI". It turns the compiled RUI back into parts you can read and opens the preview.
9. **RUI copies.** The same RUI can be in several packages, and the list hides these copies. To see them, use "Show RUI package copies" in the "..." menu.

## The info panel

Details about an asset, its connections to other assets, and the buttons that send it to other modules.

1. **The tabs.** The tabs depend on the asset. A model has Model, Materials and Sequences. Other assets have Asset. Details is always there.
2. **Open Details.** Details shows the exact name, the type and how the asset is stored.
3. **Dependencies.** "Dependencies" lists what this asset needs. The last column shows which package contains each one.
4. **Used by.** "Used by" lists the open assets that need this one. Check it before you change something, so you know what else will be affected.
5. **The buttons.** Export saves files to a folder. Port moves the asset to another game with RePort. Pack puts it in a new package with RePackage.
6. **More actions.** Click the button and look at the list. This button opens a list of less common actions.

## Export 1 or many assets

Choose formats, export an asset with everything it needs, export many at once, and read the report.

1. **Export options.** Click the small arrow. The small arrow beside Export opens the export options.
2. **Export scope.** Open the list and pick "Selected assets only". The scope sets how much is saved. Automatic takes the asset and what it needs. For a rig, it takes only the animations. "Selected assets only" adds nothing else. "All referenced assets" takes everything that is linked.
3. **Output format.** Open the list and pick a format. "Native files" keeps the game's own formats. SMD, CAST and RMAX are for 3D programs. "QC + SMD" also writes a QC, the script used to compile the model again. "Collision OBJ" and "Collision STL" save only the collision shape.
4. **Raw data.** "Export raw diagnostic data" saves the bytes exactly as they are in the package. Leave it off unless you want to study the format.
5. **Other formats.** The image and sound formats are in Preferences, under Export.
6. **Export the asset.** Click Export, then confirm the folder. Pick that folder.
7. **Select many assets.** Hold Ctrl and click a few more rows. You can export several assets at once. Click a row, then hold Ctrl and click some more.
8. **Export them together.** Click Export, then confirm the folder. The number on the button is how many assets you selected. They are all exported to the same folder.
9. **The report.** Every export writes a report beside the folder, named after the folder with .export-report.json at the end. If a file is missing, check the report first.
10. **Exports and your project.** RUT also records each export in the open project, so you can find it again in the Project module.
