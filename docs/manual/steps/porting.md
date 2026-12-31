# Porting assets between games

RePort moves assets from 1 game to another. The Converter handles lists of models.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md).

## Jobs on this page

- [RePort: around the window](#report-around-the-window)
- [RePort: build and tidy a queue](#report-build-and-tidy-a-queue)
- [RePort: fix missing dependencies](#report-fix-missing-dependencies)
- [RePort: choose how things are converted](#report-choose-how-things-are-converted)
- [RePort: port your first asset](#report-port-your-first-asset)
- [RePort: read results and errors](#report-read-results-and-errors)
- [RePort: search game packages and use ReSearch](#report-search-game-packages-and-use-research)
- [RePort: materials lane: convert 1 material](#report-materials-lane-convert-1-material)
- [RePort: materials lane: batches and supported conversions](#report-materials-lane-batches-and-supported-conversions)
- [RePort: shaders lane: make a job list](#report-shaders-lane-make-a-job-list)
- [RePort: shaders lane: preview, convert and results](#report-shaders-lane-preview-convert-and-results)
- [RePort: convert and deliver a whole map](#report-convert-and-deliver-a-whole-map)
- [Converter: around the window](#converter-around-the-window)
- [Converter: prepare a list of models](#converter-prepare-a-list-of-models)
- [Converter: convert 1 model](#converter-convert-1-model)
- [Converter: options and the command line](#converter-options-and-the-command-line)
- [Converter: convert a whole list](#converter-convert-a-whole-list)
- [Converter: logs and failed runs](#converter-logs-and-failed-runs)

## RePort: around the window

The lanes, the queue and the 5 tabs.

1. **What RePort does.** RePort moves assets from Titanfall 2 to Apex Legends Season 3. An asset is 1 piece of a game, such as a 3D model, a picture or a sound effect. The 2 games store assets differently, so a Titanfall 2 file does not work in Season 3 until it is converted. RePort converts it and checks the result.
2. **The 4 lanes.** These 4 buttons are called lanes, and each lane does 1 kind of job. "Packages" ports a mixed list of assets together, and is the best start when you are not sure. "Models" converts 3D models with full control. "Materials" converts surface descriptions. "Shaders" converts the programs that run on the graphics card to draw those surfaces. RePort remembers the lane you used last.
3. **The queue.** The "Queue" on the left is the list of assets you want to port. RePort never changes these files on your disk. Removing a row only takes it off the list and does not delete the file.
4. **Add files.** Drag files or folders onto this area, or click it to pick files.
5. **RePort inspects it.** RePort opens each file to check what it is and whether it can be ported. This check only reads the file. "Ready" on the row means RePort knows how to convert it.
6. **The preview.** The middle shows the asset you selected. The left label shows the format it comes from. The right label shows what it becomes: "Apex Season 3" with "RPAK v8". An RPAK is the package file Apex loads its assets from, and v8 is the version Season 3 uses.
7. **The facts.** The "Asset" tab lists the facts about the selected asset. The line under the name says whether RePort can port it. "Source" and "Target" are the old and new formats, "Conversion" is what RePort will do, and "Size" and "From" describe the file.
8. **What it depends on.** Many assets need others. A model needs materials, and a material needs pictures. "Dependencies" shows these links, so nothing is left behind.
9. **Uses and texture.** The same tab shows the asset's picture under "Texture" and every part it needs under "Uses". A red card is a missing part. Click it to locate the file.
10. **The port plan.** "Port plan" repeats the package name, folder and settings that will be used for this asset. The pencil next to the title opens the settings.
11. **The 5 tabs.** The right side has 5 tabs. "Asset" describes the selected asset. "Port settings" controls how things are converted, and "Output" sets where the result goes. "Sources" lists the game packages RePort may search, and "History" shows what happened in earlier runs.
12. **The log.** Click Log to open it. The log is a written record of what RePort did. When something fails, look here for the reason.
13. **The Port button.** This button starts the port. It stays grey until every row is "Ready" and a package name and output folder are set. Rest the mouse on it to read what is still missing.

## RePort: build and tidy a queue

Add a folder, find rows, and remove what cannot be ported.

1. **Add a whole folder.** Files... in the same menu picks single files. When the queue is empty, the middle of the page has the buttons "Add files", "Add folder" and "Assets saved by ReSearch". They do the same as the "Add" menu. When you add a folder, RePort also looks in every folder inside it.
2. **Ready and needs attention.** Assets under "Ready" can be ported. Those under "Needs attention" have a problem you must fix, or must be removed. RePort cannot port text, so it is listed here.
3. **Show only the problems.** Click the chip that counts what needs attention. This chip counts the rows that need attention. Click it to show only those rows, which helps when a folder holds hundreds of files.
4. **Show everything again.** Click All. "All" shows the whole list again.
5. **Find by name.** Type part of what you are looking for. Type part of a name in "Filter" to show only the matching rows. The others are still in the queue.
6. **Clear the filter.** Delete the text in the field. Empty the field to see every row again. If a file seems to be gone, check the filter first.
7. **Read why a row failed.** Click notes.txt in the list. Select it to see the reason on the "Asset" tab on the right.
8. **Remove it from the queue.** Remove notes.txt from the queue. A single row that is not ready blocks the whole port. Right-click the row and choose "Remove from queue", or select it and press Del. The file stays on your disk.
9. **Select several rows.** Click Select, then All. Hold Ctrl and click to select more than 1 row. In the "Select" menu, "All" selects every row, "None" clears the selection, "Invert" swaps selected and unselected rows, and "Needs attention" selects the rows with a problem.
10. **Check again after a change.** Click Queue, then Check again. If you edit or replace a file, use "Check again" to make RePort read every file again. "Clear" in the same menu empties the queue, and "Bring back removed assets" undoes the last removal.

## RePort: fix missing dependencies

Find the parts an asset needs and add them.

1. **What a dependency is.** A dependency is something an asset needs in order to work. If RePort cannot find a material that a model uses, the model could look wrong or fail to load in the game. RePort leaves that asset out and still ports the others.
2. **Spot the missing part.** The red chip counts the missing parts. In your picture it, each missing part has its own box with a "Locate" button. The full name on the box is the file you need to find.
3. **Graph or strip.** Click Strip. "Graph" draws the links as a picture. "Strip" shows the same parts as a row of cards, which is easier to read when there are many.
4. **Locate files or a folder.** "Locate..." next to a missing file lets you pick that file. "Locate folder" adds a whole folder, which is better when many parts are missing. Whatever you pick joins the queue, and RePort checks again.
5. **The same in the menu.** "Locate missing files..." and "Locate a folder of missing files..." in the "Queue" menu do the same. The L key is a shortcut for the first one.
6. **The missing list.** "Missing in the whole queue" lists the missing parts of every asset in 1 place. Press L in the queue to locate files quickly.
7. **Give up on an asset.** Click Queue, then Remove assets with missing files. If you do not have a missing part, remove the asset that needs it. "Remove assets with missing files" removes every asset with a missing part at once. No file is deleted.
8. **Add the complete folder.** For your own model, drag the whole export folder onto the queue. RePort looks for the parts of a model inside the folder you exported it to. In that folder, the models folder and the materials folder must sit next to each other.
9. **When a part is missing during a port.** A part can also turn out to be missing while a port runs. The Asset tab then shows "The last port missed files" with the places RePort looked in. "Remove assets with missing files" takes those assets out of the queue.
10. **Packages can fill the gaps.** Click the Sources tab. You can also give RePort the game packages your assets came from. During the port, it reads missing materials from them.

## RePort: choose how things are converted

What each port setting does and when to change it.

1. **Open the settings.** Click the Port settings tab. "Port settings" apply to every asset in the queue. The default values suit most ports.
2. **Target.** This is the game version you port to. "Apex Season 3" is currently the only choice.
3. **Materials: Compatible or Strict.** Click Strict. A material tells the game how a surface looks, including its colour, shine and bumps. "Compatible" converts what it recognises and tells you where the result is only a close match. "Strict" refuses anything it cannot keep exactly. RePort checks the queue again after the change.
4. **Back to Compatible.** Click Compatible. Use "Compatible" for your first ports. Use "Strict" when the look must not change at all.
5. **Physics: Leave out or Keep.** Physics is the invisible shape that players and bullets hit. "Leave out" makes a visual-only port, so you can see the model but it has no collision. "Keep" keeps the collision if RePort can prove that it is compatible. If it cannot, the model is refused.
6. **Share files.** Many models share the same pictures. With "Share files" on, shared parts are converted once instead of many times, which saves time and space. Leave it on.
7. **More options.** Click More options to open them. Models keep their camos. "Camo list" is the list of the camouflage patterns. Leave it empty to let RePort find it in your source packages. In the game the camos need the RePaintCompanion plugin, which comes with RUT. "Detailed log" writes more detail to the log, which is useful when you ask someone for help.
8. **Settings are remembered.** The settings decide what can be ported, so RePort checks the queue again after each change. Only "Detailed log" does not need a new check.

## RePort: port your first asset

1. **Start clean.** Click Queue, then Clear.
2. **Check the plan.** "Conversion plan" says in 1 line what will happen to each asset.
3. **Open Output.** Click the Output tab. "Output" on this tab sets the name and location of the result.
4. **Name the package.** "Package" is the name of your port. Use small letters, digits and underscores, without spaces.
5. **Choose a folder.** "Folder" is where the finished files are written. Use an empty folder of your own, never the game folder.
6. **Pack RPAK.** Make sure Pack RPAK is off. The game loads RPAK files, not loose pictures. With "Pack RPAK" on, RePort also builds the RPAK with a tool called RePackage. With it off, you get loose converted files, which you can pack later in the RePackage module. RUT brings its own RePackage; if it was not found, "Open Settings" shows where to set its path.
7. **Read the button.** The button now says "Port 1 asset". It is no longer grey, because the row is ready and the package has a name.
8. **Press Port.** Press Port 1 asset. The port writes new files to the output folder and never changes your picture.
9. **Look at the result.** Click the History tab. The row now says "Converted". The "History" tab shows the run, and "Open the ported files" opens its folder. If the run failed, open the log and read the last lines.

## RePort: read results and errors

Use History and the log to find out what went wrong.

1. **History.** Every port is listed here, with the newest at the top. The line above the list tells you what RePort is doing now, or what to do next.
2. **Open the log.** Click Show log. The log opens in the middle, below the preview.
3. **The same buttons here.** "Save log..." and "Clear log" on this tab do the same as the buttons on the log itself, which the next steps cover.
4. **Find the cause.** Read the log from the bottom up. The last error line is usually the real cause. The lines above it show which asset RePort was working on.
5. **Ask for more detail.** Turn on Detailed log. With "Detailed log" on, the next run writes more detail to the log.
6. **Save or clear.** "Save..." writes the log to a text file that you can send to someone. "Clear" empties the log on screen. Neither changes your converted files.
7. **Close the log.** Click Dependencies. "Dependencies" and "Conversion plan" take the place of the log.

## RePort: search game packages and use ReSearch

Let RePort find missing parts in game packages.

1. **Open Sources.** Click the Sources tab. A game keeps its assets inside large package files. TF|2 uses RPAK and VPK files. VPK is an older kind of package that holds many small files. RePort can search packages for the parts your assets need.
2. **Source packages.** Add the TF|2 packages your assets came from. Click the plus and pick RPAK or VPK files. RePort only reads them.
3. **Target packages.** Add Apex Season 3 RPAK files here. RePort searches them for Season 3 shaders and materials that match yours, which is what makes "Compatible" materials work well.
4. **Add a package.** Click the plus next to "Source packages" to add a package. A VPK has 1 index file that ends in `_dir.vpk` and 1 or more data files. Pick the `_dir` file.
5. **Remove a package.** This only removes the entry from the list. The package file stays on your disk.
6. **Use assets saved by ReSearch.** "RESEARCH" refers to ReSearch, the RUT module that looks inside game packages. An asset you send from ReSearch to RePort arrives in this queue by itself. "Add assets saved by ReSearch..." opens a file that ReSearch saved earlier.
7. **The same in the menu.** The same command is in the "Add" menu, where it is called "Assets saved by ReSearch...".

## RePort: materials lane: convert 1 material

Inspect, name and convert a TF|2 material.

1. **Open the Materials lane.** Click Materials. A material describes a surface: which pictures it uses and how it reflects light. This lane converts TF|2 materials to Season 3 materials.
2. **Add a material.** This list holds the TF|2 materials to convert. A material can be a VMT file, which is a short text file, or a JSON file exported by ReSearch.
3. **Dropping a picture.** A picture you drop here does not become a new row. It becomes the "albedo" replacement. Albedo is the base colour of a surface, without light or shadow.
4. **Look before you convert.** Click Inspect source and wait for the result. "Inspect source" reads the material and shows which conversion would be used and which pictures it needs. It does not convert anything.
5. **What the check found.** "Source" is your file and "Becomes" is the conversion RUT will use. "Material" is its name in TF|2 and "Textures" counts the pictures it uses. "Inspect source again" runs the check again.
6. **The right-click menu.** Right-click a row for more commands. "Inspect source" checks that material, "Add to batch" copies it into the batch, "Open folder" shows the file in Windows and "Remove" takes it off the list. The file stays on your disk.
7. **What goes in and out.** "TF|2 to Apex Season 3" states what this lane does: it turns TF|2 materials into Season 3 materials. It is only a label.
8. **Name the result.** "Material" is the name of the new material, and "Package" is the name of the package. Start with a letter and use small letters, digits and underscores. If you leave them empty, RUT names them after the file.
9. **Choose an output folder.** "Output location" is the new folder the result is written to. If it is empty, RUT makes one in projects/materials.
10. **Optional choices.** "Material policy" works as it does in the Packages lane: strict keeps the look exactly or refuses, and compatible accepts a close match. "Target format" forces a specific Season 3 material type. Leave both alone to let RePort choose.
11. **Pack the result.** "Pack into an RPAK after converting" also builds the package that the game loads. It is the same switch as "Pack into an RPAK" in the "Tools" menu and uses RePackage, which RUT brings. If RUT cannot find it, a field to choose it appears here.
12. **Convert.** Press "Convert this material". The result appears in the preview as "Converted result".
13. **Look at the result.** Click Cube. Switch between "Sphere" and "Cube" to judge the surface. The "Converted textures" and "Source textures" are below. "Open in ReDesign" in the "Tools" menu lets you edit the result further.
14. **Reports of a run.** Under "Reports", "Open the converted files" opens the folder of the last result, and "List of what was made" opens the file that lists what was made. Both stay grey until a conversion succeeds. If one fails, a red chip "Last job failed" appears at the top. Click it to come to this tab and read the reason.
15. **Clean up the list.** "Clear finished" removes every row that was converted or that failed. The converted files stay where they are.

## RePort: materials lane: batches and supported conversions

See what can be converted and prepare many materials at once.

1. **What can be converted?.** Open Tools, click Supported conversions and wait for the list. RUT can list every material type it knows and what each one becomes in Season 3. You do not need a file for this. "Show supported conversions" on that tab does the same.
2. **Read the table.** Each row is 1 supported conversion. If your material's type is not listed, it cannot be converted here.
3. **What a batch is.** Click the Batch tab. A batch is a list of materials that are converted together with the same settings.
4. **Add your materials.** "Add all from the list" copies every material from the list on the left into the batch. "Add all to batch" under that list does the same. "Add file" adds 1 material from your disk.
5. **Edit the table.** Each row has an output name and a material name. The output name names the folder of the result, so it must be different in each row. Click a cell to change it.
6. **Policy and package.** You can set a package name and a policy for the whole batch. "Default" means that the converter uses its own default value.
7. **Run the batch.** Press Run batch yourself and wait for the result. "Run batch" converts all rows.
8. **Last results.** "Last results" on the Batch tab counts what was converted and what was not, and gives the reason for each row that failed. Fix the cause and press "Resume batch". It keeps the finished materials and tries only the others again.
9. **Save, new and reports.** Click the Reports page. On the "Batch" tab, "Save" writes the batch list to a file and "New" starts an empty one. Under "Reports", you can open the output folder, the report and the log.
10. **Open the batch files.** "Open the batch folder" opens the batch's folder in Windows, and "Batch report" opens the file with the result of every row. Both stay grey until a batch has run.

## RePort: shaders lane: make a job list

Load, edit, add and remove shader jobs.

1. **Open the Shaders lane.** Click Shaders. A shader is a program that runs on the graphics card. There are pixel, vertex, compute and other kinds. TF|2 shaders do not run in Season 3, so this lane converts them. You usually need it only when a material uses a shader that Apex does not have.
2. **Jobs and batches.** Each shader you convert is a "job", and all jobs together are a "batch". The list on the left shows 1 row for each job.
3. **Show and hide parts.** "Jobs list" in the "View" menu shows or hides the list on the left. "Properties" does the same for the right side, and "Cube preview" changes the shape in the middle.
4. **The File menu.** "Open batch..." and "Save batch as..." open and save your own job lists. It replaces the current jobs, so save yours first.
5. **Pick a job.** Click the first row. Click a row to select that job and open its details on the right.
6. **Source and recipe.** "Source" is the TF|2 file to convert: a shader set (.msw) or a material that uses one. "Recipe" is the conversion method. "Automatic" lets RUT choose and is right for most jobs.
7. **Advanced.** Click Advanced to open it. "Job name" is a short name. Start with a small letter, then add up to 11 small letters, digits or underscores. The 2 slot numbers pick 1 shader when a set has several. Leave them at 0 if you are not sure.
8. **Rename the job.** Type a short name in Job name. A message appears if the name is not allowed or is already in use.
9. **Pick 1 shader of a set.** A shader set can hold several shaders. "Pixel shader slot" chooses the one that colours the surface, and "Vertex shader slot" chooses the one that positions its corner points. 0 is the first.
10. **The 2 files of a job.** "Shader set path" is the shader set (.msw), and "Material path" is a material that uses it. A conversion needs both files, because the material says how the shader is used. "Extra settings" are only for exact extra settings that someone gave you.
11. **Add your own job.** Drop files on this area, or click it to pick them. While no job is selected, the right side also has "Add job from file" and "New empty job". An empty job has no source yet. In the "Batch" menu, the same commands are called "New job" and "Add from file...".
12. **Remove a job.** Right-click the new row and choose Remove job. Removing a job takes it out of the list. It does not delete any files.
13. **Save the list.** "Save batch" writes the job list to a file, so you can open it again later. Your changes are lost unless you save.
14. **The Batch menu.** This menu holds every job command: "New job", "Add from file...", "Convert this job", "Inspect source contract" and "Remove job". "Run all" converts every job, and "Run settings" opens the settings for the whole run.
15. **Search for a command.** If you do not know where a command is, "Search commands and settings" in the "Help" menu finds it by name. You can also press F3 or Ctrl F.

## RePort: shaders lane: preview, convert and results

Compare, convert and read what happened.

1. **Compare before and after.** Click Side by side. These 3 buttons choose what the preview shows: the TF|2 look, both looks side by side, or the Season 3 result.
2. **Light and shape.** Click Cube to change the shape. The buttons at the top right of the preview change the shape and the light. Press O to turn the shape, L to move the light and Home to reset the view.
3. **Inspect first.** "Inspect" reads the source shader and tells you whether RUT has a conversion for it. It writes nothing to your project. The menu calls it "Inspect source contract". A contract is the list of textures and values a shader expects. The answer appears in the log.
4. **Pack and Verify.** "Pack into RPAKs" builds RPAK files that the game can load. "Verify" opens the packed result again to check it. Both need the RePackage tool. The Batch page shows whether RUT found it.
5. **Convert this job.** "Convert this job" runs only the selected job. "Run all" at the top right, or Ctrl and Enter, runs the whole batch. Do not press them now.
6. **Run settings.** Click the Batch tab. These settings apply to the whole batch. "Run settings" in the "Batch" menu opens the same tab.
7. **Check the packed result.** "Verify with ReSource ReSearch" opens the packed RPAKs again and checks that every asset can be read. It only works while "Pack into RPAKs" is on. "RePackage path" is the location of the packing tool.
8. **Name the run.** Under "Batch run", "Run name" is a short name for this run. Start with a small letter and use at most 12 small letters, digits or underscores.
9. **Where the run goes.** "Folder for the run (new)" must be a folder that does not exist yet, so an old run is never overwritten. If you leave it empty, RUT makes a folder for you.
10. **Which list is this?** "Job list" shows the file name of the job list, or "Unsaved batch". "Save batch as" writes the list to a new file, and "Open batch" loads another list.
11. **When a job fails.** The row turns red and shows what went wrong. The "Job" tab then has a button that fixes the most common causes, such as a missing source file. Click the red chip at the top to jump to the first job with a problem.
12. **Results.** After a run, "Result" shows the new shaders and packages. "Open work folder" shows the files in Windows.
13. **The log.** Click the Log tab. The "Log" tab under the preview holds the full record. "Open output folder" and "Open report" show the files of the last run. In the "File" menu, the report command is called "Open batch report". The copy button copies the log.
14. **Convert one shader.** Click File, then Convert one shader. You do not need a batch for a single shader. Choose "Convert one shader" in the "File" menu.
15. **Fields for a single shader.** Fill in the shader file and an output folder. "Inspect source contract" only reads the shader. "Convert shader" writes the new files.
16. **Edit the parameters.** Parameters are the values a material gives to its shader, such as colours and strengths. "Edit parameters" under the preview opens the Parameters tab of ReShader, where you can change them. The same button on the Job tab does the same for the selected job.

## RePort: convert and deliver a whole map

From a map of the installed TF|2 to a mod for Season 3. The blocks are at the top of the Output tab. "Add" in the header opens them too.

1. **Convert the map.** "Convert an installed TF|2 map" takes a multiplayer map out of the installed TF|2 and converts it. Choose the map. RUT finds the game itself. "Save in" already has a folder, and a conversion that stopped goes on where it was. With "Only prepare" on, RUT only takes the map out and writes its settings.
2. **What the delivery is for.** "TF|2 to S3 map delivery" is for a complete map that you have already converted with RUT. It builds a mod folder that the game can load. For single assets, use the "Port" button instead.
3. **The inputs.** "Map profile" describes the map to deliver. "Audio folder" is the folder of the game's sound files. "Save in" is the folder in which the new mod is made, and "New folder" is the name of the new mod.
4. **Sound only.** Turn on "Only prepare the audio" to prepare only the sound. The button then says "Prepare audio".
5. **Update an installed mod.** With "Update an installed mod" on, RUT replaces a mod that is already installed. It makes no backup, so copy the mod first if you want to keep it. Close the game before you do this.
6. **Build the mod.** "Build the Season 3 mod" writes the new mod. "Build and replace the installed mod" also puts it in place of the old one. Press these only when you are ready.
7. **The light of a menu map.** "TF|2 menu light for a Season 3 map" gives the light of the TF|2 menu to a Season 3 menu map. Export both maps with ReSearch first, then choose their folders. RUT finds the other files beside the Season 3 map.

## Converter: around the window

The "Models" lane of RePort, with every option for 3D models.

1. **What the Converter does.** This page converts 3D models. It takes a model from Titanfall 2, another Source game or a later Apex season, and makes a version that Apex Legends Season 3 can use. It is the "Models" lane of RePort. Use it when you want full control over 1 model or a list of models.
2. **The model list.** "Models" holds the models you want to convert. Adding a file here does not start a conversion or change the file.
3. **The preview area.** The middle shows the model you selected. Before you add one, it says "Drop models here to convert them". You can drop files or folders right here.
4. **Add models.** Drop files or folders onto the middle. MDL is the model format of the Source engine, which Titanfall 2 is built on.
5. **The Add menu.** "Files..." lets you pick 1 or more files. "Folder..." adds a whole folder. They do the same as the plus and the folder button of the list.
6. **From and to.** The left label is the format you start with. The right label is what you will get: "Apex Season 3", "Model". The model gets the RMDL format of Apex.
7. **What will change.** "What will change" sums up your choices. It lists what is still missing and every option you changed. "Default conversion" means that you have changed nothing.
8. **The settings on the right.** Click the Options tab. "Essentials" holds the few settings you always need. "Options" holds the rest, sorted by topic. "Command line" shows the exact command RUT will run.
9. **2 buttons that convert.** "Convert this model" at the top converts the model you selected. The button under the list, for example "Convert the list, 1 model", converts everything in the list.
10. **The status row.** The bottom row shows whether RUT is working, how many jobs are waiting and how many are finished. "Last job failed" appears when the last one did not work.

## Converter: prepare a list of models

Add a folder, find and remove files, and choose where results go.

1. **Add files or a folder.** The plus adds files. The folder button next to it adds a folder and all the folders inside it.
2. **A folder takes every file.** Adding a folder adds every file in it, including files that are not models. Check the list and remove what does not belong.
3. **Select a model.** Click a model. The model you select appears in the middle and is filled in as the "Source" on the right.
4. **Find a model by name.** Type part of what you are looking for. Type part of a name in "Filter" to find a model in a long list.
5. **Clear the filter.** Delete the text in the field. Empty the field to see the whole list again.
6. **Remove the wrong file.** Right-click a file and choose Remove. Right-click a row and choose "Remove", or select it and press Del. The file stays on your disk.
7. **Batch actions.** Click the button with the dots. This button opens more commands for the whole list.
8. **Where the results go.** "Save all to" is where the results of a whole list are written. If it is empty, they go to projects/converted inside RUT. Each model gets its own folder there, so results never mix. "At a time" is how many models convert at the same time, and "auto" is a good choice.
9. **The other commands.** "Clear list" empties the whole list. "Convert all" does the same as the button under the list, and "Stop" stops a running list. None of them deletes your source files.
10. **Save the list.** "Save list..." saves the list, so you can continue later. Drop the saved file here to get the list back. It remembers where the models are but does not contain the models themselves.

## Converter: convert 1 model

Choose the versions and the output folder, convert, and read the result.

1. **Pick the model.** For your own work, select your own MDL or RMDL here.
2. **Source version.** "Source version" tells RUT what kind of model it is. "source" is for TF|2 and other Source games. The "apex" choices are for models from later Apex seasons. RUT does not guess this, so choose the one that fits your file.
3. **Target version.** "3" makes the result for Apex Season 3. The other choice is only for animations and rigs. A rig is the skeleton that moves a model.
4. **Source animation season.** You only need this for a loose animation file (.rseq) that does not come with a model. Leave it empty for models.
5. **The output folder.** If you choose a folder that exists, RUT makes a new folder inside it, named after your model. If you leave the field empty, RUT picks a folder for you.
6. **Pick the folder in a window.** "Choose output folder..." in the "Tools" menu opens a window where you can pick the folder with the mouse. Your choice is filled in under "Output". Nothing is written yet.
7. **Check before you start.** Look at "What will change". If a line says "Not set", fill in that field first. "Convert" stays grey until you do.
8. **Press Convert.** Press Convert this model yourself, or press Ctrl and Enter. This takes a few seconds. Your original file is never changed.
9. **Did it work?** Click the log chip if the log is not open yet. The chip at the top shows the result. "Last run ok" means the files were made. "Last run failed" means that RUT stopped, and the log holds the reason. Click the chip to open the log.
10. **The files you got.** "Job output" shows what the run reported and the files it made. The .rmdl is the model, the .rrig is its skeleton, an .rseq is an animation and the .vg holds the mesh, which is the visible shape.
11. **What comes next.** The game cannot load loose files. RePackage packs them into an RPAK, the package format of Apex. Open RePackage from the module list when you are ready.

## Converter: options and the command line

Change an option, see the effect and undo it.

1. **Open Options.** Click the Options tab. Each heading on this tab holds the options for 1 topic. Click a heading to open it. You rarely need these options.
2. **Collision.** Click Physics & collision to open it. Collision is the invisible shape that players and objects bump into. "Preserve compatible physics" keeps it when RUT can prove that it works in Season 3. "Omit physics" leaves it out, so you can walk through the model.
3. **Change an option.** Click On next to Omit physics. Turn on "Omit physics" and watch the middle of the page.
4. **See the change.** The option now appears in "What will change", and the "Options" tab shows how many options you changed. This makes it easy to find a setting you forgot.
5. **Undo it.** Click Off next to Omit physics. Set the option back, and its line disappears from the middle.
6. **Inspect without converting.** "Inspect" only reads a model and tells you what it contains, such as its materials. It is a good first step with an unknown model.
7. **The command line.** Click the Command line tab. This tab shows the text command RUT will run. You can also open it with "Show command line" in the "Tools" menu.
8. **Copy the command.** The button next to "Command line" copies the text. Use it in a script, or send it to someone who is helping you.
9. **Extra flags.** This field adds your own text to the command. Leave it empty unless someone gave you an exact option to type in.
10. **Back to the start.** Click the Essentials tab.

## Converter: convert a whole list

Run a list, watch it, fix what failed and load a saved list.

1. **1 set of options for all.** When you convert a list, every model uses the options you set on the right. Put models that need different options in separate lists.
2. **Turn off look-only options.** Options that only plan, check or inspect do not work with a list. If 1 of them is on, RUT stops and tells you.
3. **Set the output folder.** "Save all to" is where the results of a list go. For your own list, choose a folder of your own.
4. **Convert the list.** Press the Convert button and wait until both rows say converted. "Convert all 2 models" starts every model that is not converted yet. Each row shows "queued", then "converting" and finally "converted".
5. **Stop a run.** During a run, the button changes to "Stop", which stops it. Models that are already finished stay finished. The others are marked "cancelled", and you can run them again.
6. **Convert a finished model again.** Right-click a model and choose Convert again next time. If you change a setting, "Convert again next time" moves a finished model back to "Ready", so it is converted again in the next run.
7. **Add a file that fails.** The next steps show a failure. `broken_model.mdl` is not a real model.
8. **Convert it.** Press the Convert button and wait until the row says failed. The run starts as usual, but this row ends as "failed". Other models in the same list still finish.
9. **Fix what failed.** Failed models move to "Needs attention". Read the log, fix the cause and start again. Only the models that are not finished run again.
10. **Load a saved list.** Drop a saved list file onto "Drop RMDL, MDL or folders" to add the models it names again.

## Converter: logs and failed runs

Find the reason when a conversion does not work.

1. **Open the log.** Click the log chip. The log is the written record of a run.
2. **Read it.** "Job output" shows what the runs reported. Start at the bottom, because the last error is usually the real cause.
3. **Common causes.** There are 3 common causes: the "Source version" does not fit the file, a file that belongs to the model is missing, or the model has collision that cannot be kept. For the last one, turn on "Omit physics".
4. **Stop a job.** The square button in this row stops the running job and clears the waiting jobs. "Cancel job" in the "Tools" menu does the same.
5. **Save or clear the log.** "Save log..." in the "Tools" menu writes the log to a file that you can send to someone. "Clear log" empties it on screen. "Job output" shows or hides it.
