# Diagnostics and program analysis

Systems reads captures from a running game. ReEngineer studies program files.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md).

## Jobs on this page

- [Systems: run your first action](#systems-run-your-first-action)
- [Systems: read a capture and make a report](#systems-read-a-capture-and-make-a-report)
- [Systems: check plugins and change capture settings](#systems-check-plugins-and-change-capture-settings)
- [Systems: build and install the plugins](#systems-build-and-install-the-plugins)
- [Systems: find every action](#systems-find-every-action)
- [Systems: advanced options, command and log](#systems-advanced-options-command-and-log)
- [ReEngineer: choose a target and set up](#reengineer-choose-a-target-and-set-up)
- [ReEngineer: quick scan: list the program files in a folder](#reengineer-quick-scan-list-the-program-files-in-a-folder)
- [ReEngineer: run a full analysis and follow it](#reengineer-run-a-full-analysis-and-follow-it)
- [ReEngineer: search the findings](#reengineer-search-the-findings)
- [ReEngineer: read a function](#reengineer-read-a-function)
- [ReEngineer: find who calls a function](#reengineer-find-who-calls-a-function)
- [ReEngineer: inspect 1 file without running it](#reengineer-inspect-1-file-without-running-it)
- [ReEngineer: the runtime debugger](#reengineer-the-runtime-debugger)
- [ReEngineer: read memory](#reengineer-read-memory)
- [ReEngineer: match a capture with the code](#reengineer-match-a-capture-with-the-code)

## Systems: run your first action

What Systems is for, the parts of the page, and a safe first action from start to finish.

1. **What Systems is for.** Systems has tools that work on the game as a whole: plugins that measure a running game, reports on those measurements, and builders for menus, lighting and shaders.
2. **How it works.** Every tool works the same way. Choose a task, fill in a few boxes, press 1 button and read the result.
3. **Tasks.** Tasks are the common jobs. Click a task to open its first action.
4. **Choose a task.** Click "Capture reports". A capture is a folder of measurements from a running game.
5. **Steps.** A task can have several steps. This one first inspects a capture and then makes a report. Under each step you see its state, such as Ready or Fill in the boxes.
6. **Fill in the box.** The boxes in the middle hold what the action needs. This action needs the capture folder.
7. **Run it.** Click "Inspect capture". The large button starts the action. Inspect only reads the folder. You can also press Ctrl Enter.
8. **The result.** This panel shows what the action found or made. Before a run, it says what to expect.
9. **The activity log.** The log shows every line the tool wrote. If something fails, look here for the reason.
10. **The status line.** This line shows the current task and action, and whether something is running.

## Systems: read a capture and make a report

Understand the numbers in a capture and save them as a page you can open and share.

1. **RSGD and RSCPUD.** Captures come from 2 plugins. RSGD measures what the graphics card draws, and RSCPUD measures what the processor does. Each capture is a folder of small text files.
2. **Inspect the capture.** Click "Inspect capture". Inspect counts what is in the folder and changes nothing.
3. **Read the numbers.** The log has the full result. "records" is the number of measurement lines in a file. "invalidRecords" is the number of broken lines.
4. **A broken line.** This happens when a game closes while it is still writing. The other lines are fine.
5. **Go to the report.** Click the report step. The second step of this task makes the report.
6. **The same capture.** After you inspect a capture, Systems fills in the same folder here. A small note says "From Inspect".
7. **Create the report.** Click "Create report".
8. **Open the report.** "Open folder" in the result shows the files. The .html file opens in your web browser.
9. **Limits of a capture.** Measuring slows the game a little, so the times are not exact. If something is missing from a capture, that does not prove the game did not draw it.

## Systems: check plugins and change capture settings

See which plugins a game has, and choose how much a capture records.

1. **Open the task.** Click "Runtime status". This task checks the plugins in a game folder.
2. **Game and folder.** Choose the game, then the folder that contains the game program. RUT often finds it by itself and says "Detected".
3. **Check.** Click "Check status". The check only reads files. It compares the plugins in the game with those RUT has built.
4. **Read the status.** In a real game, a plugin can also differ from the one RUT built. Install it again to update it.
5. **Go to the settings.** Click the settings step. The second step sets how a plugin records.
6. **Choose the plugin.** "graphics" is RSGD and "cpu" is RSCPUD. Each has its own settings.
7. **Write a change.** Type frames=3. Leave "Changes" empty to only read the settings. To change a setting, write its name, an equals sign and a whole number. "frames" is how many frames a graphics capture records.
8. **Save it.** Click "Save settings". With a change filled in, the button says "Save settings".
9. **When it takes effect.** A plugin reads its settings when the game starts. A running game can overwrite your settings with its own when it closes, so change them while the game is closed. In the game, F9 opens the live settings.

## Systems: build and install the plugins

What each step does, what you need, and how RUT protects your game files. Nothing is run here.

1. **Before you start.** Building needs Microsoft's developer tools and the source code of the game's SDK. Installing changes a real game. Do either only when you need it.
2. **Open the task.** Click "Runtime plugins". The task has 3 steps: set up, build and install.
3. **Set up the build tools.** Here you tell RUT where the SDK source, the Microsoft compiler and the Windows SDK are. "Save paths" remembers them, so you only do this once.
4. **The build step.** Click the build step. You can open a step at any time. Its state shows whether something is still missing.
5. **What gets built.** Choose 1 plugin or all of them. RSGD measures graphics, RSCPUD measures the processor, and engine capacity raises engine limits so that larger maps can load.
6. **The install step.** Click the install step. The last step copies a built plugin into a game.
7. **What an install changes.** Read this panel before you install. "Files to install" lists the files, "Install to" shows where they go, and "Automatic backup" explains how your old files are kept.
8. **Install.** Close the game first, check the game folder, then press the button.
9. **Check it afterwards.** After an install, "Runtime status" tells you whether the plugin in the game is the one you built.

## Systems: find every action

The All actions list: menu lighting, bloom, map conversion and more.

1. **Open the list.** Click "All actions". The tasks cover only the common jobs. This list has every action.
2. **Menu Scene Lighting.** This converts the lighting of a menu scene so that characters in the menu are lit correctly. It needs files from a game.
3. **Source Bloom Shader.** Bloom is the soft glow around bright areas. This builds the shader that produces it. It needs shader files from a game.
4. **Source Exposure Shaders.** Exposure sets the overall brightness of the image to suit the scene, much as your eyes adapt to light. This builds the shaders for it.
5. **Map Conversion.** "Convert Installed" converts maps that are already in a game folder. To port a new map, use the RePort module instead.
6. **Check the SDK accessor.** This is for people who build the SDK. It checks 1 source file for a known mistake. If you fill in "Save to", it writes a corrected copy and leaves the original unchanged.

## Systems: advanced options, command and log

Extra options, the exact command behind an action, and how to copy the log.

1. **Open Advanced options.** Click "Advanced options". The page shows only the boxes most people need. The rest are here.
2. **What is inside.** Boxes you leave empty use the default value. "What will change" lists what the action does to your files. "Job output and results" holds the results.
3. **Close it.** Click Done. What you typed is kept when you close the window.
4. **See the command.** Click "Command". Every action runs a command. Click "Command" to see it. It updates when you change a box.
5. **Extra arguments.** Type --help. If you know the command, you can add more arguments here. Try --help. Unknown arguments make the action fail, so normally keep this box empty.
6. **Empty the box.** Extra arguments stay until you remove them.
7. **Copy the command.** You can paste the command into a terminal, or send it to someone who is helping you.
8. **Back to the log.** Click "Activity log". In the log tab, the same link says "Copy log". When you ask for help, send the whole log.

## ReEngineer: choose a target and set up

Choose a program, a folder for the results and the analysis settings.

1. **The target.** The target is the program you want to study. It can be 1 file or a folder of files. On Windows, programs are EXE files, and DLL files hold code that programs load and can share. The analysis only reads the file and does not start the program.
2. **Open the Analyze tool.** Click the Analyze icon. "Analyze" holds the fields for the target and the results. The A key opens it too, while the mouse is over the module and you are not typing in a box.
3. **Fill in the target.** "Binary or folder" takes the path of a file or folder. The icon beside the box opens a file dialog. For a folder, type the path or use "Choose folder..." in the "Target" menu.
4. **Choose a program from the menu.** Click Target to see the item. "Choose binary..." in the "Target" menu opens a file dialog. A binary is a file that contains machine code, such as an EXE or a DLL. The file you pick becomes the target. Clicking the target name in the header opens the same dialog.
5. **Choose folders from the menu.** Click Target to see the items. "Choose folder..." makes a whole folder the target. "Analysis output..." sets the folder for the results. Both open a folder dialog.
6. **Check the Target card.** The card shows the file name and size. A green strip means the file was found. "Target not found" means the path is wrong.
7. **The output folder.** "Analysis output" is the folder where progress and reports are saved. Choose an empty folder of your own, never the game folder.
8. **Open Analysis setup.** Click the middle tab, Analysis setup. The other settings are in the right panel, under "Analysis setup".
9. **The same folder, shown twice.** "Output" in "Analysis setup" is the same setting as "Analysis output" above the results. Changing one changes the other.
10. **Ghidra.** Ghidra is a free program from another developer that turns machine code into readable code. ReEngineer runs it in the background for a full analysis, so it must be installed on your computer.
11. **Where Ghidra is.** "Auto detect" means ReEngineer looks for Ghidra when the analysis starts. Click the label to choose a folder yourself. The label then shows the version that was found, or "Missing".
12. **Automatic or manual resources.** Click Manual. "Auto" lets the tool decide how much of your processor and memory to use, which is the best choice for most people. "Manual" shows the numbers so you can set them yourself.
13. **The 3 numbers.** "Files at the same time" is how many files are studied together. "Threads per file" is how many processor threads each of them uses. "Memory limit (MiB)" is the memory limit, and 1024 MiB is 1 GiB. For a full analysis, 0 means automatic.
14. **Back to automatic.** Click Auto. "Auto" hides the numbers again.
15. **More options.** Click More options. "More options" shows every path in 1 place: the Ghidra folder, the target, the findings database and the report file. "Fewer options" hides them again.
16. **Type the Ghidra folder.** "Ghidra installation" is the same setting as the "Ghidra" label above it. Paste the path of your Ghidra folder here, or leave the box empty to let ReEngineer look for it.
17. **The findings database.** "Findings database" is the file that stores the functions, text and links that were found. SQLite is a common format that keeps a database in 1 file. If the box is empty, ReEngineer looks for the database that your own analyses fill.
18. **Open another database.** Click Findings to see the item. "Findings database..." in the "Findings" menu opens a file dialog for the same setting. Use it to search the results of another analysis. It only selects the file and does not change it.

## ReEngineer: quick scan: list the program files in a folder

List every program file in a folder, without Ghidra.

1. **What a catalog is.** A game folder can hold many program files, which are also called modules. A catalog is a list of all the modules in a folder, with facts about each one.
2. **When to use it.** A catalog is quick and does not need Ghidra. Make one first to find out which file is worth a full analysis.
3. **Choose Quick.** Click Quick. "Quick" only lists modules. The main button changes to "List modules".
4. **Pick a folder, not a file.** A catalog needs a folder as its target.
5. **Use a new output folder.** For a catalog, the output folder must not exist yet and must be outside the target folder. The tool creates it. If the folder already exists, the job stops with an error, so nothing old is replaced. Give each catalog a new name.
6. **Show the number of files.** Click Manual. "Files at the same time" is how many files are read together. On "Auto" the catalog uses every processor thread. On a processor with many threads it can then stop with a message about memory, so here we set a number.
7. **Set the number of files.** Type a number in Files at the same time, for example 4. 4 is plenty for a small folder. The number must not be higher than the number of threads your processor has.
8. **Start the catalog.** Click List modules and wait for the job to end.
9. **The files it made.** "catalog.json" holds all the data. "modules.csv" opens in any spreadsheet program. "overview.html" opens in a web browser and has a filter box.
10. **See the answer.** Click Log in the header. The log shows the answer from the last job.
11. **Read the answer.** If you ran the catalog, "moduleCount" is the number of modules found. "rejected" counts files that are named like a module but are not one. A catalog does not fill the list of functions or the "Modules" panel. Those belong to a full analysis.
12. **The List modules tool.** The "List modules" icon shows a button for the same job. It starts the job whatever "Scan" is set to.
13. **Back to Full.** Click Full. Set the scan back to "Full" when you want a complete analysis.

## ReEngineer: run a full analysis and follow it

What the main job does and how to read its state.

1. **What a full analysis does.** A full analysis uses Ghidra to find the functions in each program file and turn them into readable code. This is called decompiling. A large program can take a long time. The program being studied is never started.
2. **What you get.** Details such as variable names are usually lost when a program is built. The result, called pseudocode, is therefore a close reconstruction and not the original source code.
3. **Quick, Full or Custom.** Click Custom. "Quick" only lists modules. "Full" runs the Ghidra analysis. "Custom" is the full analysis with resource numbers you set yourself, and it opens the setup panel on the right.
4. **Go back to Full.** Click Full. "Full" is the right choice for most work.
5. **Also reset the resources.** Click Auto. "Resources" stays on "Manual" after you leave "Custom". Set it back to "Auto" to let the tool decide again.
6. **The start button.** "Run analysis" starts the job. It is grey until a target and an output folder are set, and while another job runs.
7. **A finished run.** This is what a finished run looks like. "Findings are up to date" means every file was handled. The "Findings" card shows how many functions are known.
8. **A run with gaps.** "Analysis finished with gaps" means that some files failed. You can still use the rest. Run the analysis again to retry the failed files. Results that did not change are reused.
9. **Before the first run.** "Modules" lists the files of a run. "No run in the output folder yet" means that the output folder holds no saved progress, or that no output folder is set.
10. **See which file failed.** Click the Analyze card. The "Analyze" card opens the "Modules" part of the right panel.
11. **Read the list of modules.** A check mark means done, and an error mark means failed. Hover over a name to read its exact state.
12. **A run that was interrupted.** "Last run stopped early" appears when the computer or the tool was closed during a run. Nothing is broken. To continue, start the analysis again with the same target and folder.
13. **Progress while it runs.** During a run, the bar and percentage show how many functions are done. In a wide window, an estimate such as "about 6 min left" can appear after a few seconds.
14. **Stopping a run.** While an analysis runs, a "Cancel" button appears beside the start button. It puts a small file named CANCEL in the output folder, which asks the job to stop. The job stops at its next check, so this can take a moment. Results that were already saved are kept.
15. **Stop from the menu.** Click Target to see the item. "Cancel analysis" in the "Target" menu does the same as the "Cancel" button. It is grey when nothing runs.
16. **The button in the header.** When the status area is shrunk to a strip, the main button moves to the header. It reads "Run analysis", or "Cancel analysis" while an analysis runs.

## ReEngineer: search the findings

Find functions by their code, text or name.

1. **What the findings are.** Findings are everything the analysis stored: functions, their code, the text inside the program, and which function uses which.
2. **Go to the search box.** Press S or click the Search findings icon. The "Search findings" icon puts the cursor in the search box. So does the S key.
3. **Type a word.** Type part of what you are looking for. Searches ignore upper and lower case.
4. **Choose where to look.** Click Pseudocode. "Pseudocode" searches the readable code. "Strings" searches the text stored in the program, such as messages and file names. "Symbols" searches names. A symbol is a name that belongs to a function.
5. **Search.** Click the magnifier, or press Enter in the box. The search only reads the database. The results appear in the list below.
6. **Read the list.** Each line is 1 function. "Name" is its name. "Hits" is how many lines of its code contain your word.
7. **Addresses.** "Address" is the position of the function in the program. It is a hexadecimal number, which is written with the digits 0 to 9 and the letters a to f. Here such numbers start with 0x.
8. **Show more columns.** Right-click a column title to choose which columns are shown. "Module" and "Status" are hidden at first. "Status" tells you whether readable code was recovered. Drag the line between 2 titles to change a column's width.
9. **The Module column.** "Module" is the file the function belongs to. When you study a whole folder, it tells you which program a result comes from. If the database does not hold the name, the column shows the file's fingerprint, a long number.
10. **Search the text instead.** Click Strings. Text is often the quickest way into an unknown program, because messages hint at what the code around them does.
11. **Search for text.** "Name" now shows the text. "Function" names a function that uses it, and "Hits" counts the uses.
12. **Search names only.** Click Symbols. "Symbols" lists only the functions whose name contains your word.
13. **Change mode, then search again.** Changing the mode does not start a new search. After you change the mode or the word, press Enter again.
14. **Only recovered functions.** Open Findings in the header and click Decompiled only. "Decompiled only" hides functions without complete readable code. It also hides text results from "Strings", because text has no code.
15. **Show everything again.** Click the check box Decompiled only. While the filter is on, a check box with the same name appears in the search row. Clear it to see every result.
16. **Tagged only.** A tag is a label on a result. "Tagged only" keeps only the results that have one. It is grey when the current results have no tags, as here.
17. **When the list is empty.** "Type a word and press Enter." means the database is ready but the list is empty. "A filter hides every result." means there are results, but the filters leave none. "Nothing to search yet. Run an analysis first." means there is no database.

## ReEngineer: read a function

Open a function, understand its code, then copy or save it.

1. **The empty code panel.** "No function selected" means that no line in the list is selected, so there is no code to show yet.
2. **Select a function.** Click a line in the list to open its code on the right.
3. **The first line.** The first line gives the name of the function. The round brackets hold the values it receives.
4. **How to read the rest.** The code between the curly brackets runs from top to bottom. "if" makes a choice. "for" and "while" repeat code. "return" ends the function and can give back a value.
5. **The colours.** Purple words belong to the language. Green is text, orange is a number, and grey is a comment for the reader. A name in the accent colour followed by a round bracket is a call: the function runs another function.
6. **Names you will meet.** Ghidra makes up names such as `FUN_140001600` or iVar1 when the real name is unknown. In the list, a name that starts with sub_ is made from the address. Use nearby text and calls to work out what such a function does.
7. **Copy the code.** Click the copy icon. The copy icon puts the whole function on the clipboard, ready to paste into any text editor.
8. **Save the code.** The next icon, "Save pseudocode as...", opens a save dialog and writes the function to a text file that you name. This is useful for keeping notes. You do not need to save anything now.
9. **The other 2 tabs.** Click Runtime. "Runtime" shows the last answer from the runtime debugger.
10. **Back to the code.** Click Pseudocode. "Pseudocode" shows the code of the selected function again.

## ReEngineer: find who calls a function

Follow the links between functions, as a list and as a graph.

1. **What a cross reference is.** A cross reference, or xref, is a place in the program that refers to another place. When function A calls function B, A is the caller. Callers help you see when and why a function is used.
2. **Open Xrefs.** Click Xrefs. The "Xrefs" tab shows the links to the selected function.
3. **Find the callers.** Click Find callers. ReEngineer reads the links from the database and changes nothing.
4. **Read the links.** Each line shows the address the link comes from, the word "to", the address of your function, and the kind of link. A kind with CALL in it means that the function is called there. Selecting another function clears this list.
5. **See it as a graph.** Click Call graph. "Call graph" draws the same links as boxes and lines.
6. **Read the graph.** Your function is the highlighted box on the right. The boxes on the left are the places that refer to it. The number of boxes depends on the height of the panel, so the "Xrefs" list can hold more.
7. **A graph without a function.** "Select a function to see its callers." appears when no line is selected. Go back to "List" and click a function first.
8. **Load the callers first.** Click List to go back. The graph only shows callers that "Find callers" has loaded. If it says "No callers loaded", choose "Find callers" in the "Findings" menu.

## ReEngineer: inspect 1 file without running it

Get the facts and fingerprint of a single file.

1. **What you can inspect.** This tool gives the facts about any single file: a Windows program, a ZIP archive, a Linux program (ELF) or a WebAssembly program (WASM). Inspecting only reads the file. It starts nothing, unpacks nothing to disk and does not need Ghidra.
2. **Open the tool.** Press I or click the Inspect file icon. The icon is named "Inspect file", and its key is I.
3. **The file it reads.** The tool inspects the current target, whose name is in the header. Click the name to choose another file.
4. **Name the report.** "Report file (JSON)" is the file that will be written. JSON is a text format for data. The icon only offers files that already exist, so type the full path for a new file. An existing file with that name is replaced.
5. **Inspect.** Click Inspect file and wait for the job to end. The button is grey while the target or the report path is missing.
6. **Open the answer.** Click Log in the header. The log shows the answer from the last job.
7. **Read the answer.** If you ran the job, you see the format, size and SHA-256 of the file. A SHA-256 is a fingerprint of 64 characters. If 2 files have the same fingerprint, their content is the same. For a ZIP archive, the answer also lists the files inside it.

## ReEngineer: the runtime debugger

What the debugger needs, what it does and how it is locked.

1. **What a debugger does.** The tools so far only read files. A debugger looks at a program while it runs. It can pause the program and show what it is doing at that moment. Only use it on programs you are allowed to study.
2. **Open the debugger.** Click the Runtime card. The fields of the debugger appear above the results, and the right panel shows "Runtime protection". The D key opens the same fields.
3. **Runtime protection.** Click the switch beside Launch or attach. Both switches start off, so nothing can start a program or connect to one by accident. "Launch or attach" allows ReEngineer to start the target or connect to a running program.
4. **The same switch in the menu.** Click Runtime to see the item. "Allow launch or attach" in the "Runtime" menu is the same setting. A check mark beside it means it is on.
5. **Debug registers.** A debug register is a small slot in the processor that can watch 1 memory address. "Debug registers" allows up to 4 of these watches. You only need them for a watch plan, which comes later.
6. **Debug registers in the menu.** Open Runtime and click Allow debug registers. "Allow debug registers" in the "Runtime" menu is the same setting as the second switch. Nothing starts when you turn it on.
7. **What Allowed means.** The "Runtime" card says "Allowed" while at least 1 of the 2 switches is on. This means that the runtime tools are allowed to work, not that a program was started.
8. **Which program.** Every running program has a number called a process ID. Windows Task Manager shows it on the "Details" page. Type it in "Process ID" to connect to that program, or leave the box empty to start the target file instead.
9. **The fingerprint check.** "Expected SHA-256" is the fingerprint of the program file. The debugger refuses any other file, so addresses always belong to the right version. Leave it empty to take it from the target. If you fill it in, it must be exactly 64 characters.
10. **How long.** "Seconds" is the longest time the session can last, from 1 to 600. After that the debugger disconnects. If the box is empty, 30 is used.
11. **Arguments.** "Start options (JSON)" is optional. It is a text file with the options a program receives when it starts, written as a JSON list such as ["-windowed"]. It only matters when the debugger starts the program.
12. **Watch plan.** "Watch plan (JSON)" is optional. It lists 1 to 4 places to watch. If you use a plan, "Debug registers" must be on as well.
13. **What a watch plan contains.** Each entry names the module, its SHA-256 and the address inside the module. That address is called an RVA. It counts from the start of the module, not from the start of memory.
14. **Check the memory setting.** Type a number in Memory limit (MiB), for example 1024. The debugger uses up to 1024 MiB of memory. To change that, set "Resources" to "Manual" in "Analysis setup" and type a number from 128 to 32768 in "Memory limit (MiB)".
15. **Check the output folder.** The debugger also needs an output folder that does not exist yet. Type a new name in "Output". Do not use the folder of an analysis.
16. **Start.** "Start runtime debugger" starts the target file, or connects to the process ID you entered.
17. **Pause and resume.** These buttons work while a session is open. "Pause" halts the program, "Resume" lets it run again, and "Stop" ends the session.
18. **Step and registers.** "Step" runs a single machine instruction, the smallest step of a program. "Registers" reads the registers, the small storage places inside the processor. Both need the program to be paused first.
19. **Open the answer.** Click Runtime. Answers of the debugger appear on the "Runtime" tab of the code panel.
20. **Read the answer.** The first line is the state of the debugger. Below it is the last answer as JSON text. "rip" is the address of the next instruction to run.
21. **Lock it again.** Click the switch beside Launch or attach. Turn off "Launch or attach" when you are finished. The "Runtime" card shows "Protected" when both switches are off and no session is open.

## ReEngineer: read memory

Look at the bytes of a paused program.

1. **What memory is.** While a program runs, it keeps its values in memory, for example a score or a position. Memory is made of bytes. Each byte holds a number from 0 to 255 and has an address. This tool shows the bytes at an address and never changes them.
2. **Open the tool.** Press M or click the Read memory icon. The icon is named "Read memory", and its key is M.
3. **The address.** Type the address in Memory address (hex), for example 0x140001000. The address is a hexadecimal number that starts with 0x. The debugger's answers contain addresses you can use.
4. **How many bytes.** Type a number in Read bytes, for example 16. "Read bytes" is how many bytes to read, from 1 to 65536. If the box is empty, 64 is used.
5. **Read.** "Read memory" works when a debugger session is open and the program is paused. The answer appears under the fields.

## ReEngineer: match a capture with the code

Find out which functions a debugger session passed through.

1. **Open the tool.** Press R or click the Match capture icon. The icon is named "Match capture", and its key is R.
2. **What it uses.** It takes report.json from the output folder and the findings database from "Analysis setup". Both must come from the same program file. The SHA-256 values are compared, so a different version of the program does not match.
3. **Match.** Click Match capture with findings and wait for the job to end. An older file with that name is replaced.
4. **Open the answer.** Click Log in the header. The log shows the answer from the last job.
5. **Read the answer.** If you ran the job, "observations" is how many addresses were checked and "matched" is how many were found in a function. "report" is the path of the file that lists each address with its function.
