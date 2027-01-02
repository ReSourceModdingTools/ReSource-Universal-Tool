# Making maps in ReBuild

ReBuild is the map editor of RUT. The jobs below go from the first block to a map you can play.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md).

## Jobs on this page

- [The ReBuild window](#the-rebuild-window)
- [The Outliner](#the-outliner)
- [The Properties panel](#the-properties-panel)
- [Arrange the ReBuild window](#arrange-the-rebuild-window)
- [The menus of ReBuild](#the-menus-of-rebuild)
- [Keyboard shortcuts in ReBuild](#keyboard-shortcuts-in-rebuild)
- [Moving around the 3D view](#moving-around-the-3d-view)
- [Selecting objects](#selecting-objects)
- [Move, rotate and scale](#move-rotate-and-scale)
- [Undo, copy and delete](#undo-copy-and-delete)
- [Saving and recovery](#saving-and-recovery)
- [Tools and the tool strip](#tools-and-the-tool-strip)
- [Your first brush](#your-first-brush)
- [Faces and materials](#faces-and-materials)
- [Shapes, buildings and presets](#shapes-buildings-and-presets)
- [Props and the asset browser](#props-and-the-asset-browser)
- [Entities and the player start](#entities-and-the-player-start)
- [Lights and spawn points](#lights-and-spawn-points)
- [Terrain](#terrain)
- [Water, decals, vegetation and particles](#water-decals-vegetation-and-particles)
- [Sky](#sky)
- [Triggers, NPCs and ziplines](#triggers-npcs-and-ziplines)
- [Map scripts](#map-scripts)
- [Notes](#notes)
- [Asset status and game assets](#asset-status-and-game-assets)
- [NavMesh](#navmesh)
- [Build a map](#build-a-map)
- [Build a mod](#build-a-mod)
- [Live test](#live-test)

## The ReBuild window

What each part of the map editor is for.

1. **What ReBuild is.** ReBuild is a map editor. A map is a place in the game: its floors and walls, the objects in it, the lights and the points where players appear. You put the map together here, and ReBuild turns it into a file the game can load.
2. **Words you will see.** A brush is a simple solid shape, such as a wall or a floor. A prop is a finished 3D model, such as a crate or a tree. An entity is an object with a job, such as a light, a door or a player start. Together they are called objects.
3. **The File menu.** Click File. Making, opening and saving maps all start in this menu.
4. **3 ways to start.** New map gives you the empty map: a floor, a player spawn and a skybox. Open map... opens a map file from your disk. Open a map from the game... reads a map that came with the game, so it needs the game's files on this PC. To open the reference map, a sample that holds 1 of everything, use Start on in the bar above the view.
5. **If you have unsaved changes.** New map and Open map... replace the map you have open. If it has unsaved changes, a window named Unsaved map appears first. It offers Save and continue, Discard, which throws the changes away, and Cancel.
6. **The 3D view.** The viewport is your window into the map. This is where you select, move and build things.
7. **The Outliner.** The Outliner lists everything in the map. Use it to find an object that is hidden behind another one, or one that you only know by name.
8. **The Properties panel.** Properties shows the settings of the selected object, such as its position, size and material. The icons at its edge switch between pages of settings.
9. **The Place panel.** Place is the catalogue of things you can add to a map.
10. **The Content panel.** Content is where you browse assets. An asset is a finished piece of game content, such as a model or a material. A material defines how a surface looks: its image, its shine and its bumps.
11. **The bar above the view.** This bar holds New map, Open map, Save map, Undo and Redo, Start on, a search button and the layout buttons. Start on picks the map ReBuild opens when it starts. Rest the mouse on an icon to read its name.
12. **The status text.** Here ReBuild tells you what it just did, or why something did not work. When a click seems to do nothing, read this line first. Rest the mouse on it to see the full text.

## The Outliner

Find, select and hide objects in the list of the map.

1. **A list of the whole map.** Objects are listed by class. The class of an entity is its type and decides what it does. For example, light is a light source and info_player_start is a place where a player appears.
2. **Open a class.** Each heading shows a class name and the number of objects in it. Click a heading to open or close it. func_group is the class of brush groups.
3. **Select from the list.** Click a row to select that object in the map. Hold Ctrl to add it to the selection.
4. **Find by name.** Type part of a name, a class or a target name to shorten the list. A target name is a label you give an entity so that other entities can refer to it.
5. **Clear the filter.** Delete the text in the filter field. While there is text in the field, only matching objects are listed. If an object seems to be missing, clear the field.
6. **Show only 1 type.** Click Brushes. These buttons limit the list to brushes, props or gameplay entities.
7. **Show everything again.** Click All. All removes the limit and lists every object.
8. **Layers.** Click Layers. The switches in Layers hide whole kinds of objects in the 3D view: Static props, Point entities and Decals. A decal is an image laid on a surface, such as a poster. Hidden objects stay in the map.
9. **Hide the markers.** Click Point entities. Point entities have no shape of their own, so ReBuild draws a marker for each. This switch hides the markers. Click it again to show them.
10. **List options.** Click the Filter options button. This button holds Expand and Collapse for the whole list, and Auto focus. With Auto focus on, the camera moves to each object you click in the list.

## The Properties panel

The pages of settings and what is on each.

1. **Settings follow the selection.** Properties always shows the selected object. With nothing selected, the Object page shows the map's own scripts instead.
2. **The Object page.** Class at the top says what type of entity this is. Below it are the properties that class understands, such as Position and Rotation. Each property is a row with a name and a value.
3. **Change a value.** Position holds 3 numbers, for X, Y and Z. Z is the height. Type a new number and press Enter to move the object there.
4. **Size of a brush.** For brushes, the top of the page shows Width, Depth and Height. Width runs along X, Depth along Y and Height along Z. Type a number and press Enter to resize the brush exactly.
5. **The Material page.** Click the Material icon. This page chooses a material and applies it to surfaces. See [Faces and materials](#faces-and-materials).
6. **The Surface page.** Click the Surface icon. Surface sets how a material lies on the selected faces: its scale, its rotation and where it starts. A face is 1 flat side of a brush.
7. **The 3D view and lighting page.** Click the 3D view and lighting icon. This page sets what the viewport shows and how it is lit. These settings belong to the editor, not to the selected object.
8. **The Skybox page.** Click the Skybox icon. A skybox is the sky you see around the map. See [Sky](#sky).
9. **The Notes page.** Click the Notes icon. Notes are reminders for you and your team, pinned to a place in the map. See [Notes](#notes).
10. **Search the pages.** If you know the name of a page but not where it is, type the name here. ReBuild opens the page that matches.

## Arrange the ReBuild window

Move panels, pick a layout and find commands.

1. **Panels can move.** Every panel has a tab with its name. Drag the tab to another panel or to an edge of the window, and drop it on 1 of the marks that appear. To resize 2 panels, drag the line between them.
2. **Ready made layouts.** Click the Layout button. A preset is a saved arrangement of all panels. Click this button to see the presets, each with a small picture. ReBuild starts with Studio.
3. **Try Workbench.** Studio has Place and Content on the left, and the Outliner above Properties on the right. Workbench puts the Outliner and Properties on the left and Content along the bottom.
4. **Floating panels.** Click Floating. Docked panels sit side by side. Floating panels lie on top of a larger 3D view, and you can put them anywhere.
5. **Dock them again.** Click Docked. Docked returns every panel to its column.
6. **Only the 3D view.** Click the full viewport button, or press Ctrl+Space. This button hides all panels, so the map fills the whole window. The default shortcut is Ctrl+Space.
7. **Bring the panels back.** Click the button again, or press Ctrl+Space. The same button or shortcut shows all panels again.
8. **Hide only the right side.** Click the Right panels button. These buttons show or hide 1 side of the window. They are useful on a small screen.
9. **Workspaces.** A workspace is set up for 1 kind of work, such as Terrain or Lighting. Each has its own tools and remembers its own layout. Click a name to switch. Layout is the workspace for brushes, props and everyday work.
10. **Find any command.** Click the search field, or press F3 or Ctrl F. The search window finds tools, settings, panels, layouts and the objects in your map. It is the quickest way when you forget where something is. The default keys are F3 and Ctrl F.
11. **Use the search.** Type a few letters, such as grid, and pick a result with the mouse, or with the arrow keys and Enter. Escape closes the window.
12. **Keep your own layout.** To keep an arrangement you like, open the Layout list and use Save current layout to give it a name. Import or export presets shares it as a file.

## The menus of ReBuild

What is in each menu.

1. **The menu bar.** Every command of ReBuild is in 1 of these menus. The keys written beside a command are its shortcut.
2. **File.** File holds the commands for whole maps.
3. **Inside File.** Recent projects lists the maps you opened last. Save writes to the same file, and Save as... asks for a new name. Older versions... brings back work after a crash.
4. **Edit.** Edit holds the commands for selected objects.
5. **Inside Edit.** Here you find Undo and Redo, the copy commands, Delete selection and the group commands. Snap selection puts objects back on the grid.
6. **View.** View controls what you see. Nothing in it changes the map.
7. **Inside View.** The top part sets the layout and opens panels. Below it are Frame selection, the grid switches and Wireframe. Text size makes all text larger or smaller, from 75 to 175 percent.
8. **Asset problems.** Asset problems lists models and materials that ReBuild could not find or read. Check it when a surface or a model is missing.
9. **Add.** Add puts new objects into the map.
10. **Inside Add.** Box brush, Player start and Point light are the basics. Curved brushes... makes round shapes. Vegetation and scatter... spreads many small models over an area.
11. **Brush.** Brush holds the commands for solid shapes.
12. **Inside Brush.** Clip brushes cuts a brush in 2. Presets... and Building... place ready-made shapes. Material paint and Surface properties change how faces look.
13. **Terrain.** Terrain is ground with hills and valleys.
14. **Inside Terrain.** Add terrain tile makes a flat piece of ground that you can sculpt. Stitch terrain tiles... joins the edges of neighbouring pieces. See [Terrain](#terrain).
15. **Build.** Build turns your map into something the game can load.
16. **Inside Build.** Build map makes the map file. Build mod makes a folder the game can install. Test in game starts the game in your map. See [Build a map](#build-a-map), [Build a mod](#build-a-mod) and [Live test](#live-test).
17. **Window.** Window opens the specialised tools.
18. **Inside Window.** This menu lists the tools for triggers, NPCs, ziplines, water, sky and more. An NPC is a character the computer controls. The NavMesh marks where NPCs can walk.
19. **Help.** Help holds explanations and the tutorials.
20. **Inside Help.** Editor controls shows a short list of mouse and key controls. The tutorials also start from here.

## Keyboard shortcuts in ReBuild

Look up a key and change it. Every key is in [Controls and shortcuts](../controls.md).

1. **Open the list.** Click Window, then Keyboard shortcuts... This window lists every command that can have a key. Open it with Keyboard shortcuts... in the Window menu.
2. **Look up a key.** Type the name of a command or a key in the search field. Click a key in the list to change it. Changes apply to your own ReBuild, so change a key only if you mean to.
3. **Presets and files.** The preset list replaces all keys with a ready-made set. Export... writes your keys to a file, so you can take them to another PC.
4. **Where keys work.** Copy, paste and save work anywhere in ReBuild. Undo, delete and the tool keys only work while the mouse is over the 3D view, so typing in a panel does not change the map.
5. **Practice: rotate.** Put the mouse over the view and press Ctrl+R. Tools have shortcuts too. The default for Rotate is Ctrl+R.
6. **Practice: scale.** Put the mouse over the view and press S. The default key for Scale is S.
7. **Practice: grid size.** Hold Shift and turn the mouse wheel over the view. Hold Shift and turn the mouse wheel over the view to double or halve the grid size. A large grid suits walls and a small one suits details.
8. **A short list on 1 page.** Editor controls in the Help menu shows the most used mouse and key controls.

## Moving around the 3D view

Fly, focus on an object and choose how the map is drawn.

1. **Fly like in a game.** Hold the right mouse button and press W, A, S or D. Hold the right mouse button in the view and move the mouse to look around. While you hold it, W and S move forward and back, A and D move left and right, Q moves up and E moves down.
2. **Fly faster or slower.** Change Fly speed. Turn the mouse wheel while you hold the right mouse button to change the flying speed. Hold Shift for a boost. To set an exact speed, use the 3D view and lighting page of Properties.
3. **Jump to an object.** Put the mouse over the view and press F. Focus moves the camera until the selected object fills the view. It is the fastest way back when you are lost.
4. **See the whole map.** Put the mouse over the view and press Home. Frame whole map moves the camera back until everything fits in the view. The default key is Home, and the same command is in the View menu.
5. **The axis widget.** The small widget in the upper right of the view shows directions. X and Y run along the ground and Z points up. Click an axis to look straight along it, or drag the widget to orbit the map.
6. **The bar inside the view.** The buttons on this bar change how the view looks and how the tools behave. They never change the contents of your map. Rest the mouse on a button to read its name.
7. **Wireframe.** Click the Wireframe shading button. Shading is the way surfaces are drawn. Wireframe draws only their edges, so you can see through walls and check where shapes meet.
8. **Solid shading.** Click the Solid shading button. Solid shows plain surfaces with light and shadow but no images. Use it to judge shapes and lighting.
9. **Textured shading.** Click the Textured shading button. Textured shows every surface with the image from its material and is the normal way to work. The 4th button uses the game's own shaders, the programs on the graphics card that calculate how surfaces look.
10. **The ground grid.** Click the ground grid button. The grid is a pattern of evenly spaced lines that helps you judge sizes and line things up. This button shows or hides it. Background grid in the View menu does the same.
11. **Hide the overlays.** Click Overlays. Overlays are the helper drawings on top of the map: the grid, guides, labels, handles and notes. This button hides them all, so you see the map as a player will. Your objects stay visible.
12. **Show the overlays again.** Put the mouse over the view and press Shift+Alt+Z. The same button shows them again. The default shortcut is Shift+Alt+Z. If the handles or the grid ever go missing, check this button first.
13. **Straight views from above and the side.** Orthographic views show the map flat, like a floor plan, with no perspective. They are useful for lining up walls exactly. This panel shows one next to the 3D view.
14. **More view settings.** This page of Properties holds the remaining view and light settings, such as Rotate snap step and New brush size. Open it at any time with 3D View Settings in the View menu. Next, learn Selecting objects.

## Selecting objects

Pick 1 object, several objects or a whole group.

1. **Why you select.** Tools work on the selection, which is the set of objects you picked. Selected objects are highlighted in the view and in the Outliner.
2. **The Select tool.** Click Select. Select picks objects and shows no handles, so you cannot move something by accident. The default key is W.
3. **Pick 1 object.** Click an object. Clicking an object selects it and deselects everything else.
4. **Pick more objects.** Hold Ctrl and click another object. Hold Ctrl while you click to add an object to the selection. Clicking a selected object this way removes it. Hold Shift instead to select the objects in between too.
5. **Pick what is behind.** Click the same spot again to select the object behind the one you picked. This helps when objects overlap.
6. **Draw a box around objects.** Drag a box from empty space across the map. Drag from empty space to draw a rectangle. Everything it touches is selected. The camera is now outside the room, so there is empty space around it.
7. **Clear the selection.** Put the mouse over the view and press Escape. Escape clears the selection. If a tool is active, the first press leaves the tool and the next one clears the selection.
8. **Groups.** The steps are 2 brushes in a brush group. A group acts as 1 object, so clicking any part selects all of it. Hold Alt while you click to pick a single brush inside the group.
9. **Make 1 group out of several.** Put the mouse over the view and press Ctrl+G. Grouping keeps them together when you move them. The same command is Group brushes in the Edit menu.
10. **Take the group apart.** Put the mouse over the view and press Ctrl+U. Ungrouping leaves every brush where it is and only removes the link between them.
11. **Hide the selection.** Put the mouse over the view and press H. Hiding removes an object from the view so you can work behind it. The object stays in the map and in the file.
12. **Bring hidden objects back.** Put the mouse over the view and press Alt+H. Alt+H shows everything you hid.

## Move, rotate and scale

Change where an object is, which way it faces and how large it is.

1. **The Move tool.** Click Move. Move shows 3 coloured arrows on the selection, 1 for each axis. The default key is Q.
2. **Move the object.** Drag 1 of the arrows on the object. Drag an arrow to move the object along that axis only. You can also drag the object itself.
3. **The last action bar.** After a move, a small bar in the lower left of the view names the action and lists its numbers. Change a number there to correct the move without starting over.
4. **Undo.** Click Undo, or press Ctrl+Z with the mouse over the view. Undo takes back your last change. Use it freely, because it makes experimenting safe.
5. **Grid snapping.** Drag the Grid number, or set it to 32. With snapping on, objects move from grid line to grid line, so walls meet without gaps. Grid sets the size of 1 step in units. A unit is the game's measure of length, close to 1 inch.
6. **Turn snapping off and on.** Click the grid snapping button. This button switches grid snapping on or off. Leave it on for walls and floors. To skip snapping just once, hold Alt while you drag.
7. **Snap to objects.** Click Snap to objects. With this on, a moved object also snaps to the edges of nearby objects, so you do not have to line them up by eye.
8. **Collide.** Click Collide. Collide stops a moved object at surfaces it would otherwise pass through. It only helps with placement in the editor and does not change how the object behaves in the game.
9. **Rotate.** Drag 1 of the rings on the object. Rotate shows rings around the selection. Drag a ring to turn the object around that axis. Hold Ctrl to turn in steps. Rotate snap step on the 3D view and lighting page sets their size. For an exact angle, click a ring, type the degrees and press Enter.
10. **Scale.** Drag a scale handle on the object. Scale makes the selection larger or smaller. Drag an arrow to stretch it along 1 axis, or the handle in the centre to scale all of them. Hold Ctrl for steps of 0.1 and Shift to keep the proportions.
11. **Move with the keyboard.** Put the mouse over the view, press G, move the mouse, then click. Press G and the selection follows the mouse. Press X, Y or Z to keep it on 1 axis. Click to accept, or press Escape to cancel. R does the same for rotating.
12. **Return to the grid.** Snap selection in the Edit menu puts the selected objects back on the grid lines. Use it after moving something with snapping off.
13. **Exact numbers.** When an object must sit at an exact position, type the numbers.

## Undo, copy and delete

The everyday commands of the Edit menu.

1. **Copy.** Press Ctrl+C, or click Copy in the Edit menu. Copy remembers the selected objects and changes nothing in the map. The copy is kept even when you open another map.
2. **Paste.** Press Ctrl+V, or click Paste in the Edit menu. Paste adds the copied objects to the map. The new object appears 1 grid step beside the old one and is selected, ready to move.
3. **Undo and redo.** Click Undo. Undo steps back through your changes, 1 at a time. Redo restores what you just undid. A new change made after an undo replaces the undone ones.
4. **Redo.** Click Redo. Redo brings the pasted object back. The default shortcut is Ctrl+Y, with the mouse over the view.
5. **Duplicate.** Press Ctrl+D, or click Duplicate in the Edit menu. Duplicate copies and pastes in 1 step. What you copied earlier is kept and can still be pasted.
6. **Cut.** Press Ctrl+X, or click Cut in the Edit menu. Cut removes the selection and remembers it, so you can paste it back. The first paste puts it exactly where it was.
7. **Delete.** Put the mouse over the view and press Delete. Delete removes the selection without remembering it, but Undo still brings it back.
8. **Take it back.** Click Undo to bring the object back. Undo works for all of these commands.

## Saving and recovery

Save maps and recover work after a crash.

1. **2 kinds of map files.** ReBuild's own format ends in .rmap and keeps everything you make here. The older .map format is plain text that other map editors can read. Use .rmap for your own maps.
2. **Make a change.** Drag the object.
3. **Save.** Click Save map, or press Ctrl+S. Save writes the open map to its file and replaces the previous contents.
4. **Saving happens in the background.** You can keep working while a map is being written. When it is done, the status text shows Saved and the file name.
5. **Save under a new name.** Save as... in the File menu asks for a name and a place. From then on, you are working on that new file. Use it before a big change to keep the older version. ReBuild asks before it replaces an existing file.
6. **Older versions.** Click File, then Older versions... An older version is a spare copy of your map that ReBuild makes automatically. If the program or the PC crashes, you can restore your work from it.
7. **The Older versions window.** Keep older versions while I work turns this on, and Save one every sets the seconds between them. Open as a new map opens the selected version as a new map, so your files are never replaced. Click Close when you are done.
8. **You know the editor.** You can now open, move around, select, change and save a map. Start with Tools and the tool strip, then Your first brush.

## Tools and the tool strip

What each tool does and how to switch between them.

1. **The 3D view.** This is where you build your map, the level the game loads.
2. **The tool strip.** Each button is a tool, and the active tool decides what a click in the view does. The highlighted button is the active tool. Point at a button to read its name and shortcut.
3. **Select.** Click Select. Select picks objects. It never creates or moves anything, so it is the safe tool to return to.
4. **Move.** Click Move. Move puts 3 arrows on the selected object. Drag an arrow to slide the object along that axis only. A sideways move then keeps its height.
5. **Rotate.** Click Rotate. Rotate puts rings around the selected object. Drag a ring to turn the object around that axis.
6. **Scale.** Click Scale. Scale makes the selected object larger or smaller. For an exact size, type it in Properties.
7. **The options row.** This row above the view belongs to the active tool and changes with it. Look here to adjust how a tool behaves, for example to change the grid it snaps to.
8. **Measure.** Click Measure. Measure shows the distance between the points you click. Distances are in units, the game's measure of length.
9. **Leave a tool.** Go back to Select. Click Select to leave the current tool. Do this whenever a click in the view does something you did not expect.

## Your first brush

Place, size and cut solid blocks.

1. **The Place panel.** Place holds everything you can add to a map. The column of buttons lists the categories. Click a category to see what it offers.
2. **Open Geometry.** Click Add shape (Geometry). Geometry holds brushes. A brush is a solid block, and floors, walls and ramps are all built from brushes.
3. **Pick Box.** Click Box. Every shape has a picture. After you click one, an outline of the block follows the cursor in the view.
4. **Place it in the map.** Click a free spot on the floor. An orange outline means the block fits, and red means something is in the way. Click to place the block at the size shown. To set the size yourself, drag to draw its floor area, then move the cursor to set the height and click.
5. **While you place.** Press R to turn the outline. Hold Shift while you click to keep placing blocks, and press Esc to stop. The block you placed stays selected, so you can change it right away.
6. **Type an exact size.** Change Width, Depth or Height of the selected block. The Object tab in Properties shows the selected block. Width, Depth and Height are its size in units. Exact sizes help blocks line up without gaps.
7. **Drag a side.** Drag a handle on the block. A selected block also has handles on its sides. Drag a handle to pull that side out or push it in. The opposite side stays where it is. Each drag is 1 undo step.
8. **Other shapes.** Click Cylinder, then click in the view. Every other shape is placed the same way. Use a wedge as a ramp and an arch as a round doorway. While a shape follows the cursor, Properties shows its settings.
9. **Cut a brush.** Click Clip. Clip cuts the selected brush along a line. With the tool active, click 2 points across the brush. A 3rd point tilts the cut. You can keep the front, the back or both halves.

## Faces and materials

Choose how every surface looks.

1. **Select a brush.** Click a brush in the view. A face is 1 flat side of a brush. A material defines how a surface looks, such as concrete or metal. Every face can have its own material.
2. **The Material tab.** Click Material. The Material tab in Properties shows the material of the selection. With nothing selected, it sets the material for new brushes.
3. **The Materials list.** Materials in Content lists the loaded materials. Type part of a name in the search box and click a tile to choose it. Game packages are the files that hold game assets. Until you load some, the list has only tool materials.
4. **Apply it to the whole brush.** Choose a tile, then click Apply to selection. This gives every face of the selected brush the chosen material.
5. **Work on 1 face.** Click Face select. Face select picks a single face, where Select picks the whole brush.
6. **Pick the face.** Click 1 side of the brush. The face you pick is outlined in the view.
7. **Fit the material.** Change Scale, Shift or Rotation. Surface shows the settings of the picked face. Rotation turns the material, Scale makes its pattern larger or smaller and Shift slides it. Use them to line up a pattern with an edge.
8. **Push or pull the face.** Move the face with Push / pull. Push / pull in the same tab moves only this face, so the brush grows or shrinks on that side.
9. **Paint faces.** Click Material paint. Material paint applies the chosen material to every face you click. Use it to cover a room quickly.
10. **Stop painting.** Click Select. Leave the tool when you are done. Otherwise your next click paints again.

## Shapes, buildings and presets

Reuse groups of objects and generate new ones.

1. **Open Presets.** Click Presets. A preset is a saved group of brushes, models or both that you can place as often as you like.
2. **Find a preset.** All, Brushes, Models and Mixed choose what is listed. Search presets finds a preset by name. The Shapes category holds rooms, stairs and other shapes that ReBuild generates for you.
3. **Open a shape.** Click a shape in the Shapes category. Click a shape to show its settings below the list.
4. **Set it up.** Dimensions sets the size in units. Repeat makes copies in a row, or a stack along Z, and Spacing is the gap between them. Preview shows the result in the view before anything is added.
5. **Add it to the map.** Click Place brushes, then click in the view. Place brushes attaches the shape to your cursor so you can click a spot. Create at this position adds it at the position typed under Position.
6. **Buildings.** A building preset stacks floors, called tiers, from bottom to top. Add tier adds another. Floors and Floor height set how tall a tier is. Setback makes it narrower than the tier below. Model tiers and facades need assets from a game package.
7. **Keep your own.** To make your own preset, select objects and click Save selection. Type a name and a category, then click Save to write it to your preset files. Only do this for things you want to keep.

## Props and the asset browser

Find models and place them in the map.

1. **Open Props.** Click Model (Props). A prop is a model placed in the map, such as a crate or a tree.
2. **Where models come from.** The tiles are models from an installed game or from loaded packages. ReBuild includes no game models, so without either the list is empty.
3. **The Models tab.** Models in Content is the same list with more room. Loaded shows models that are ready now. Map RPaks sorts them by map package. An RPak is one of the game's package files, and Open RPak... loads one you choose.
4. **Choose its class.** Type sets the class of the placed model, which decides what it can do. A static prop never moves and costs the game the least. Other classes can move, play animations or be opened.
5. **Size and model settings.** Open Placement to set the scale, angle, size and skin before you place the model. A skin is an alternative set of materials. Bodygroups are parts that can be switched. The same box edits the model once it is placed.
6. **Place a prop.** Click a tile, then click in the view. Hold Shift to place several. You can also drag a tile into the view.
7. **Placement options.** These options appear while you place. Snap to objects lines a prop up with its neighbours. Align to view turns it to face you. Collide stops you from placing it inside something else.
8. **Change it later.** With the prop selected, Object shows its class, model, position, rotation and scale, then all its properties. Click the class at the top to change it. Add property adds a property.
9. **Everything in 1 list.** Assets shows materials, models and particles together. Use it when you do not know which kind of asset you need.

## Entities and the player start

Add objects that do something.

1. **Open Entities.** Click Entities. An entity is an object with a function, such as a light, a sound, a door or a place where players appear.
2. **Find the player start.** Type `info_player_start`. A map needs a place where the player appears. The class name of that entity is `info_player_start`. The search checks names and descriptions.
3. **Pick it.** Click the player start in the list. Click it under All entities, and its marker follows your cursor.
4. **Place it.** Click on a floor. Place it on top of a floor. Press R to turn it, so the player faces the right way at the start.
5. **Read its settings.** Position is where the entity is and Rotation is which way it faces. Type a new value and press Enter to apply it.
6. **Add a property.** Click Add property. Properties lists everything that is set on the entity. Add property shows every property its class takes, with what it does and its default. You can also type a name of your own.
7. **Change a property.** Add or change any property. Choose a property, set its value and click Add. It is then in the list, where you can change it at any time. Right-click its name to remove it, so the game uses its default.
8. **Clear the search.** Clear the search box. Clear the search so that Place shows the whole list again.

## Lights and spawn points

Light the map and mark where players and others appear.

1. **Open Lighting.** Click Lighting. A map with baked light is dark wherever no light reaches. The Lighting category holds the lights.
2. **Add a light.** Click a light, then click in the view. A point light shines in all directions. A spot light shines in a cone, like a torch.
3. **Light settings.** Selected lights changes the lights you picked. Colour tints the light, and Temperature (K) goes from warm to cold. Brightness is its strength and Range is how far it reaches.
4. **Find any light.** Scene lights lists every light in the map. Solo shows only that light, so you can judge it on its own.
5. **Open Spawns.** Click Spawns. The Spawns category holds markers for where players and others appear.
6. **Add a spawn.** Click a marker, then click on a floor. Leave room around the marker, so nobody appears inside a wall.

## Terrain

Shape and paint the ground.

1. **Open Terrain.** Click Terrain. Terrain is ground made from a grid of points that you can raise and lower.
2. **Add a tile.** Click Add tile, then click in the view. A tile is a flat sheet of ground. Under New tile, Size (cells) is the number of squares per side and Spacing (u) is the size of each square. Smaller squares allow finer shapes but cost more performance.
3. **Pick a brush.** Click a sculpt brush. The tiles at the top are brushes for sculpting. They raise, smooth, level or roughen the ground, or cut it into steps. Point at a brush to read what it does.
4. **Brush settings.** Brush radius (u) is the size of the brush. Strength is how fast it works. A higher Hardness keeps the full strength closer to the edge.
5. **Sculpt.** Drag on the terrain tile. Drag on the ground to shape it. Each stroke is 1 undo step.
6. **Refine, Thicken and Erode.** Selected terrain works on the whole tile. Refine splits every triangle into 4 for finer work. Thicken adds an underside. Erode wears the ground down as rain would.
7. **Join 2 tiles.** The Stitch tiles group appears when exactly 2 tiles are selected. Stitch joins their open edges. Tolerance (u) is how far apart the edges may be.
8. **Open Paint.** Click Blend paint (Paint). Paint applies materials to the selected terrain in layers.
9. **Layers.** Base covers everything, and Add layer adds a material on top of it. Paint applies the layer, Erase removes it and Smooth softens the border. The materials come from loaded packages.

## Water, decals, vegetation and particles

Add detail and life to the map.

1. **Open Water.** Click Water. Water fills a box-shaped volume in the map.
2. **Draw water.** Choose water sets the material and Depth (u) sets how deep the water is. Drag in the view to draw it, or use Add with these bounds for an exact box. Water materials come from game packages.
3. **Open Decals.** Click Decals. A decal is an image laid on a surface, such as a sign or a stain.
4. **Place a decal.** Choose decal picks the image. Click a surface to place it at the size shown in Size (u), or drag to set the size. Rotation (deg) turns it. The images come from game packages.
5. **Vegetation.** Vegetation paints the models you pick wherever you drag. Use it for grass, trees and rocks. It is in Props under Prop tools and presets, and it needs models from a game or a package.
6. **Control the brush.** Spacing (u) is the smallest gap between plants, and Density is how many are placed in an area. Scale sets the smallest and largest random size, so they do not all look the same.
7. **Particles.** Particles places effects such as smoke or sparks. Pick an effect, then click in the view. Scale sets its size. Start active plays it from the start of the map. The effect must be loaded before you build.
8. **Change an effect.** With a placed effect selected, the effect row in Object replaces it and Effect preview plays it. EFCT is the file type of game effects. You can make your own in ReIgnite.

## Sky

Set the sky and the distant scenery.

1. **Open Sky.** Click Sky. The Sky category sets what players see above and far beyond your map.
2. **Ready-made skies.** The tiles are the skies of your installed maps. Click one to use that sky in the open map. Undo restores the old one. Without an installed game, the list says No skies found.
3. **Add an empty sky.** Click Add empty sky. Distant scenery is a small model of the surroundings, seen by a sky camera. The game draws it behind the map as if it were many times larger. Add empty sky creates that camera and needs no game files.
4. **Work inside the sky.** Go to sky moves your view to it. Show only the sky hides the rest of the map. Place new models in sky puts the models you add next into the small scene at the right size.
5. **Keep a sky.** Save as sky stores this sky in your own sky list so other maps can use it. Save writes a file, so click it only if you want to keep the sky.

## Triggers, NPCs and ziplines

Make the map react to players.

1. **Open Triggers.** Click Triggers. A trigger is an invisible volume that reacts when something enters or touches it.
2. **Draw a trigger.** Click a type, then drag on the floor in the view. Each tile is a trigger type. Point at a tile to read what it does. Height (u) is how tall new triggers are.
3. **Outputs.** An output tells another object to do something when an event happens. When is the event, Target is the object and Action is the command. Delay (s) is the wait before it runs. Pick target lets you click the object in the view.
4. **Open NPCs.** Click NPC nodes (NPCs). An NPC is a character the game controls.
5. **Place an NPC or a point.** Click a tile, then click in the view. Points tell NPCs where to appear, walk or take cover. Press Esc to stop placing.
6. **Open Ziplines.** Click Ziplines. A zipline is a cable that players can ride.
7. **Set both ends.** Click 2 points in the view, then click Add zipline. The 1st click sets the start of the cable and the 2nd sets the end. Then drag a round handle to slide an end, or an arrow to lift it. When both ends are right, click Add zipline.
8. **Sag and speed.** Sag (u) is how far the cable hangs below a straight line. Speed is how fast players ride. Reverse swaps the start and the end. Changes to a selected zipline apply at once.

## Map scripts

Attach scripts to the map.

1. **Select nothing.** Click empty space in the view. A script is a text file with code that the game runs. The map's own scripts are shown when nothing is selected.
2. **Add a level script.** Click an Add button under Map scripts. A level script belongs to this map and starts with it. The Add buttons create one for the server, which runs the game rules, the client, which runs on each player's PC, or both. The script is stored in the map, so undo removes it.
3. **Edit it.** Click a script in the list to edit its text. Save script puts the text into the map, and Close leaves the editor. Nothing is written to disk until you save the map. ReWire teaches you to write scripts.
4. **Scripts on 1 entity.** With 1 entity selected, the Script section attaches a new or existing script to that entity only. Detach removes it again.

## Notes

Leave reminders in the map.

1. **Open Notes.** Click Notes. Notes are reminders for you and your team. They are never part of the built map.
2. **The Annotate tool.** Click Annotate. With this tool active, clicking in the view creates a note.
3. **Pin a note.** Click something in the view. Click a surface or an object to pin a note there, or drag to mark an area. With Pin onto objects on, the note follows its object when the object moves.
4. **Write it.** Type a note, then click outside the box. Type the text, then click outside the box to store it in the map. Saving the map writes it to disk.
5. **Finish a note.** Turn on Resolved when the job is done. All, Open and Resolved choose which notes are listed. Delete note removes a note, and undo brings it back.

## Asset status and game assets

See what is loaded and what is missing.

1. **What is an asset.** An asset is a file the map uses, such as a model, a material or an effect. The status in the view shows whether packages are still loading and how many assets have a problem. Click it for details.
2. **Asset problems.** Asset problems in the View menu lists assets the map uses that were not found. Load the package that holds the asset, or choose another one. A missing asset may stop a build.
3. **Browse the game.** This page lists the models and materials of an installed game. Choose game folder tells ReBuild where the game is, and Detect again searches for it. Without a game, the page says Game files not found.
4. **Use a game asset.** Load from game makes the chosen asset ready to use. Use on brushes applies a material to the selected brushes. Copies, Direction and Spacing place a row of models.

## NavMesh

Define where NPCs can walk.

1. **Open NavMesh.** Click NavMesh. The NavMesh is a map of the floor that NPCs can walk on. You need it only if the map has NPCs.
2. **NPC sizes.** Each tile is a body size. Pick the sizes that your NPCs have. Generating more sizes takes longer.
3. **Preview it.** Click Generate and wait. Generate calculates the NavMesh so that you can look at it. This is a preview and does not change your map.
4. **Look at it.** Show in viewport draws the walkable floor over the map. The line above it counts the separate areas. NPCs cannot get from one area to another without a jump or a ladder.
5. **Place it in the map.** The preview is not in your map yet. With Include in build on, the build creates the NavMesh for the finished map. Generate turns this option on for you.

## Build a map

Turn your work into a file the game can load.

1. **What building does.** Building turns the open map into a BSP, the map file the game loads. The map you edit is not changed. A map needs at least a floor and an `info_player_start`.
2. **The Build panel.** This panel holds everything for building.
3. **Map name.** The game loads the map by this name. It must start with mp_ and is not the title players see.
4. **Output.** This is the folder the build writes to. If you choose none, the folder of your saved map is used. Every build makes a new folder inside it, so older builds are never replaced.
5. **Target.** Choose Map. Map makes only the map files. Game mod also makes a mod, a folder that a game with mod support can load.
6. **Lighting.** Choose Unlit for this 1st build. Unlit is fast and good for testing. Baked calculates light and shadow and stores them in the map, which gives the finished look but takes longer.
7. **Build it.** Click Build map. If something is missing, the reason appears under the button.
8. **What the stages mean.** Wait for the build to end. This line shows the current stage. ReBuild checks the map, takes a copy, turns shapes into game surfaces and adds props, objects and light. Finally it checks the file and saves it. Cancel stops the build.
9. **Read the result.** Map ready means the build worked, and Open folder shows the files. If it failed, the list names each problem. Click the object of a problem to jump to it, and open How to fix for help.
10. **Details and advanced options.** Details is the full log. The advanced options limit how many CPU threads and how much memory a build uses. Pack used assets puts the models and materials of the map into its own package.

## Build a mod

Make a folder that the game can install.

1. **Choose Game mod.** Choose Game mod. This mod is a folder that adds your map to the game.
2. **Mod settings.** Open Mod to set the Name, Author, Description and Version. Pack map files puts the map into the mod's archives. Extra packages adds package files you choose.
3. **Build it.** Click Build mod. Nothing is installed into a game.
4. **Wait for both steps.** Wait for the build to end. Step 1 builds the map and step 2 makes the mod. Cancel stops the build.
5. **Check the result.** Map and mod ready means both steps worked. Open folder shows the files.

## Live test

Play your map in the game.

1. **Open Test.** Click Test. Test builds a mod, installs it and starts the game on your map. This needs an installed game.
2. **Game and Mods.** Game is the folder that holds the game program. Mods is where the mod is installed. The line Mod goes to shows the exact folder, so read it before you test.
3. **Program and Launch options.** Program is the file that starts the game. In Launch options, {map} is replaced by the name of your map.
4. **Test in game.** This button writes the mod into the folder named above and starts the game.
5. **What happens.** Test builds the mod, installs it, then waits for the game to load the map. If a step fails, the message says why. Choose the game folder means that the Game row is empty. That row shows the game chosen in the menu bar, and a folder you pick there counts for all of RUT. A test that runs keeps its game when you choose another.
6. **The whole loop.** Change the map, test it and repeat. Use Unlit while you work, because it is fast, and Baked for the finished map.
