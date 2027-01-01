# Diagnostics and program analysis

ReEngineer studies program files and reads captures of a running game. RUT also takes pictures of the running game.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md).

## Jobs on this page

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
- [ReEngineer: read a capture of the game](#reengineer-read-a-capture-of-the-game)
- [Take pictures of the running game](#take-pictures-of-the-running-game)
- [Put pictures on a contact sheet](#put-pictures-on-a-contact-sheet)
- [ReEngineer: repair the SDK for a raised asset limit](#reengineer-repair-the-sdk-for-a-raised-asset-limit)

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

## ReEngineer: read a capture of the game

Turn the measurements of a running game into a report you can open and share.

1. **Get the plugins.** ReSource Graphics Debug measures what the graphics card draws, and ReSource CPU Debug measures what the processor does. ReDeploy installs them, see [build and set up plugins](packages-and-mods.md#redeploy-build-and-set-up-plugins). Each capture is a folder of small text files.
2. **Choose the capture.** Open the "Runtime" menu, click "Read a capture..." and choose the folder of the capture.
3. **Read the report.** The report is saved in the folder of the capture and opens in your web browser. If no report opens, click Log in the header to see why.
4. **Limits of a capture.** Measuring slows the game a little, so the times are not exact. If something is missing from a capture, that does not prove the game did not draw it.

## Take pictures of the running game

Save 1 picture or a quick series from the game, to look at something that moves or that is over too fast to see.

1. **Get the plugin.** The pictures are taken by ReSource Graphics Debug, which comes with RUT. Install "RSGD GPU Debugger" in ReDeploy, then start the game.
2. **Take 1 picture.** Open a terminal and give the folder of your game. The answer names the folder with the pictures.

   ```text
   resource_universal.exe runtime-diagnostics screenshot --game apex --game-root "D:\Games\R5"
   ```

3. **Take a series.** `--count` is how many pictures, and `--interval-ms` is the time between them in milliseconds. 0 saves every frame. `--delay-ms` waits before the first one, so you can get back into the game. This takes 40 pictures in 10 seconds, after 3 seconds, and puts them on 1 page:

   ```text
   resource_universal.exe runtime-diagnostics screenshot --game apex --game-root "D:\Games\R5" --count 40 --interval-ms 250 --delay-ms 3000 --sheet
   ```

4. **Find the pictures.** They are PNG files in a new folder in `platform\ReSourceGraphicsDebug` in the folder of the game. `--output` chooses another folder, which has to be new or empty. `screenshots.json` in it lists the pictures.
5. **If nothing comes.** The game has to run with the plugin loaded. RUT gives up after 20 seconds without a new picture, and `--timeout` changes that.

To see what a command changes in the picture, see [test in a running game](live-test.md#see-what-changed-in-the-picture).

## Put pictures on a contact sheet

A contact sheet shows all pictures of a folder on 1 page, in the order of their names, with the name on each.

1. **Make the sheet.** Give the folder with the pictures. The game does not have to run.

   ```text
   resource_universal.exe runtime-diagnostics contact-sheet "D:\Pictures\Embark" --output "D:\Pictures\embark.png"
   ```

2. **Choose the layout.** `--columns` is how many pictures are in a row, and 0 makes the page about square. `--tile-width` is the width of each picture in pixels, 480 if you leave it out.
3. **Without `--output`.** The page is saved as `contact-sheet.png` in the folder of the pictures.

## ReEngineer: repair the SDK for a raised asset limit

For people who build the SDK themselves.

1. **Export the repair.** Open the "Runtime" menu and click "Export the SDK pak repair...". Choose the source folder of the SDK, then where to save.
2. **Use it.** RUT writes a repaired copy of pakparse.cpp. The SDK itself is not changed, so put the copy in its place before you build.
