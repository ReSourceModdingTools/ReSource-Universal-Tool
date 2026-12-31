# Models, bones and animation

ReMDL compiles models, edits their recipes and takes finished models apart.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md).

## Jobs on this page

- [Your first recipe](#your-first-recipe)
- [Compile a model](#compile-a-model)
- [Read and edit a QC](#read-and-edit-a-qc)
- [Look at your model](#look-at-your-model)
- [Bones](#bones)
- [Animations](#animations)
- [Add parts to a model](#add-parts-to-a-model)
- [Recipe pieces](#recipe-pieces)
- [Collision and ragdolls](#collision-and-ragdolls)
- [Take a model apart](#take-a-model-apart)
- [Look inside a file](#look-inside-a-file)
- [Advanced collision tools](#advanced-collision-tools)

## Your first recipe

Turn a plain mesh file into a QC recipe.

1. **From a shape to a recipe.** 3D programs such as Blender can save a shape as an SMD file. A game model also needs a name and some settings, and those go in a QC file. You do not have to write it by hand, because ReMDL can create it.
2. **Pick Generate QC.** Click Generate QC. "New QC" in the "File" menu and on the welcome screen both lead to this task. It reads your shape and writes a matching recipe.
3. **Choose the mesh.** Click the folder button and choose your file, or drop the file on the box. A mesh is the set of triangles that forms a shape. Drop an SMD or DMX file on "Input file", or press its folder button to browse.
4. **Look before you build.** The preview now shows your shape. ReMDL built it in a temporary folder that it deletes afterwards, so nothing was added to your project. If the shape looks wrong here, fix it in your 3D program first.
5. **Where results go.** "Output" is the folder for the results. If you leave it blank, ReMDL uses a folder called remdl-output beside your input file. A separate folder keeps finished files apart from your sources.
6. **The model name.** Type a model name, then press Enter. "Model path in the game" is under "More settings". It is the path the game uses to find the model, for example `props/my_crate.mdl`. If you leave it blank, the name comes from your file.
7. **Other recipe options.** "Collision mesh file" takes a second, simpler SMD that the game uses for collisions. "Mass" is the weight, and it only works together with that file. "Write bone definitions" writes the bones into the recipe as text.
8. **Write the recipe.** Press the run button. Press the button to run the task. It writes 1 small QC file to the output folder and leaves your mesh unchanged. If a file with that name already exists, ReMDL stops instead of replacing it.
9. **Did it work?** The summary bar says whether the task finished or failed. The new file is in the "Last output" list. Click a file in that list to show it in Windows Explorer.
10. **Send it to Compile.** Click Send to Compile. "Generated assets" lists files that another task can use. "Send to Compile" opens your new recipe in the "Compile model" task, so you do not have to look for it.
11. **Ready to compile.** Your recipe is now the input of "Compile model".

## Compile a model

Build a finished model from a recipe.

1. **What compiling does.** Compiling turns your text recipe and its source files into the compact files a game reads. Compile again each time you change a source file.
2. **The input.** "QC / SMD" takes the recipe. It also accepts an SMD or DMX on its own. A recipe is better, because it can also define names, skins, collision and animations.
3. **Choose the game.** These buttons choose which game the result is for. TF|2 and Apex Legends Season 3 store models in different formats, so a file built for one will not load in the other. The last choice builds both.
4. **Choose the files.** Try a button. For Apex you can choose which files to make. RMDL is the model. RRIG is the skeleton, the set of bones that moves it. RSEQ is an animation, a recorded movement. A model that never moves only needs RMDL. Click a name to turn it on or off.
5. **The extra VG file.** An Apex model consists of an RMDL file and a VG file. The VG holds the triangles. Always keep the 2 files together, because without its VG the model shows nothing.
6. **Output folder.** Type a folder name, or leave "Output" blank to use remdl-output beside your recipe. When you compile the same recipe again, its files there are brought up to date. Files of anything else, and files you changed yourself, stay: the result then goes into a new folder with the next free number.
7. **Optional settings.** "CPU cores" is how many cores to use. Leave it empty to use as many as your memory allows. "Working folder" is the folder that relative file paths start from, normally the folder of your input. You rarely need to change either.
8. **See the real command.** Click Show command. Each task in ReMDL runs a command. "Show command" displays it and "Copy command" copies it, which is useful when you ask someone for help. If a required box is still empty, this area tells you what is missing.
9. **Compile.** Press Compile model. Press "Compile model", or Ctrl Enter. If you edited the recipe here, ReMDL saves it first, so the build always uses the text you see.
10. **While it runs.** A "Cancel" button appears at the top right and the summary bar counts the seconds. Press "Cancel" or Escape to stop early. ReMDL removes the unfinished files of a stopped build.
11. **Read the result.** "Compiled" and a file name means success. "failed" means it stopped because of a problem, and the reason follows it. The coloured counts are warnings and errors. Click a count to read its messages.
12. **The result in the log.** The log shows the same result beside its tabs. "Succeeded" means the last run worked. "Failed" means it stopped on an error, and the lines below say why.
13. **The preview shows the build.** After a successful compile, the preview shows the finished model instead of the source, so you see exactly what was built.
14. **Find your files.** "Last output" lists each new file. "Open output folder" opens the folder in Windows Explorer. To use the model in a mod, pack it with RePackage.
15. **If it fails.** Start with the first error, not the last, because later errors are often caused by it. A common one is a file name in the recipe that does not match a real file. The result of your last good compile stays as it is.

## Read and edit a QC

Understand each line of a recipe, then edit and save it.

1. **A recipe in plain text.** Each command starts with a $ word, and the rest of the line is what that command needs. Names go inside quotation marks. Text after // is a note for people, and ReMDL skips it.
2. **The name line.** $modelname sets the path and name of the finished model. The game finds the model by this path, so choose it with care and do not change it later.
3. **The shape line.** $body names a part of the model and points to the SMD that holds its shape. The path is relative to the folder of the QC. If you move the SMD, update this line too.
4. **A prop without moving parts.** $staticprop says that no part of the model bends or moves on its own. Use it for crates, walls and lamps. Leave it out for anything with moving bones.
5. **The collision line.** $collisionmodel points to a very simple SMD. The game uses it to decide what bumps into the model. Checking a few flat sides is much faster than checking every triangle.
6. **Change something.** Add a note on a new line, then click outside the text. Click in the text, add a note on a new line, such as // my first edit, then click outside the text. The file on disk does not change yet.
7. **Unsaved edits.** A star on the tab and the words "Unsaved edits" mean that your change is not in the file yet.
8. **Save.** Click Save. "Save" writes your text over the old file. "Save As..." writes a new file and leaves the old one unchanged, which is safer when you want to experiment.
9. **Discard all edits.** "Reload" reads the file from disk again. If you have unsaved edits, it first asks "Discard QC edits?", because they would be lost.
10. **Confirm the reload.** Click Reload, then Reload from disk. "Reload from disk" discards your unsaved edits and reads the saved file again. Use it when an edit went wrong. To keep your edits, click outside the question instead.
11. **If another program changed it.** ReMDL checks the file before it saves. If another program changed it, you see that the QC changed on disk. Use "Reload" to load that version, or "Save As..." to keep yours.
12. **Several recipes.** A model can use more than 1 recipe file, and each gets its own tab here. A QCI file is a small recipe piece that a QC can include. "Authored QC" marks a recipe that a ReMDL task made since RUT was opened. Every other file shows "Imported QC".
13. **When no recipe is open.** Click Open QC file and choose your file. This task now uses a mesh, which is not a recipe, so the panel is empty. "Open QC file" lets you choose a recipe. ReMDL then switches to "Compile model" and shows the text here.
14. **Close the panel.** Press T, or click Edit QC. Press T, or click "Edit QC" in the settings again, to hide the panel. Your edits are kept. If you close RUT with unsaved edits, it asks you to save them.

## Look at your model

Turn, measure and check a model in the preview.

1. **Turn the model.** Click the Orbit button, then drag in the preview. "Orbit" moves the camera around the model. Hold the mouse button on the preview and drag. Use the wheel to move closer or further away.
2. **Fly through it.** Click the Fly button. "Fly" lets you move around as in a game. Drag to look, use W A S D to move, Q and E to go down and up, and the wheel to change speed. It is useful for large models.
3. **Find the model again.** Click the Frame model button. If you lose sight of the model, press "Frame model" or the Home key. The camera moves so that the whole model fits.
4. **Triangles and size.** This readout shows the number of triangles, called tris, and the number of bones. X, Y and Z give the size of the model in each direction. More triangles can show smoother shapes, but they take the game longer to draw.
5. **The grid.** Click the Grid button. The grid is a floor for reference. If your model floats above it or sinks through it, its origin may be in the wrong place. Click to turn the grid on or off.
6. **The axes.** Click the Axes button. The axes are 3 coloured lines for the X, Y and Z directions. Use them to check that the model faces the right way.
7. **How it is drawn.** Click Wireframe. "Shaded" shows the plain shape. "Wireframe" shows the edges of all triangles, so you can spot holes and crowded areas. "Textured" shows the model with its materials and textures.
8. **When textures stay plain.** "Textured" needs the materials of the model. A material tells the game which textures to use and how to draw them. ReMDL takes them from game packages that are loaded in ReSearch.
9. **Detail levels.** Click LOD 1. LOD means level of detail. A model can hold simpler versions of itself that the game shows from far away to save drawing time. "LOD 0" is the full model. Choose another LOD to see the simpler crate.
10. **LOD in the recipe.** $lod sets the distance, and replacemodel swaps an SMD for a simpler one. The distances must increase from one $lod to the next.
11. **Skins.** Open the list and choose Blue. A skin is an alternative set of materials for the same shape, such as a red and a blue crate. This list switches between them, and "Default skin" is the first set.
12. **Check collision.** "Show collision" loads a PHY or BVH file and draws it over the model. PHY and BVH are 2 ways to store collision. Use it to check that the collision shape fits your model.
13. **The Display menu.** Click Display. "Display" holds the camera and display choices. It also has "Reload preview", which reads the file again after you change it in another program.
14. **Camera choices in the menu.** Click Display, then Fly camera. "Orbit camera" and "Fly camera" do the same as the buttons on the left. A mark shows which one is on, and its key is written beside it. Use the menu if you forget what a button does.

## Bones

See the skeleton inside a model and read the details of a bone.

1. **What bones are.** A bone is an invisible joint inside a model. Each point of the shape follows 1 or more bones, so when a bone turns, its part of the shape turns with it. The whole set of bones is called a skeleton or rig.
2. **Show the bones.** Click the Bones button. This button draws the bones over the model.
3. **Pick a bone.** Click Bone inspect, then click the middle joint. Turn on "Bone inspect", or press B. Then click the middle joint in the preview. A joint is the point where a bone begins.
4. **Read a bone.** This row shows the chosen bone. "Parent" is the bone it is joined to. When the parent moves, this bone moves with it. "Position" and "Rotation" say where the bone is and how it is turned.
5. **The bone number.** "Index" shows the number of the bone and how many bones there are. Counting starts at 0, so the first bone of 3 shows "0 of 3". This helps when you only know a bone by its number.
6. **Choose from the list.** Open the list and choose tip. You can also choose a bone by name. This is easier when many joints are close together, for example in a hand.
7. **Bones from the menu.** Click Model, then Show bones. "Show bones" in the "Model" menu does the same as the Bones button. It only changes the view, not the model you build.
8. **Names and directions.** Click Model, then All bone names. In the "Model" menu, "All bone names" writes each name in the preview and "All bone axes" shows how each bone is turned. Bone names must match between files that belong together, so check them here.

## Animations

Play animations, build them and turn them back into source files.

1. **Movement in a file.** An animation SMD holds a series of poses, called frames. Each frame says where every bone is. Played quickly one after another, the frames look like movement.
2. **The sequence line.** $sequence names an animation and points to its SMD. fps is the number of frames per second. loop makes it start again when it ends.
3. **Choose an animation to watch.** Click Sequence, then idle. "Sequence" lists the animations in the model. Choose idle. "Bind pose" is the resting pose, with no movement.
4. **Play and pause.** Click the Play or Pause button. This button starts and stops the movement.
5. **Step through it.** Drag Frame to another moment. Drag "Frame" to go to any moment. Playback pauses for you. Use this to find the exact frame where something looks wrong.
6. **Speed.** Drag Speed to another value. "Speed" makes playback slower or faster, from 0.1 to 5 times. It does not change the file.
7. **Root motion.** Click Root motion. Some animations move the whole model through the world, such as a step forward. This is "Root motion". Turn it off to keep the model in place.
8. **Try a loose animation.** "Open animation..." in the "Sequence" menu plays an animation from another file on this model. It takes RSEQ, SMD, DMX or QC. The bone names must match those in the model.
9. **Build only the animations.** Click Compile animations (RSEQ + RRIG). "Compile animations (RSEQ + RRIG)" makes Apex animation files from your QC without building the model again. RSEQ is the movement and RRIG is the skeleton it belongs to. This saves time when the shape has not changed.
10. **Fill in and run.** Press the run button. "QC file" is your recipe and "Output" is the folder for the result. Press the button to build. The RRIG and RSEQ files then appear in the output list.
11. **Build only the skeleton.** Click Compile rig (RRIG). "Compile rig (RRIG)" makes only the skeleton file. Use it when several models share a skeleton.
12. **Get an animation back.** Choose an RSEQ file, then its RRIG file. "Extract animation" turns an RSEQ back into source files you can edit. It also needs the matching RRIG in "Rig (RRIG)", because an RSEQ alone does not describe the bones.
13. **Run the extraction.** Press the run button. Press the button to write the source files to the output folder. The RSEQ and RRIG are not changed.

## Add parts to a model

Add extra files to a build without changing the main recipe.

1. **Add without editing.** Under "Source files" you can add more files to a build without changing your main QC. Use it to try an extra part, or to join pieces that other tasks made.
2. **Add a file.** "Add files" takes QC, QCI, SMD, DMX, MDL, RMDL and RRIG files.
3. **Files that do not fit.** Click Dismiss source error. A picture is not a model source, so ReMDL refused it and lists the file types it takes. "Dismiss source error" only clears that message. Your list is unchanged.
4. **The list.** Each added file has a row. "Edit QC" opens a recipe piece in the QC panel. "Remove" takes the file off the list but does not delete it.
5. **Bones must agree.** If 2 files use the same bone name, that bone must have the same parent and position in both. If not, ReMDL stops and names the bone. Fix it in your 3D program.
6. **Collision from another file.** Click Detach collision. If a collision file is joined to the build, its name appears under "Source files". "Detach collision" removes it from the build but does not delete the file.
7. **Results you can reuse.** After other tasks run, "Generated assets" lists their results, each with a button that suits it. "Append fragment" adds a recipe piece, "Append source" adds a mesh, and "Append as collision" uses a shape for collision.
8. **Compile it all together.** Press Compile model. "Compile model" now builds the main QC and every added file as 1 model. "Clear sources" empties the list when you are done.

## Recipe pieces

Let ReMDL write the longer recipe commands for you.

1. **Let ReMDL write the difficult lines.** Some recipe commands are long and easy to mistype. These 5 tasks write them for you. Each makes a QCI file, a small recipe piece you can add to a model with "Append fragment".
2. **Create sequence.** Choose your file. This writes a $sequence for 1 animation file. Choose the SMD that holds the movement. "Name" is what the game calls the animation. If you leave it blank, the file name is used.
3. **Timing and looping.** Type 24 in Frame rate, then press Enter. "Frame rate" is the speed in frames per second. "Loop" repeats the animation endlessly. "Fade in (seconds)" and "Fade out (seconds)" set how long it takes to blend with the animation before and after, so the change is not abrupt.
4. **What triggers it.** "Activity" links the animation to an action the game asks for, such as idle or reload. "Activity weight" sets how often this animation is picked when several share the action. It only works with "Activity".
5. **The advanced boxes.** "Additive (delta)" and "Reference pose to subtract" are for movement added on top of another animation. "First frame" and "Last frame" use only part of the file. "Play backwards" turns it around. The boxes that end in "file" take files with extra data. Leave them blank unless you know you need them.
6. **Create weight list.** Type a name, then press Enter. A weight list says how strongly each bone follows an animation. 1 is fully, 0 is not at all. With it, an arm can wave while the legs keep walking.
7. **Bone and weight pairs.** Type bone names and weights, then press Enter. Type a bone name, then a number, and repeat. For example, base 0 mid 1 tip 1 keeps the base still.
8. **Create bodygroup.** Type a name, then press Enter. A bodygroup is a part of the model with several choices, such as a crate with or without a lid. "Input file" is the first choice.
9. **The other choices.** Type blank, then press Enter. "Alternatives or blank" takes more mesh files. The word blank means that nothing is shown.
10. **Create texture group.** Type a name, then press Enter. This creates skins. It reads a JSON file, a text file with a strict layout. Each row inside families is 1 skin, and every row needs the same number of materials.
11. **Create materials.** Type a name, then press Enter. This also reads a JSON file. It lists the folders and names of the materials the model uses. For Apex it can also hold the GUID, the long number that Apex uses to find a material.
12. **Make a piece.** Press the run button. Press the button to write the QCI file to the output folder. Your source files are not changed.
13. **Put it in your model.** Click Append fragment. Click "Append fragment" to add the piece to "Compile model". To include it permanently, write $include and the file name in your QC instead.

## Collision and ragdolls

Make simple collision shapes and models that fall loosely.

1. **Why a model needs a second shape.** A game checks for collisions many times each second. Doing that with every triangle of a detailed model is slow, so a model also carries a simple shape that is never drawn.
2. **Simplify collision mesh.** Choose your file. This task wraps a simple shape around your model. Choose the detailed mesh in "Render model or mesh". The render mesh is the part you can see.
3. **Choose the shape.** Choose Box in Hull shape. "Box" has 6 sides and is the simplest. The other 2 have up to 18 and up to 26 flat sides, so they fit round shapes better. "Hull padding" makes the shape a little larger than the model.
4. **Make the shape.** Press the run button. Press the button. The result is a new SMD file. In "Generated assets", "Append as collision" sends it to "Compile model".
5. **Do it while compiling.** Choose Box in Player collision (hull). "Compile model" can make the shape itself. "Player collision (hull)" picks the kind of shape and "Hull padding" its extra size. "Collision mesh file" uses your own SMD instead. Choose the hull or the file, not both. This is for a $staticprop with 1 bone and no collision of its own.
6. **BVH for Apex.** A BVH sorts triangles into a tree, so that Apex can find exact hits quickly, such as those of bullets. In "Per-poly collision (BVH)", you choose whether it comes from the visible mesh or from the simple shape. "BVH file" uses one you made before. Fill in only 1 of these 2 boxes.
7. **What a ragdoll is.** A ragdoll is a model whose body falls and bends freely, like a rag doll. Each main bone gets its own simple shape and limits on how far it may bend.
8. **Create ragdoll.** Choose your file, type a name, then press Enter. The input is an SMD with 1 closed shape for each bone. Every point must follow only 1 bone. "Name" is the name of the new recipe piece. "Rig (RRIG)" is only needed if the bones come from another file.
9. **Weight and limits.** Type the rules, then press Enter. "QC joint options" sets the rules. $mass is the total weight. $rootbone is the main bone that carries the others. $jointconstrain limits how far a joint turns, in degrees.
10. **Make it and add it.** Press the run button. Press the button to write the piece, then add it with "Append fragment". A ragdoll needs a model with moving bones, so it does not work with $staticprop.
11. **Look at the result.** Use "Show collision" under the preview to draw a PHY or BVH file over the model. Check that no part sticks out too far.

## Take a model apart

Turn a finished model back into files you can edit.

1. **From model back to sources.** Decompiling turns a finished model back into QC and SMD files. You can open the SMD files in a 3D program, change them and compile again. Only use models you are allowed to change.
2. **Choose the model.** Choose your file. "Input file" takes an MDL from TF|2 or an RMDL from Apex.
3. **Keep the VG close.** An RMDL needs its VG file for the triangles. If the VG is beside it with the same name, ReMDL finds it. If it is elsewhere, choose it in "Vertex file (VG)".
4. **What to leave out.** "Mesh only, no animations" writes just the shapes. The 2 switches that start with "Leave out" skip the collision data. "Physics file (PHY)" picks a separate collision file. "Model path in the game" sets a new name in the recipe. "Write bone definitions" writes the bones as text.
5. **Decompile.** Press the run button. Choose a new folder in "Output", then press the button. The model you opened is only read, never changed.
6. **Edit and compile again.** Click Send to Compile. The new QC is in "Generated assets". Click "Send to Compile" to open it as a recipe. You can then edit it and build your own version.

## Look inside a file

Read the details of a model without changing anything.

1. **Safe to try.** The 3 tasks here only read files. They have no output folder and write nothing. The results appear in the log.
2. **Bone declarations.** Choose your file. This prints a $definebone line for each bone. In a recipe, these lines keep the bones in the same order and place in later builds.
3. **Run it.** Press the run button. Press the button and read the log. You can copy the text with "Copy output" and paste the lines into your QC.
4. **Model metadata.** Choose your file. Metadata is information about a file. This task lists what a compiled MDL or RMDL holds, such as its bones and materials. Use it to check a model you did not make.
5. **Sequence metadata.** Choose an RSEQ file, then its RRIG file. This lists information about the animations in an MDL, RMDL or RSEQ. For an RSEQ, "Rig (RRIG)" takes the matching RRIG so that the bones can be read.

## Advanced collision tools

Export and fine tune collision data.

1. **Who needs this.** Most models never need these commands. They are under "More commands". Use them to read or fine tune the collision data inside a finished model.
2. **Export collision.** Choose your file. This takes the collision shapes out of a model and saves them as files you can edit. "Physics file (PHY)" lets you choose a separate PHY file.
3. **Inspect BVH.** Choose your file. This prints information about the BVH in an Apex model to the log. It writes no files.
4. **Export BVH.** This saves the BVH to files. Turn on "As JSON instead of a mesh" for a text version that you can read, and use again in "BVH file" when you compile.
5. **Create mixed BVH recipe.** Choose your file in Packed positions file. Apex can store collision points exactly, called float, or as smaller rounded values, called packed. This task writes a recipe that uses both. "Float positions" is the mesh that must stay exact and "Packed positions file" is the mesh that may be rounded.
6. **How much rounding.** "Largest position error" is the largest rounding error you accept, in model units. The normal value is 0.01. "Bone" picks the bone that the shapes follow.
7. **Run and use it.** Press the run button. Press the button to write the recipe. Then choose it in "BVH file" under "Compile model".
