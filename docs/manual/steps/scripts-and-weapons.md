# Scripts and weapons

ReWire edits and checks scripts. ReArmory edits weapon files.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md).

## Jobs on this page

- [ReWire: open, edit and save scripts](#rewire-open-edit-and-save-scripts)
- [ReWire: find and replace in 1 script](#rewire-find-and-replace-in-1-script)
- [ReWire: search a whole folder](#rewire-search-a-whole-folder)
- [ReWire: check scripts with Compile](#rewire-check-scripts-with-compile)
- [ReWire: unsaved work and changed files](#rewire-unsaved-work-and-changed-files)
- [ReArmory: around the window](#rearmory-around-the-window)
- [ReArmory: weapons and workspaces](#rearmory-weapons-and-workspaces)
- [ReArmory: weapon values](#rearmory-weapon-values)
- [ReArmory: mods and attachments](#rearmory-mods-and-attachments)
- [ReArmory: every key and the file](#rearmory-every-key-and-the-file)
- [ReArmory: the model view](#rearmory-the-model-view)
- [ReArmory: models and sounds](#rearmory-models-and-sounds)
- [ReArmory: check, export and install](#rearmory-check-export-and-install)

## ReWire: open, edit and save scripts

Open a folder, change a script and save it.

1. **What ReWire is.** ReWire edits game scripts. A script is a plain text file with instructions the game follows, such as what happens when a player scores. By changing scripts, a mod can change the rules of the game. A mod is a folder of changed or added files.
2. **The script language.** The scripts are written in a language called Squirrel. Script files end in .nut or .gnut. Files ending in .rson are also text: they are lists the game reads, for example of the scripts to load. ReWire opens all 3.
3. **Open a script folder.** ReWire works on 1 folder at a time, usually the folder of your mod. Open folder lets you choose it, and ReWire remembers it for next time.
4. **The open folder.** The name of the open folder is shown here. Rest the mouse on it to see its full location on your computer.
5. **The file list.** This list shows every script in the open folder and its subfolders. Folders whose names start with a dot are left out. Click a folder to open or close it.
6. **Open a script.** Click a file name to open the script.
7. **The editor.** This is the script. Colours tell comments, language words, numbers and quoted text apart, which makes mistakes easier to spot. They are only a reading aid and are not saved in the file.
8. **Line numbers.** Every line has a number on its left. Error messages name a line, so the numbers help you find the right place. Lines that start with 2 slashes are comments, which are notes for people that the game skips.
9. **Read a function.** A function is a named group of instructions. The lines between its curly braces run when a script calls it by name. The word global makes a function usable from other scripts.
10. **Change something.** Click in the code and type, as in any text editor. Nothing is written to the file yet.
11. **Editing keys.** Drag the mouse to select text. Ctrl+C copies, Ctrl+X cuts, Ctrl+V pastes and Ctrl+A selects everything. Ctrl+Z undoes what you typed and Ctrl+Y redoes it. The Tab key inserts a tab, which scripts use to line up code.
12. **Spot unsaved files.** A star after a name in the file list means that the file has unsaved changes. Its tab above the editor is marked too.
13. **Save the script.** Click Save. Save writes the script you are viewing to its file and replaces the old text. Ctrl+S does the same.
14. **Open a second script.** You can have many scripts open at once. Each one gets its own tab above the editor.
15. **Switch between tabs.** Click a tab to go to that script. Drag tabs to change their order. Rest the mouse on a tab to see where the file is.
16. **The tab menu.** Right-click any tab. Right-click a tab for more choices: Close this tab, Close other tabs, Close all tabs to left and Close all tabs to right. Ctrl+W closes the tab you are viewing. If a file has unsaved changes, ReWire asks before closing it.
17. **Save every script.** Click Save all. Save all writes every open script that has unsaved changes and belongs to the open folder. Use it after changing several files. Ctrl+Shift+S does the same.
18. **Find a file by name.** A real mod can have hundreds of scripts. Type part of a name in Filter files to show only the files that match. Empty the box to see everything again.
19. **Show other files.** Tick All files. The list normally shows only script files. Tick All files to see everything in the folder. Files that are not text cannot be opened here.
20. **Refresh the list.** Click Refresh. If you add or remove files outside RUT, for example in Windows Explorer, click Refresh to read the folder again. This does not change your files or your open tabs.
21. **Resize the areas.** Drag the thin bar between the file list and the editor to change their widths. The bar under the editor changes the height of the Problems area.

## ReWire: find and replace in 1 script

Find a word, step through the matches and fix a typing mistake.

1. **What you will do.** The game treats these as 2 different names, so the script would not work. You will find the mistake and fix it.
2. **Open the find bar.** Click in the code, then press Ctrl+F. The find bar searches the script you are viewing. Press Ctrl+F to open it. If you selected a word first, that word is filled in for you.
3. **Type what to find.** A variable is a named value in a script. Type its name, and matches are highlighted in the code as you type.
4. **Go to the next match.** Next selects the following match and scrolls the code to it. After the last match, it starts again at the first. F3, or Enter in the Find box, does the same.
5. **Previous match.** Click Previous. Previous goes the other way. Shift+F3, or Shift+Enter in the Find box, does the same. The counter beside it shows which match you are on and how many there are.
6. **Match case.** Click Aa. Normally, capital and small letters count as the same, so score also finds Score. Turn on Aa when the difference matters. In Squirrel it does: score and Score are 2 different names.
7. **Whole word.** Click Word. Word finds the text only when it stands alone. Use it for short names that also appear inside longer ones.
8. **Find near matches.** Click Similar, right of Exact. Exact finds only the text you typed. Similar also finds text that is nearly the same, which is a good way to catch typing mistakes. A number box appears beside it.
9. **Set the allowed difference.** Set the number to 2. The number is how many characters may be added, removed or changed. 2 swapped letters count as 2, so set it to 2.
10. **Back to exact.** Click Exact. Similar is useful for searching but risky for replacing, because it would also change names that are only similar. Switch back to Exact before you replace anything.
11. **Open replace.** Click in the code, then press Ctrl+H. Replace swaps the text it finds for other text. Ctrl+H opens the find bar with a second row for this.
12. **Type the wrong name.** Put the misspelled name in the Find box, so that only the mistake is found.
13. **Type the right name.** Replace with holds the new text. Leave it empty to delete what was found.
14. **Replace 1 match.** Click Replace until 1 match has changed. Replace changes the selected match and moves to the next one, so you can check each. If no match is selected yet, the first click only selects one. Only the text in the editor changes, not the file.
15. **Replace the rest.** Click Replace all. Replace all changes every match in this script at once. Again, only the text in the editor changes until you save.
16. **Save the fix.** Click Save. The mistake is fixed in the editor.
17. **Close the find bar.** Click the last button in the find bar, Close. Close, at the end of the find bar, hides the bar and removes the highlights.

## ReWire: search a whole folder

Find text in every script, rename it everywhere and undo the change.

1. **Why search a folder.** Scripts use each other, so 1 name can appear in many files. The Search page looks through the whole folder at once. Use it to learn where a name is used, or to rename it everywhere.
2. **Open the Search page.** Click Search. The left side has 2 pages, Files and Search. Ctrl+Shift+F also opens Search.
3. **Type what to find.** Type a name in Find in folder. The search starts by itself a moment after you stop typing. It includes unsaved text in open scripts.
4. **The search options.** These work as in the find bar. Aa tells capital and small letters apart. Word finds only whole words. Exact finds the same text, and Similar also finds text with small differences.
5. **Read the results.** Under each file name are the lines that match, with their line numbers. The text above the list counts the matches and files. If All files is ticked on the Files page, those files are searched as well.
6. **Go to a match.** Click a line under a file name. Click a line in the results. The script opens with the match selected, ready to read or change.
7. **Type a new name.** Type the new name. Type the new name in Replace with. Nothing changes yet.
8. **Replace in every file.** Click Replace all. Read this before you click. Scripts that are open change in the editor and wait for you to save. Scripts that are not open are written to disk at once.
9. **The message.** A message above the editor says how many matches changed in how many files. ReWire also shows errors here, such as a file it could not open. Dismiss hides the message.
10. **Undo the replacement.** Click Undo replace. Undo replace restores the old text in every changed file, including files already written to disk. A file you edited afterwards is left as it is. Only the last Replace all can be undone, and only until you open another folder or close RUT.
11. **Back to the files.** Click Files. Click Files to return to the file list.

## ReWire: check scripts with Compile

What Compile does, what it needs, and how to go to an error.

1. **What compiling is.** Before the game can run a script, it translates the text into instructions its script system can run. This is called compiling. If the text breaks a rule of the language, compiling stops with an error. Compile finds those errors here, before you start playing.
2. **The 3 script VMs.** The game runs scripts in 3 separate environments, each called a VM, short for virtual machine. SERVER runs the rules of the match. CLIENT runs on each player's computer, for effects and what you see. UI runs the menus.
3. **Choose what to check.** Click UI. A highlighted button is included in the check. If you changed only menu scripts, you can turn the others off. Click a button again to turn it back on. At least 1 must be on.
4. **What Compile needs.** Compile uses the game itself, so the game must be installed. If RUT does not know where it is, it asks for the game folder. The folder open in ReWire must be a mod with a mod.vdf file, or must contain or be inside a folder named scripts. mod.vdf is a small text file that describes a mod.
5. **What Compile does.** Compile first saves your open scripts. It then adds a small helper to the game folder, starts the game hidden in the background, and removes the helper when it is done. F7 does the same.
6. **While it runs.** The Problems area shows what is happening and how long it has taken. Compile turns into Cancel, which stops the check.
7. **Read the result.** Beside the word Problems, each VM shows passed, failed or not checked. Not checked means the check could not run, and the reason is listed below. If all of them passed, the game accepted the scripts it loaded.
8. **Go to an error.** Each error shows the VM, the message, the file, the line, and often the code itself. Click an error to open that script at that place. Lines with errors also turn red in the editor. Fix the first error first, because it can cause others.
9. **What an error looks like.** Using a name that does not exist is a common cause of errors.
10. **Your routine.** Edit, click Compile, click the first error, fix it, and compile again until everything passes. Passing means the game can read the scripts. It does not prove that they do what you want, so also try your mod in the game.

## ReWire: unsaved work and changed files

What ReWire asks before text could be lost, and what each answer does.

1. **2 copies of a script.** While you edit, there are 2 copies of a script: the text in the editor and the file on disk. Saving makes them the same. ReWire asks you whenever 1 copy could overwrite the other.
2. **Make a change.** Click in the code and type a few letters. Type something into the script and do not save it. The editor and the file are now different.
3. **Close a script with changes.** Close the tab. Now close a script that has unsaved changes. Point at its tab and click the x, or press Ctrl+W in the code. The script stays open, and ReWire asks first.
4. **Choose an answer.** Click Keep open. Save and close writes your changes to the file. Discard closes the script and drops your changes for good. Keep open returns to editing. For now, choose Keep open.
5. **When another program changes the file.** A script can also change outside RUT, for example in another editor. If you have no unsaved changes, ReWire loads the new text by itself. If you do, it asks.
6. **Choose which copy to keep.** Click Load from disk or Keep mine and save. Keep mine and save writes your text over the file, so the other program's change is lost. Load from disk reads the file again and drops your unsaved text. Choose the one that keeps the right copy.
7. **Closing RUT.** If scripts in the open folder have unsaved changes when you close RUT, a window asks whether to save them. Save writes them to the files, Discard closes without saving, and Keep editing keeps RUT open.
8. **Files outside the folder.** An open script that is not inside the open folder is read-only, and ReWire says so above the code. This happens when you open another folder while tabs are still open. To edit the script, open the folder it belongs to.

## ReArmory: around the window

Open a weapon, change a value and see what it does.

1. **What ReArmory is for.** Every weapon in the game has a text file that defines how it behaves: damage, magazine size, fire rate and much more. ReArmory opens that file and shows it as fields, bars and a model. When you change a value, the whole page updates.
2. **The workspace.** Weapons are kept in a workspace, a plain folder with 1 folder inside for each weapon.
3. **The weapon list.** Each row is a weapon in the workspace. Click a row to open it. If you set a game folder in Settings, weapons from the game can be listed here too.
4. **The model.** The middle shows the model that the weapon file names. Drag to turn it and use the wheel to zoom.
5. **The values.** Edit weapon holds the values people change most. Drag a slider or type a number. Typing can go beyond the ends of the slider. These are the base values, before any attachment is added.
6. **Change a value.** Magazine size, for example, is the number of shots before a reload. A change is saved to the weapon file when you press Enter or leave the field.
7. **See what changed.** The stat panel turns the values into bars. It also calculates numbers that are not in the file, such as DPS, the damage per second. It is the quickest way to notice that a weapon has become too strong.
8. **Try an attachment.** A mod is a set of changes that the game applies on top of the base values, such as a bigger magazine. Tick one and watch the stat panel. This is only a preview and does not change the file.
9. **Check for mistakes.** Click Validate. Validate reads the whole weapon and looks for problems, such as a mod that does nothing. ReArmory does this each time a weapon opens or changes, and the bottom line shows the result. Validate in the File menu shows the details. A warning is worth checking. An error should be fixed before you go on.
10. **Turn it into a mod.** Save as mod writes a folder that the game can load as a mod. It asks for a new, empty folder.

## ReArmory: weapons and workspaces

Find, create, copy and import weapons.

1. **Your workspace.** Click File, then Open. It chooses a workspace folder or a single weapon project. ReArmory remembers your workspace and opens it next time.
2. **Other places weapons come from.** Click File, then Sources. Sources lists extra folders to search. The game folder from Settings is included once you have set it. ReArmory finds the weapons in these folders and lists them with your own.
3. **Add or remove a source.** Look at the list. Add folder adds a folder with weapon files. Remove takes a folder off the list, and Restore puts back a folder that was found automatically. None of these delete files.
4. **Search.** Type part of a name. With a game folder set, the list can be long. Type part of a name to shorten it. Clear the text to see everything again.
5. **Open another weapon.** The model, the values and the stat panel all switch to that weapon. A weapon that names no model has an empty view.
6. **Start a new weapon.** Click New above the weapon list. New creates a weapon from scratch. New weapon in the File menu does the same thing.
7. **Give it a name.** This is the file name of the weapon, not the name players see. Use only letters, digits and underscores, and do not start with a digit.
8. **Create it.** Click Create. Cancel closes the field without creating anything.
9. **Copy a weapon.** Click File, then Duplicate weapon. It copies the open weapon under a new name. This is the best way to start, because a working weapon already has the values the game needs.
10. **Name the copy or cancel.** Click Cancel. Type a name and click Create to make the copy. You do not need one now, so click Cancel.
11. **Import a TF|2 weapon.** Import TF|2 weapon in the File menu copies a weapon file into your workspace. The original is not changed. You can also just change a weapon of the game: ReArmory then makes the copy for you and opens it. If the open weapon came from a source folder, it copies that weapon and does not ask for a file.

## ReArmory: weapon values

Learn what each value does and how to read the stat panel.

1. **Edit weapon.** The Weapon page has the values people change most, under Edit weapon. Drag a slider or type a number. Typing can go beyond the ends of the slider. A value saves when you press Enter, leave the field or let go of the slider. Revert all, at the bottom, undoes every change made to the weapon since it was made or imported.
2. **Name.** Name is what players see. In a game weapon it is often a word that starts with #. That is a token, which the game replaces with text in the player's language. ReLocalize edits those texts.
3. **Fire mode.** Fire mode sets what holding the trigger does. Automatic keeps firing. Semi-auto fires once per press.
4. **Near damage.** Type 25 in Damage (near) and press Enter. This is the damage of 1 hit at close range. Watch the stat panel under the model.
5. **Fire rate.** Type a number in Fire rate and press Enter, for example 600. Fire rate is the number of shots per minute. Raising it by 10 percent raises damage per second as much as raising damage by 10 percent.
6. **Reload.** Reload is the time in seconds for a full reload.
7. **The stat panel.** The bars under the model show the values that matter in a fight. A bar is long when the value is high for weapons of the same kind. When mods are ticked, the bars include their changes, and the number beside a value is what the mods add or take away.
8. **Distance.** Open All settings, then the tab Common values. It has more values, in sections. Distance belongs to the damage. Up to the near distance, a hit does near damage. At the far distance, it does far damage. In between, it changes gradually from near to far. The numbers are game units, and 1 unit is about 1 inch.
9. **Headshots.** Headshot multiplier is how much more a hit to the head does. 1.5 means 50 percent more damage. 1 means no bonus.
10. **Aiming.** ADS means aim down sights. ADS zoom holds the field of view while aiming, where a smaller number zooms in more, and the seconds it takes to get there. ADS out is the time it takes to leave the sights.

## ReArmory: mods and attachments

Preview, edit and add mods for a weapon.

1. **What a mod is.** A mod is a named set of changes inside the weapon file. The game switches it on when a player adds the attachment. ReArmory shows friendly names where it knows them, such as Extended mag.
2. **Tick to preview.** Tick Suppressor under Attachments and mods, at the right of the Weapon page. Ticking a mod adds it to the preview and the stat panel. You can tick several to see them together. The file does not change.
3. **Open a mod to edit it.** Click the name Extended mag. This opens the mod without ticking it. The values it changes are then listed below the name.
4. **What the mod changes.** Each row is a key and what happens to it. A key is the name of a value in the file. *1.15 multiplies the base value by 1.15. ++8 adds 8. --8 subtracts 8. A plain number replaces the base value.
5. **Change an override.** Type ++12 beside `ammo_clip_size` and press Enter. Make the extended magazine bigger. Write ++12 to add 12 shots to the base magazine, whatever its size.
6. **Add a key to the mod.** Click Add key. A mod can change any value of the weapon. Add key opens a small form where you name the value and its change.
7. **Name the key.** Type `deploy_time` in Key. A bigger magazine is heavier, so the weapon should take longer to raise. The key for that time is `deploy_time`.
8. **Set the change.** Type *1.2 in Value or operator. *1.2 makes it take 20 percent longer. The base value itself is not changed.
9. **Add it.** Click Add. Add writes the key into the mod and saves the weapon file.
10. **Make a new mod.** Click New beside Attachments and mods. New asks for a name and adds an empty mod. Fill it with Add key. The game only uses the mod if a script or an attachment switches it on by that name.
11. **Create or cancel.** Click Cancel. Type a name and click Create to add it, or Cancel to leave the weapon as it is.

## ReArmory: every key and the file

See all values of a weapon and edit its text.

1. **All settings.** The Weapon page and the tab Common values show the values people change most. The tab Settings of All settings shows every value in the weapon file, including those that have no field.
2. **Read a row.** Key is the name and Value is what the weapon uses. Changed by mods lists the mods that affect it. With a Season 3 game folder set, a last column says Known or Unknown, which tells you whether the game reads that key at all.
3. **Filter.** Type part of a name. A game weapon can have hundreds of keys. Type part of a key to find it.
4. **Edit in the list.** Type 16 beside `damage_far_value` and press Enter. Click a value and type a new one. It saves when you press Enter or leave the field.
5. **Add a key.** Click Add key. Use this for a value that is not in the file yet.
6. **The key.** Type `ammo_per_shot` in Key. Write the name exactly as the game knows it.
7. **Its value.** Type a number in Value, for example 2. 2 means that every shot uses 2 rounds.
8. **Add it.** Click Add. Add writes the key to the file. Cancel closes the form.
9. **The file itself.** Click Weapon script. It shows the text that the game reads. It includes every value you changed.
10. **Write in the file.** Add a line at the top that starts with //. That is a comment, a note for people that the game skips. The page name shows a * while there is unsaved text.
11. **Save the text.** Click Save. This text is the only thing here that you save by hand, with Save or Ctrl S. Save before you change a field, tick a mod or open another weapon, because those read the file again and discard unsaved text.

## ReArmory: the model view

Look at the weapon and play its animations.

1. **World model and View model.** Click World model. Most weapons have 2 models. World model is what other players see. View model is what you see in your own hands.
2. **Move around the model.** Click View at the top right of the model view. In Orbit, drag to turn the model and use the wheel to zoom. Free roam lets you fly through the view with the camera keys while you hold the look button.
3. **Frame.** Click Frame in the View menu. If you lose sight of the model, Frame moves the camera so that the whole model fits.
4. **Camera settings.** The View menu also holds the camera speed and the switches for the grid and the axes.
5. **Animations.** Idle, Fire, Reload and ADS play the matching animation. To use them, set a game folder in Settings and open a game weapon.
6. **Game shaders.** Click Game shaders in the View menu to see the difference, then click it again to go back. When this is on, the model is drawn with its materials. When it is off, the model is drawn as a plain solid shape, which makes its form easier to judge.
7. **Bloom.** Bloom in the View menu adds a soft glow around bright parts.
8. **Take the model to ReMDL.** Open in ReMDL in the View menu opens the model file in the model module, where you can change it. It works when the model is a loose file. It is dim for models inside game packages.

## ReArmory: models and sounds

Choose which models and sounds a weapon uses.

1. **References.** Open All settings, then the tab References. A weapon file does not contain models or sounds. It only refers to them by name. The tab lists those names.
2. **Models.** World model holds the path of the model. The path starts at the game folder or at the weapon's own folder.
3. **Look at it.** Click Preview. Preview shows this model on the Weapon page. Use it to check that a path is correct before you rely on it.
4. **Sounds.** Fire sounds come in 2 versions: first person is what you hear, and third person is what others hear. Each is the name of a sound event.
5. **Browse.** Browse lists the models or sounds that RUT found in your game, so you do not have to type names. Without a game folder in Settings there is nothing to list and the button is dim.
6. **Back to the values.** Click Weapon. The Weapon page shows the model and the main values again.

## ReArmory: check, export and install

Take a finished weapon into the game as a mod.

1. **The target.** Click File. Target, at the end of the menu, is the game that the weapon is for. It decides what Validate checks and what Save as mod writes.
2. **Validate.** Click File, then Validate. Validate checks the models and sounds, the keys and the mods. ReArmory also does it each time a weapon opens or changes. Checks against the game need a game folder in Settings and are left out without one.
3. **Findings.** The tab Validation of All settings lists them. Each row is Error, Warning or OK.
4. **Save as mod.** This writes a complete mod folder: the weapon file, a mod.vdf that describes the mod, and a report. It asks where to put it. Choose a new, empty folder, because it does not overwrite other files.
5. **Install to game.** This goes further and puts the mod in your game folder. It needs a game folder in Settings.
6. **What happens when you install.** ReArmory first does a trial run that changes nothing. A strip then says how many files it would copy. Only Install in that strip copies them. If the mod is already there, the button is Replace and install, and it asks again.
7. **Reload in running game.** A running game can read an installed weapon again without a restart. Copy console commands puts the commands on the clipboard. Paste them in the game console.
8. **The status line.** The bottom line shows what ReArmory is doing, and whether the open weapon has problems. Messages about finished work and errors appear above the page. Dismiss closes them.
9. **After installing.** ReDeploy lists the mods in your game. There you can switch a mod off, see conflicts and undo a change.
