// ReWire tutorials. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/rewire.
#include "foundation/ui_tutorial.hpp"

#define GREETING "rewire/scripts/vscripts/practice_greeting.gnut"
#define SCORE "rewire/scripts/vscripts/practice_score.nut"
#define MISTAKE "rewire/scripts/vscripts/practice_mistake.nut"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

// A step that works on the practice folder.
Step folder_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("rewire.example_open", "This step uses the practice folder.");
}
// A step that works on an open practice script.
Step file_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("rewire.example_active", "This step needs a practice script to be open.");
}
// A step that works on a practice script with an unsaved change.
Step edited_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("rewire.example_dirty", "This step needs a practice script with an unsaved change.");
}

RSR_TUTORIAL_LESSON("rewire.example_open", "Open the practice folder")
{
    t.step("Open the practice folder",
           "This part uses a small folder of practice scripts made for the tutorial. Your own scripts are not changed.")
        .open("rewire.prepare")
        .target("rewire.open_folder")
        .action("Click Do it for me, or click Open folder and pick the folder below.")
        .missing("Open folder is at the top left of ReWire.")
        .path("rewire")
        .on_state("rewire.example_open")
        .request("rewire.open_example");
}
RSR_TUTORIAL_LESSON("rewire.example_active", "Open a practice script")
{
    t.step("Open a practice script", "Click a script in the file list to open it in the editor.")
        .open("rewire.show_file", GREETING)
        .target("rewire.files.file.practice_greeting.gnut")
        .action("Click practice_greeting.gnut.")
        .missing("The file list is on the left, on the Files page, inside the folders scripts and vscripts.")
        .on_state("rewire.example_active")
        .request("rewire.open_file", GREETING);
}
RSR_TUTORIAL_LESSON("rewire.example_dirty", "Make a small change")
{
    t.step("Make a small change",
           "Type anything into the script. The change stays in the editor and is not written to the file until you "
           "save.")
        .open("rewire.open_file", GREETING)
        .target("rewire.editor")
        .action("Click in the code and type a few letters.")
        .missing("The editor is the large area on the right.")
        .on_state("rewire.example_dirty")
        .request("rewire.type_line", "// A line added by the tutorial");
}

// ------------------------------------------------------------------------------------------------------------ basics
RSR_TUTORIAL("rewire.basics", "rewire", "ReWire basics", "Open a script folder, edit a script and save it.")
{
    t.examples("rewire");
    t.unsaved("rewire.unsaved");

    t.step("What ReWire is",
           "ReWire edits game scripts. A script is a plain text file with instructions the game follows, such as what "
           "happens when a player scores. By changing scripts, a mod can change the rules of the game. A mod is a "
           "folder of changed or added files.")
        .target("shell.ribbon.rewire")
        .missing("ReWire is in the row of modules at the top of the window.");

    t.step("The script language",
           "The scripts are written in a language called Squirrel. Script files end in .nut or .gnut. Files ending in "
           ".rson are also text: they are lists the game reads, for example of the scripts to load. ReWire opens all 3.");

    t.step("Open a script folder",
           "ReWire works on 1 folder at a time, usually the folder of your mod. Open folder lets you choose it, and "
           "ReWire remembers it for next time. For this tutorial, use the practice folder. Your own folder comes back "
           "when the tutorial ends.")
        .open("rewire.prepare")
        .target("rewire.open_folder")
        .action("Click Do it for me, or click Open folder and pick the folder below.")
        .missing("Open folder is at the top left of ReWire.")
        .path("rewire")
        .on_state("rewire.example_open")
        .request("rewire.open_example");

    folder_step(t, "The open folder",
                "The name of the open folder is shown here. Rest the mouse on it to see its full location on your "
                "computer.")
        .target("rewire.folder_name")
        .missing("The folder name is beside Open folder at the top.");

    folder_step(t, "The file list",
                "This list shows every script in the open folder and its subfolders. Folders whose names start with a "
                "dot are left out. Click a folder to open or close it.")
        .open("rewire.show_side", "files")
        .target("rewire.files.list")
        .missing("The file list is on the left, on the Files page.");

    folder_step(t, "Open a script",
                "Click a file name to open the script. Start with a short one that greets a player.")
        .open("rewire.show_file", GREETING)
        .target("rewire.files.file.practice_greeting.gnut")
        .focus("rewire.files.list")
        .action("Click practice_greeting.gnut.")
        .missing("It is in the file list on the left, inside the folders scripts and vscripts.")
        .on_click()
        .press("rewire.files.file.practice_greeting.gnut")
        .wait_state("rewire.example_active");

    file_step(t, "The editor",
              "This is the script. Colours tell comments, language words, numbers and quoted text apart, which makes "
              "mistakes easier to spot. They are only a reading aid and are not saved in the file.")
        .open("rewire.open_file", GREETING)
        .target("rewire.editor")
        .missing("The editor is the large area on the right.");

    file_step(t, "Line numbers",
              "Every line has a number on its left. Error messages name a line, so the numbers help you find the right "
              "place. Lines that start with 2 slashes are comments, which are notes for people that the game skips.")
        .target("rewire.editor")
        .missing("The editor is the large area on the right.");

    file_step(t, "Read a function",
              "A function is a named group of instructions. Practice_Greet is one. The lines between its curly braces "
              "run when a script calls it by name. The word global makes a function usable from other scripts.")
        .target("rewire.editor")
        .missing("The editor is the large area on the right.");

    file_step(t, "Change something",
              "Click in the code and type, as in any text editor. A comment is a safe first change, because the game "
              "skips it. Nothing is written to the file yet.")
        .target("rewire.editor")
        .action("Type a comment, for example: // My first change")
        .missing("The editor is the large area on the right.")
        .on_state("rewire.example_dirty")
        .request("rewire.type_line", "// My first change");

    file_step(t, "Editing keys",
              "Drag the mouse to select text. Ctrl+C copies, Ctrl+X cuts, Ctrl+V pastes and Ctrl+A selects everything. "
              "Ctrl+Z undoes what you typed and Ctrl+Y redoes it. The Tab key inserts a tab, which scripts use to line "
              "up code.")
        .target("rewire.editor")
        .missing("The editor is the large area on the right.");

    edited_step(t, "Spot unsaved files",
                "A star after a name in the file list means that the file has unsaved changes. Its tab above the "
                "editor is marked too.")
        .open("rewire.show_side", "files")
        .target("rewire.files.list")
        .focus("rewire.tabs")
        .missing("The file list is on the left, on the Files page.");

    edited_step(t, "Save the script",
                "Save writes the script you are viewing to its file and replaces the old text. Here that is only the "
                "practice file. Ctrl+S does the same.")
        .target("rewire.save")
        .action("Click Save.")
        .missing("Save is at the top, beside the folder name.")
        .on_state("rewire.saved");

    folder_step(t, "Open a second script",
                "You can have many scripts open at once. Each one gets its own tab above the editor.")
        .open("rewire.show_file", SCORE)
        .target("rewire.files.file.practice_score.nut")
        .focus("rewire.files.list")
        .action("Click practice_score.nut.")
        .missing("It is in the file list on the left, inside the folders scripts and vscripts.")
        .on_click()
        .press("rewire.files.file.practice_score.nut");

    file_step(t, "Switch between tabs",
              "Click a tab to go to that script. Drag tabs to change their order. Rest the mouse on a tab to see where "
              "the file is.")
        .open("rewire.open_file", SCORE)
        .target("rewire.tabs")
        .missing("The tabs are in a row above the editor.");

    file_step(t, "The tab menu",
              "Right-click a tab for more choices: Close this tab, Close other tabs, Close all tabs to left and Close "
              "all tabs to right. Ctrl+W closes the tab you are viewing. If a file has unsaved changes, ReWire asks "
              "before closing it.")
        .target("rewire.tabs")
        .action("Right-click any tab.")
        .missing("The tabs are in a row above the editor.")
        .on_state("rewire.tab_menu_open")
        .context("rewire.tab.practice_score.nut");

    file_step(t, "Change this script too",
              "Add a line to the script you are viewing, so that there is something to save again. If a tab menu is "
              "open, click in the code to close it.")
        .open("rewire.open_file", SCORE)
        .target("rewire.editor")
        .action("Type a comment, for example: // My second change")
        .missing("The editor is the large area on the right.")
        .on_state("rewire.example_dirty")
        .request("rewire.type_line", "// My second change");

    edited_step(t, "Save every script",
                "Save all writes every open script that has unsaved changes and belongs to the open folder. Use it "
                "after changing several files. Ctrl+Shift+S does the same.")
        .target("rewire.save_all")
        .action("Click Save all.")
        .missing("Save all is at the top, beside Save.")
        .on_state("rewire.saved_all");

    folder_step(t, "Find a file by name",
                "A real mod can have hundreds of scripts. Type part of a name in Filter files to show only the files "
                "that match. Empty the box to see everything again.")
        .open("rewire.show_side", "files")
        .target("kit.search.##sqre-filter")
        .focus("rewire.files.list")
        .action("Type score.")
        .missing("Filter files is at the top of the Files page on the left.")
        .on_edit()
        .type("kit.search.##sqre-filter", "score");

    folder_step(t, "Show other files",
                "The list normally shows only script files. Tick All files to see everything in the folder. In the "
                "practice folder, a text file called practice_notes.txt appears. Files that are not text cannot be "
                "opened here.")
        .open("rewire.clear_filter")
        .target("rewire.files.all")
        .focus("rewire.files.list")
        .action("Tick All files.")
        .missing("All files is below Filter files on the left.")
        .on_state("rewire.all_files")
        .set_bool("rewire.files.all", true);

    folder_step(t, "Refresh the list",
                "If you add or remove files outside RUT, for example in Windows Explorer, click Refresh to read the "
                "folder again. This does not change your files or your open tabs.")
        .open("rewire.show_side", "files")
        .target("rewire.files.refresh")
        .action("Click Refresh.")
        .missing("Refresh is beside All files on the left.")
        .on_click()
        .press("rewire.files.refresh");

    folder_step(t, "Resize the areas",
                "Drag the thin bar between the file list and the editor to change their widths. The bar under the "
                "editor changes the height of the Problems area.")
        .target("pane.rewire.side")
        .focus("pane.rewire.problems")
        .missing("The bar is on the right edge of the file list.");

    t.step("Well done",
           "You can now open a folder, edit scripts and save them. The next tutorials show how to find and replace "
           "text, how to check your scripts with the game, and what happens to unsaved work.");
}

// ------------------------------------------------------------------------------------------------------ find in 1 file
RSR_TUTORIAL("rewire.find", "rewire", "Find and replace in 1 script", "Find a word, step through the matches and fix a typing mistake.")
{
    t.examples("rewire");
    t.unsaved("rewire.unsaved");

    t.step("What you will do",
           "One practice script has a typing mistake: a name is spelled in 2 different ways. The game treats these as "
           "2 different names, so the script would not work. You will find the mistake and fix it.")
        .open("rewire.open_file", MISTAKE)
        .target("rewire.editor")
        .missing("The editor is the large area on the right.");

    file_step(t, "Open the find bar",
              "The find bar searches the script you are viewing. Press Ctrl+F to open it. If you selected a word "
              "first, that word is filled in for you.")
        .open("rewire.open_file", MISTAKE)
        .target("rewire.editor")
        .action("Click in the code, then press Ctrl+F.")
        .missing("The editor is the large area on the right.")
        .on_state("rewire.find_open")
        .request("rewire.show_find", "find");

    file_step(t, "Type what to find",
              "A variable is a named value in a script. This script has one called practiceScore. Type its name, and "
              "matches are highlighted in the code as you type.")
        .open("rewire.show_find", "find")
        .target("rewire.find.text")
        .focus("rewire.editor")
        .action("Type practiceScore.")
        .missing("The Find box is above the code. Press Ctrl+F in the code to open it.")
        .on_edit()
        .type("rewire.find.text", "practiceScore");

    file_step(t, "Go to the next match",
              "Next selects the following match and scrolls the code to it. After the last match, it starts again at "
              "the first. F3, or Enter in the Find box, does the same.")
        .open("rewire.show_find", "find")
        .target("rewire.find.next")
        .focus("rewire.editor")
        .action("Click Next.")
        .missing("Next is in the find bar above the code.")
        .on_click()
        .press("rewire.find.next");

    file_step(t, "Previous match",
              "Previous goes the other way. Shift+F3, or Shift+Enter in the Find box, does the same. The counter "
              "beside it shows which match you are on and how many there are.")
        .open("rewire.show_find", "find")
        .target("rewire.find.previous")
        .focus("rewire.editor")
        .action("Click Previous.")
        .missing("Previous is in the find bar above the code.")
        .on_click()
        .press("rewire.find.previous");

    file_step(t, "Match case",
              "Normally, capital and small letters count as the same, so score also finds Score. Turn on Aa when the "
              "difference matters. In Squirrel it does: score and Score are 2 different names.")
        .open("rewire.show_find", "find")
        .target("rewire.find.case")
        .focus("rewire.editor")
        .action("Click Aa.")
        .missing("Aa is in the find bar, right of the Find box.")
        .on_state("rewire.find_case_on")
        .set_bool("rewire.find.case", true);

    file_step(t, "Whole word",
              "Word finds the text only when it stands alone. With it on, score no longer matches inside "
              "practiceScore. Use it for short names that also appear inside longer ones.")
        .open("rewire.show_find", "find")
        .target("rewire.find.word")
        .focus("rewire.editor")
        .action("Click Word.")
        .missing("Word is in the find bar, right of Aa.")
        .on_state("rewire.find_word_on")
        .set_bool("rewire.find.word", true);

    file_step(t, "Find near matches",
              "Exact finds only the text you typed. Similar also finds text that is nearly the same, which is a good way "
              "to catch typing mistakes. A number box appears beside it.")
        .open("rewire.show_find", "find")
        .target("rewire.find.close")
        .focus("rewire.editor")
        .action("Click Similar, right of Exact.")
        .missing("Similar is in the find bar, right of Exact.")
        .on_state("rewire.find_close_on")
        .set_bool("rewire.find.close", true);

    file_step(t, "Set the allowed difference",
              "The number is how many characters may be added, removed or changed. 2 swapped letters count as 2, so "
              "set it to 2. Now practiceScroe is highlighted as well, and that is the mistake.")
        .open("rewire.show_find", "close")
        .target("rewire.find.differences")
        .focus("rewire.editor")
        .action("Set the number to 2.")
        .missing("The number box shows in the find bar while Similar is on.")
        .on_state("rewire.find_differences_set")
        .set_int("rewire.find.differences", 2);

    file_step(t, "Back to exact",
              "Similar is useful for searching but risky for replacing, because it would also change names that are only "
              "similar. Switch back to Exact before you replace anything.")
        .open("rewire.show_find", "find")
        .target("rewire.find.exact")
        .action("Click Exact.")
        .missing("Exact is in the find bar, left of Similar.")
        .on_click()
        .press("rewire.find.exact");

    file_step(t, "Open replace",
              "Replace swaps the text it finds for other text. Ctrl+H opens the find bar with a second row for this.")
        .target("rewire.editor")
        .action("Click in the code, then press Ctrl+H.")
        .missing("The editor is the large area on the right.")
        .on_state("rewire.replace_open")
        .request("rewire.show_find", "replace");

    file_step(t, "Type the wrong name",
              "Put the misspelled name in the Find box, so that only the mistake is found.")
        .open("rewire.show_find", "replace")
        .target("rewire.find.text")
        .focus("rewire.editor")
        .action("Type practiceScroe in the Find box.")
        .missing("The Find box is above the code.")
        .on_edit()
        .type("rewire.find.text", "practiceScroe");

    file_step(t, "Type the right name", "Replace with holds the new text. Leave it empty to delete what was found.")
        .open("rewire.show_find", "replace")
        .target("rewire.find.replace_with")
        .action("Type practiceScore in the Replace with box.")
        .missing("Replace with is below the Find box. Press Ctrl+H in the code to open it.")
        .on_edit()
        .type("rewire.find.replace_with", "practiceScore");

    file_step(t, "Replace 1 match",
              "Replace changes the selected match and moves to the next one, so you can check each. If no match is "
              "selected yet, the first click only selects one. Only the text in the editor changes, not the file.")
        .open("rewire.show_find", "replace")
        .target("rewire.find.replace")
        .focus("rewire.editor")
        .action("Click Replace until 1 match has changed.")
        .missing("Replace is right of the Replace with box.")
        .on_state("rewire.match_replaced")
        .press("rewire.find.next")
        .press("rewire.find.replace");

    file_step(t, "Replace the rest",
              "Replace all changes every match in this script at once. Again, only the text in the editor changes "
              "until you save.")
        .open("rewire.show_find", "replace")
        .target("rewire.find.replace_all")
        .focus("rewire.editor")
        .action("Click Replace all.")
        .missing("Replace all is right of Replace.")
        .on_click()
        .press("rewire.find.replace_all");

    edited_step(t, "Save the fix",
                "The mistake is fixed in the editor. Save writes the fix to the practice file.")
        .target("rewire.save")
        .action("Click Save.")
        .missing("Save is at the top, beside the folder name.")
        .on_state("rewire.saved");

    file_step(t, "Close the find bar", "Close, at the end of the find bar, hides the bar and removes the highlights.")
        .target("rewire.find.hide")
        .action("Click the last button in the find bar, Close.")
        .missing("It is the last button in the first row of the find bar.")
        .on_click()
        .press("rewire.find.hide");
}

// --------------------------------------------------------------------------------------------------- find in the folder
RSR_TUTORIAL("rewire.search", "rewire", "Search a whole folder", "Find text in every script, rename it everywhere and "
                                                                 "undo the change.")
{
    t.examples("rewire");
    t.unsaved("rewire.unsaved");

    t.step("Why search a folder",
           "Scripts use each other, so 1 name can appear in many files. The Search page looks through the whole folder "
           "at once. Use it to learn where a name is used, or to rename it everywhere.")
        .open("rewire.open_example");

    folder_step(t, "Open the Search page",
                "The left side has 2 pages, Files and Search. Ctrl+Shift+F also opens Search.")
        .target("kit.segment.##sqre-pane.Search")
        .action("Click Search.")
        .missing("Files and Search are at the top of the left side.")
        .on_state("rewire.side_search")
        .press("kit.segment.##sqre-pane.Search");

    folder_step(t, "Type what to find",
                "Type a name in Find in folder. The search starts by itself a moment after you stop typing. It "
                "includes unsaved text in open scripts.")
        .open("rewire.show_side", "search")
        .target("rewire.search.text")
        .focus("rewire.search.results")
        .action("Type practiceScore.")
        .missing("Find in folder is at the top of the Search page on the left.")
        .on_state("rewire.search_has_results")
        .type("rewire.search.text", "practiceScore");

    folder_step(t, "The search options",
                "These work as in the find bar. Aa tells capital and small letters apart. Word finds only whole words. "
                "Exact finds the same text, and Similar also finds text with small differences.")
        .open("rewire.show_side", "search")
        .target("rewire.search.case")
        .focus("rewire.search.word")
        .focus("rewire.search.exact")
        .focus("rewire.search.close")
        .focus("rewire.search.results")
        .missing("The options are below Find in folder.");

    folder_step(t, "Read the results",
                "Under each file name are the lines that match, with their line numbers. The text above the list "
                "counts the matches and files. If All files is ticked on the Files page, those files are searched as "
                "well.")
        .open("rewire.show_side", "search")
        .target("rewire.search.results")
        .missing("The results are on the Search page on the left.");

    folder_step(t, "Go to a match",
                "Click a line in the results. The script opens with the match selected, ready to read or change.")
        .open("rewire.show_side", "search")
        .target("rewire.search.results")
        .focus("rewire.editor")
        .action("Click a line under a file name.")
        .missing("The results are on the Search page on the left. Type practiceScore in Find in folder if it is empty.")
        .on_state("rewire.result_opened")
        .request("rewire.open_first_result");

    folder_step(t, "Type a new name",
                "Now rename practiceScore in every script. Type the new name in Replace with. Nothing changes yet.")
        .open("rewire.show_side", "search")
        .target("rewire.search.replace_with")
        .action("Type trainingScore.")
        .missing("Replace with is below the search options.")
        .on_edit()
        .type("rewire.search.replace_with", "trainingScore");

    folder_step(t, "Replace in every file",
                "Read this before you click. Scripts that are open change in the editor and wait for you to save. "
                "Scripts that are not open are written to disk at once. Here, that affects only the practice folder.")
        .open("rewire.show_side", "search")
        .target("rewire.search.replace_all")
        .focus("rewire.search.results")
        .action("Click Replace all.")
        .missing("Replace all is below Replace with. It can be clicked once the search has results.")
        .on_state("rewire.folder_replaced");

    folder_step(t, "The message",
                "A message above the editor says how many matches changed in how many files. ReWire also shows errors "
                "here, such as a file it could not open. Dismiss hides the message.")
        .target("rewire.notice.dismiss")
        .missing("If there is no message above the editor, it has already been dismissed.")
        .on_click()
        .press("rewire.notice.dismiss");

    folder_step(t, "Undo the replacement",
                "Undo replace restores the old text in every changed file, including files already written to disk. A "
                "file you edited afterwards is left as it is. Only the last Replace all can be undone, and only until "
                "you open another folder or close RUT.")
        .open("rewire.show_side", "search")
        .target("rewire.search.undo")
        .action("Click Undo replace.")
        .missing("Undo replace appears beside Replace all after a replacement.")
        .on_state("rewire.replace_undone");

    folder_step(t, "Back to the files", "Click Files to return to the file list.")
        .target("kit.segment.##sqre-pane.Files")
        .action("Click Files.")
        .missing("Files and Search are at the top of the left side.")
        .on_state("rewire.side_files")
        .press("kit.segment.##sqre-pane.Files");
}

// ------------------------------------------------------------------------------------------------------------- compile
RSR_TUTORIAL("rewire.compile", "rewire", "Check scripts with Compile", "What Compile does, what it needs, and how to go to an error.")
{
    t.examples("rewire");
    t.unsaved("rewire.unsaved");

    t.step("What compiling is",
           "Before the game can run a script, it translates the text into instructions its script system can run. This "
           "is called compiling. If the text breaks a rule of the language, compiling stops with an error. Compile "
           "finds those errors here, before you start playing.")
        .open("rewire.open_example");

    folder_step(t, "The 3 script VMs",
                "The game runs scripts in 3 separate environments, each called a VM, short for virtual machine. SERVER "
                "runs the rules of the match. CLIENT runs on each player's computer, for effects and what you see. UI "
                "runs the menus.")
        .target("rewire.vm.SERVER")
        .focus("rewire.vm.CLIENT")
        .focus("rewire.vm.UI")
        .missing("SERVER, CLIENT and UI are at the top right of ReWire.");

    folder_step(t, "Choose what to check",
                "A highlighted button is included in the check. If you changed only menu scripts, you can turn the "
                "others off. Click a button again to turn it back on. At least 1 must be on.")
        .target("rewire.vm.UI")
        .action("Click UI.")
        .missing("UI is at the top right, beside CLIENT.")
        .on_click()
        .press("rewire.vm.UI");

    folder_step(t, "What Compile needs",
                "Compile uses the game itself, so the game must be installed. If RUT does not know where it is, it asks "
                "for the game folder. The folder open in ReWire must be a mod with a mod.vdf file, or must contain or "
                "be inside a folder named scripts. mod.vdf is a small text file that describes a mod.")
        .target("kit.button.Compile")
        .missing("Compile is at the top right of ReWire.");

    folder_step(t, "What Compile does",
                "Compile first saves your open scripts. It then adds a small helper to the game folder, starts the "
                "game hidden in the background, and removes the helper when it is done. F7 does the same. You do not "
                "need to click it now, because this tutorial works without a game.")
        .target("kit.button.Compile")
        .missing("Compile is at the top right of ReWire.");

    folder_step(t, "While it runs",
                "The Problems area shows what is happening and how long it has taken. Compile turns into Cancel, which "
                "stops the check.")
        .target("rewire.problems")
        .focus("kit.button.Compile")
        .missing("Problems is at the bottom, under the editor.");

    folder_step(t, "Read the result",
                "Beside the word Problems, each VM shows passed, failed or not checked. Not checked means the check "
                "could not run, and the reason is listed below. If all of them passed, the game accepted the scripts "
                "it loaded.")
        .target("rewire.problems")
        .missing("Problems is at the bottom, under the editor.");

    folder_step(t, "Go to an error",
                "Each error shows the VM, the message, the file, the line, and often the code itself. Click an error to "
                "open that script at that place. Lines with errors also turn red in the editor. Fix the first error "
                "first, because it can cause others.")
        .target("rewire.problems")
        .focus("rewire.editor")
        .missing("Problems is at the bottom, under the editor.");

    folder_step(t, "What an error looks like",
                "This practice script uses the name practiceScroe, but the variable is called practiceScore. Using a "
                "name that does not exist is a common cause of errors. The tutorial Find and replace in 1 script shows "
                "how to fix it.")
        .open("rewire.open_file", MISTAKE)
        .target("rewire.editor")
        .missing("The editor is the large area on the right.");

    t.step("Your routine",
           "Edit, click Compile, click the first error, fix it, and compile again until everything passes. Passing "
           "means the game can read the scripts. It does not prove that they do what you want, so also try your mod in "
           "the game.");
}

// ------------------------------------------------------------------------------------------------------------- unsaved
RSR_TUTORIAL("rewire.unsaved_work", "rewire", "Unsaved work and changed files", "What ReWire asks before text could be lost, and what each answer does.")
{
    t.examples("rewire");
    t.unsaved("rewire.unsaved");

    t.step("2 copies of a script",
           "While you edit, there are 2 copies of a script: the text in the editor and the file on disk. Saving makes "
           "them the same. ReWire asks you whenever 1 copy could overwrite the other.")
        .open("rewire.open_file", GREETING);

    file_step(t, "Make a change",
              "Type something into the script and do not save it. The editor and the file are now different.")
        .open("rewire.open_file", GREETING)
        .target("rewire.editor")
        .action("Click in the code and type a few letters.")
        .missing("The editor is the large area on the right.")
        .on_state("rewire.example_dirty")
        .request("rewire.type_line", "// A line that is not saved yet");

    edited_step(t, "Close a script with changes",
                "Now close a script that has unsaved changes. Point at its tab and click the x, or press Ctrl+W in the "
                "code. The script stays open, and ReWire asks first.")
        .target("rewire.tabs")
        .action("Close the tab.")
        .missing("The tabs are in a row above the editor.")
        .on_state("rewire.asking_to_close")
        .request("rewire.close_tab");

    edited_step(t, "Choose an answer",
                "Save and close writes your changes to the file. Discard closes the script and drops your changes for "
                "good. Keep open returns to editing. For now, choose Keep open.")
        .target("rewire.closing.keep")
        .focus("rewire.closing.save")
        .focus("rewire.closing.discard")
        .action("Click Keep open.")
        .missing("The question is above the code. Close a tab with unsaved changes to see it.")
        .on_state("rewire.close_answered");

    file_step(t, "When another program changes the file",
                "A script can also change outside RUT, for example in another editor. If you have no unsaved changes, "
                "ReWire loads the new text by itself. If you do, it asks. To show this, Do it for me adds a line to "
                "the practice file on disk.")
        .open("rewire.open_file", GREETING)
        .target("rewire.editor")
        .action("Click Do it for me.")
        .missing("The editor is the large area on the right.")
        .on_state("rewire.asking_about_disk")
        .request("rewire.change_on_disk", "// A line written by another program");

    edited_step(t, "Choose which copy to keep",
                "Keep mine and save writes your text over the file, so the other program's change is lost. Load from "
                "disk reads the file again and drops your unsaved text. Choose the one that keeps the right copy. Here "
                "either is fine, because both affect only the practice file.")
        .target("rewire.disk.load")
        .focus("rewire.disk.keep")
        .action("Click Load from disk or Keep mine and save.")
        .missing("The question is above the code while the file on disk differs from your text.")
        .on_state("rewire.disk_answered");

    t.step("Closing RUT",
           "If scripts in the open folder have unsaved changes when you close RUT, a window asks whether to save them. "
           "Save writes them to the files, Discard closes without saving, and Keep editing keeps RUT open.");

    t.step("Files outside the folder",
           "An open script that is not inside the open folder is read-only, and ReWire says so above the code. This "
           "happens when you open another folder while tabs are still open. To edit the script, open the folder it "
           "belongs to.");
}
} // namespace

#undef GREETING
#undef SCORE
#undef MISTAKE
