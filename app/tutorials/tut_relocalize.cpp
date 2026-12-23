// ReLocalize tutorials. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/relocalize.
// The relocalize.* requests are handled by tutorial_hooks in modules/ReLocalize/relocalize_ui.inl. Merge and Write output are always
// the user's own click; the practice files are in the tutorial workspace, so that is where the new file goes.
#include "foundation/ui_tutorial.hpp"

#define RES "relocalize/game/resource/practice_"
#define BASE "sources=" RES "english.txt," RES "french.txt," RES "german.txt"
#define ADDON "relocalize/addon/resource/addon_french.txt"
#define SCAN "relocalize/scan"
#define FONT "relocalize/fonts/practice_font.json"
#define ALL BASE "," ADDON ";scan=" SCAN ";font=" FONT
#define EXPORTS "sources=relocalize/exports/localization_english.locl,relocalize/exports/localization_french.json"
#define CLEAR "filter=;query="

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

void begin(Tutorial &t)
{
    t.examples("relocalize");
}
Step open_all(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body)
        .target("relocalize.sources")
        .missing("SOURCES is on the left of ReLocalize.")
        .action("Click Do it for me.")
        .path("relocalize/game")
        .on_state("relocalize.addon_open")
        .request("relocalize.load_example", ALL)
        .wait_state("relocalize.addon_open");
}
Step file_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("relocalize.addon_open", "This step needs the practice files, set to French.");
}

RSR_TUTORIAL_LESSON("relocalize.addon_open", "Open the practice files")
{
    open_all(t, "Open the practice files",
             "These small text files in English, French and German were made for the tutorial. The files you had open "
             "come back when the tutorial ends, with your edits.");
}
RSR_TUTORIAL_LESSON("relocalize.locl_open", "Open the practice exports")
{
    t.step("Open the practice exports",
           "These 2 tiny files are laid out like a LOCL export. The files you had open come back when the tutorial ends.")
        .target("relocalize.sources")
        .missing("SOURCES is on the left of ReLocalize.")
        .action("Click Do it for me.")
        .path("relocalize/exports")
        .on_state("relocalize.locl_open")
        .request("relocalize.load_example", EXPORTS)
        .wait_state("relocalize.locl_open");
}

// ------------------------------------------------------------------------------------------------------------ start here
RSR_TUTORIAL("relocalize.start", "relocalize", "Start here", "Find a missing translation, write it and save a new file.")
{
    begin(t);
    t.step("What ReLocalize is for",
           "Games keep the text you read on screen in language files, 1 file per language. Each text has a name, "
           "called a token. ReLocalize shows the languages side by side, finds what is missing and helps you fill it "
           "in.");
    open_all(t, "Open the practice files",
             "This tutorial uses small practice files in English, French and German. The files you had open come back "
             "when the tutorial ends.");
    file_step(t, "The table",
              "Each row is a token. It shows the token name, the English text, the French text and a status. OK means "
              "that nothing needs to be done.")
        .open("relocalize.show", CLEAR)
        .target("relocalize.table")
        .missing("The table is in the middle of ReLocalize.");
    file_step(t, "Show what is missing",
              "Each button above the table shows 1 kind of row, with a count. Missing shows texts that exist in "
              "English but not in French.")
        .open("relocalize.show", CLEAR)
        .target("relocalize.chip.Missing")
        .missing("Missing is in the row of buttons above the table.")
        .action("Click Missing.")
        .on_click()
        .press("relocalize.chip.Missing");
    file_step(t, "Pick the token", "PRACTICE_GOODBYE has no French text yet. Click it.")
        .open("relocalize.show", "filter=missing;query=")
        .target("relocalize.token.PRACTICE_GOODBYE")
        .missing("PRACTICE_GOODBYE is a row in the table. Click All above the table if it is hidden.")
        .action("Click PRACTICE_GOODBYE.")
        .on_click()
        .press("relocalize.token.PRACTICE_GOODBYE");
    file_step(t, "Read the English text",
              "The right side shows the token you picked. The top box holds the English text, which is only for reading.")
        .open("relocalize.show", CLEAR ";token=PRACTICE_GOODBYE")
        .target("relocalize.reference_text")
        .missing("The english box is on the right, under the token name. A token must be selected.");
    file_step(t, "Write the French text", "Type your translation in the box under french, for example Au revoir.")
        .open("relocalize.show", CLEAR ";token=PRACTICE_GOODBYE")
        .target("relocalize.text")
        .missing("The french box is on the right, under the english box. A token must be selected.")
        .action("Type a French text.")
        .on_state("relocalize.edited")
        .type("relocalize.text", "Au revoir");
    file_step(t, "Nothing is saved yet",
              "The bar at the bottom counts your unsaved edits. ReLocalize never changes the files you opened. Your edits "
              "go to a new file.")
        .target("relocalize.footer")
        .missing("The bar is at the very bottom of ReLocalize.");
    file_step(t, "Where the new file goes",
              "New file shows the file that will be written. ReLocalize suggests a folder named relocalized beside the "
              "original. For this tutorial, that is a practice folder.")
        .target("relocalize.out")
        .missing("New file is at the right end of the top bar.")
        .action("Look at the path, then click Next.");
    file_step(t, "Write it",
              "Write output combines the French texts and your edits in the new file. The tutorial leaves this click "
              "to you. The button is grey until you have changed something.")
        .target("relocalize.write")
        .missing("Write output is at the right end of the top bar.")
        .action("Click Write output.")
        .on_state("relocalize.written");
    file_step(t, "Check the result",
              "Output lists each file you have written, with its path. If something went wrong, the Log tab explains why.")
        .open("relocalize.show", "tab=1")
        .target("relocalize.issues")
        .missing("Output is a tab at the bottom of ReLocalize.")
        .path("relocalize/game");
    t.step("Well done",
           "You found a missing text, translated it and wrote a new file. The other tutorials cover each part of "
           "ReLocalize. Pick them from the Tutorials menu in the menu bar.");
}

// --------------------------------------------------------------------------------------------------------- sources
RSR_TUTORIAL("relocalize.sources", "relocalize", "Files and languages",
             "Add and remove language files, and choose which languages to compare.")
{
    begin(t);
    t.step("Open 3 language files", "The practice game has English, French and German texts.")
        .target("relocalize.sources")
        .missing("SOURCES is on the left of ReLocalize.")
        .action("Click Do it for me.")
        .path("relocalize/game")
        .on_state("relocalize.example_open")
        .request("relocalize.load_example", BASE)
        .wait_state("relocalize.example_open");
#define NEED .need("relocalize.example_open", "This step needs the practice files.")
    t.step("Load your own files",
           "Load has 2 choices. File opens 1 file. Folder opens every language file inside a folder. ReLocalize can "
           "read language .txt files, LOCL exports and .rpak packages.")
        NEED.target("relocalize.load")
        .missing("Load is at the left of the top bar, beside the name ReLocalize.")
        .action("Look, then click Next.");
    t.step("Add works the same way", "Add beside SOURCES offers the same 2 choices. The files that are already open "
                                     "stay open.")
        NEED.target("relocalize.small.add")
        .missing("Add is at the right of the SOURCES title on the left.")
        .action("Look, then click Next.");
    t.step("A file in the list",
           "Each row shows the file name, how the file is stored and how many texts it has. This file also says 1 "
           "duplicate key, because it contains the same token twice. Click a row to work on its language.")
        NEED.target("relocalize.source.practice_french.txt")
        .missing("practice_french.txt is a row under SOURCES on the left.")
        .action("Click practice_french.txt.")
        .on_click()
        .press("relocalize.source.practice_french.txt");
    t.step("Remove a file from the list",
           "Right click a file and choose Remove. The file only leaves this list. It is not deleted from your disk.")
        NEED.target("relocalize.source.practice_german.txt")
        .missing("practice_german.txt is a row under SOURCES on the left.")
        .action("Look, then click Next.");
    t.step("Add a mod's file",
           "Mods often change a few texts of a game. This step adds a small French file from a practice mod. It "
           "appears below the game's file.")
        NEED.target("relocalize.sources")
        .missing("SOURCES is on the left of ReLocalize.")
        .action("Click Do it for me.")
        .path(ADDON)
        .on_state("relocalize.addon_open")
        .request("relocalize.load_example", BASE "," ADDON)
        .wait_state("relocalize.addon_open");
    t.step("How complete each language is",
           "Each bar shows how much of the reference language is translated. Green is complete, and yellow has gaps. "
           "The number shows how many texts there are.")
        NEED.target("relocalize.languages")
        .missing("The language bars are on the left, under the files.");
    t.step("Switch language", "Click german to work on German. Edits you made in another language are kept.")
        NEED.open("relocalize.show", "language=french")
        .target("relocalize.language.german")
        .missing("german is in the list of languages on the left, under the files.")
        .action("Click german.")
        .on_state("relocalize.german")
        .press("relocalize.language.german");
    t.step("The Language box", "Language in the top bar does the same. Pick french to go back.")
        NEED.open("relocalize.show", "language=german")
        .target("relocalize.language_box")
        .missing("Language is in the top bar, right of Reference.")
        .action("Choose french in Language.")
        .on_state("relocalize.french")
        .request("relocalize.show", "language=french")
        .wait_state("relocalize.french");
    t.step("The Reference box",
           "Reference is the language that the others are compared with. It starts as English. Try german, and the "
           "table and the bars compare with German instead.")
        NEED.open("relocalize.show", "language=french;reference=english")
        .target("relocalize.reference")
        .missing("Reference is in the top bar, right of Load.")
        .action("Choose german in Reference.")
        .on_state("relocalize.reference_german")
        .request("relocalize.show", "reference=german")
        .wait_state("relocalize.reference_german");
    t.step("Check again",
           "Check reads every file again and looks for problems. Use it after changing a file in another program.")
        NEED.open("relocalize.show", "reference=english")
        .target("relocalize.check")
        .missing("Check is in the top bar, right of Language.")
        .action("Click Check.")
        .on_click()
        .wait_state("relocalize.idle")
        .press("relocalize.check");
    t.step("The totals",
           "The bar at the bottom counts tokens, languages and sources. It says Working while files are being read. A "
           "red dot means that the last run had an error.")
        NEED.target("relocalize.footer")
        .missing("The bar is at the very bottom of ReLocalize.");
#undef NEED
}

// --------------------------------------------------------------------------------------------------------- table
RSR_TUTORIAL("relocalize.table", "relocalize", "Find the rows that need work",
             "Filter by status, search, and learn what each status means.")
{
    begin(t);
    open_all(t, "Open the practice files", "The practice files contain at least 1 of every problem ReLocalize can find.");
    file_step(t, "Read a row",
              "TOKEN is the name the game uses. The next 2 columns are the reference text and the text you are working "
              "on. Drag the line between 2 column titles to make a column wider.")
        .open("relocalize.show", CLEAR)
        .target("relocalize.table")
        .missing("The table is in the middle of ReLocalize.");
    file_step(t, "Conflicts", "2 files give the same token different texts. You choose which text to keep.")
        .open("relocalize.show", CLEAR)
        .target("relocalize.chip.Conflicts")
        .missing("Conflicts is in the row of buttons above the table.")
        .action("Click Conflicts.")
        .on_click()
        .press("relocalize.chip.Conflicts");
    file_step(t, "Extra",
              "These tokens exist in French but not in English. They are often left over from an older version.")
        .open("relocalize.show", CLEAR)
        .target("relocalize.chip.Extra")
        .missing("Extra is in the row of buttons above the table.")
        .action("Click Extra.")
        .on_click()
        .press("relocalize.chip.Extra");
    file_step(t, "Untranslated",
              "The French text is the same as the English text. It may still need translating, or it may be correct, "
              "like Options, which is the same word in both languages.")
        .open("relocalize.show", CLEAR)
        .target("relocalize.chip.Untranslated")
        .missing("Untranslated is in the row of buttons above the table.")
        .action("Click Untranslated.")
        .on_click()
        .press("relocalize.chip.Untranslated");
    file_step(t, "Unresolved",
              "A script or menu asks for this token, but no file has a text for it. Players would see the raw name.")
        .open("relocalize.show", CLEAR)
        .target("relocalize.chip.Unresolved")
        .missing("Unresolved is in the row of buttons above the table.")
        .action("Click Unresolved.")
        .on_click()
        .press("relocalize.chip.Unresolved");
    file_step(t, "Missing glyphs",
              "The text uses a character that the font cannot draw. A glyph is the shape a font draws for a character.")
        .open("relocalize.show", CLEAR)
        .target("relocalize.chip.Missing glyphs")
        .missing("Missing glyphs is in the row of buttons above the table.")
        .action("Click Missing glyphs.")
        .on_click()
        .press("relocalize.chip.Missing glyphs");
    file_step(t, "Edited", "These are rows that you changed and have not written yet. There may be none right now.")
        .open("relocalize.show", CLEAR)
        .target("relocalize.chip.Edited")
        .missing("Edited is in the row of buttons above the table.");
    file_step(t, "Show everything again", "All shows every row. Clicking a filter button that is already on does the "
                                          "same.")
        .open("relocalize.show", "filter=missing;query=")
        .target("relocalize.chip.All")
        .missing("All is the first button above the table.")
        .action("Click All.")
        .on_click()
        .press("relocalize.chip.All");
    file_step(t, "Search",
              "Search covers the token names and both texts. Type crate to find every row about crates.")
        .open("relocalize.show", CLEAR)
        .target("kit.search.##rl-search")
        .missing("Search tokens or text is at the right above the table.")
        .action("Type crate.")
        .on_edit()
        .type("kit.search.##rl-search", "crate");
    file_step(t, "Clear the search",
              "The search and the buttons work together. If a row seems to be missing, clear the search and click All.")
        .open("relocalize.show", CLEAR)
        .target("relocalize.table")
        .missing("The table is in the middle of ReLocalize.");
}

// --------------------------------------------------------------------------------------------------------- edit
RSR_TUTORIAL("relocalize.edit", "relocalize", "Change a text", "Edit, remove and keep tokens, and compare languages.")
{
    begin(t);
    open_all(t, "Open the practice files", "In this tutorial you change a few French texts. The files you had open "
                                           "come back afterwards.");
    file_step(t, "Pick a token", "Click PRACTICE_WELCOME. The right side shows everything about it.")
        .open("relocalize.show", CLEAR)
        .target("relocalize.token.PRACTICE_WELCOME")
        .missing("PRACTICE_WELCOME is a row in the table. Click All above the table if it is hidden.")
        .action("Click PRACTICE_WELCOME.")
        .on_click()
        .press("relocalize.token.PRACTICE_WELCOME");
    file_step(t, "Change the text",
              "Type in the french box. The table updates as you type, and the row gets the status Edited. To undo the "
              "change, type the old text again.")
        .open("relocalize.show", CLEAR ";token=PRACTICE_WELCOME")
        .target("relocalize.text")
        .missing("The french box is on the right, under the english box. A token must be selected.")
        .action("Change the French text.")
        .on_edit()
        .type("relocalize.text", "Bienvenue dans la cour des caisses");
    file_step(t, "Leave the codes alone",
              "This text contains %use%. The game replaces it with the key the player uses. Keep such codes exactly as "
              "they are in the English text.")
        .open("relocalize.show", CLEAR ";token=PRACTICE_OPEN_CRATE")
        .target("relocalize.reference_text")
        .missing("The english box is on the right, under the token name. A token must be selected.");
    file_step(t, "See the other languages",
              "OTHER LANGUAGES shows the same token in every other language that is open. This helps when the English "
              "text is unclear.")
        .open("relocalize.show", CLEAR ";token=PRACTICE_OPEN_CRATE")
        .target("relocalize.other_languages")
        .missing("OTHER LANGUAGES is at the bottom of the right side. It needs a third language.");
    file_step(t, "Remove a token",
              "PRACTICE_OLD_HINT is no longer in English. Remove from french leaves it out of the new file. The file "
              "you opened keeps it.")
        .open("relocalize.show", CLEAR ";token=PRACTICE_OLD_HINT")
        .target("relocalize.small.remove")
        .missing("Remove from french is at the top of the right side, beside TOKEN.")
        .action("Click Remove from french.")
        .on_state("relocalize.removed")
        .press("relocalize.small.remove");
    file_step(t, "Keep it after all", "The button now says Keep in french. Click it to restore the token.")
        .open("relocalize.show", CLEAR ";token=PRACTICE_OLD_HINT")
        .target("relocalize.small.keep")
        .missing("Keep in french is at the top of the right side, after you removed a token.")
        .action("Click Keep in french.")
        .on_click()
        .press("relocalize.small.keep");
    file_step(t, "Find your changes", "Edited shows only the rows you changed. Review them before you write the file.")
        .open("relocalize.show", CLEAR)
        .target("relocalize.chip.Edited")
        .missing("Edited is in the row of buttons above the table.")
        .action("Click Edited.")
        .on_click()
        .press("relocalize.chip.Edited");
    file_step(t, "Edits are not saved yet",
              "Your edits are not on disk until you click Write output. If you close RUT before that, they are lost.")
        .open("relocalize.show", CLEAR)
        .target("relocalize.footer")
        .missing("The bar is at the very bottom of ReLocalize.");
}

// --------------------------------------------------------------------------------------------------------- conflicts
RSR_TUTORIAL("relocalize.conflicts", "relocalize", "Settle a conflict",
             "Choose which text is used when 2 files disagree.")
{
    begin(t);
    open_all(t, "Open the practice files",
             "The practice mod has its own French text for PRACTICE_QUIT, and the game's file has a different one. "
             "That is a conflict.");
    file_step(t, "Find it", "Conflicts shows only the tokens where files disagree.")
        .open("relocalize.show", CLEAR ";language=french")
        .target("relocalize.chip.Conflicts")
        .missing("Conflicts is in the row of buttons above the table.")
        .action("Click Conflicts.")
        .on_click()
        .press("relocalize.chip.Conflicts");
    file_step(t, "Open it", "Click PRACTICE_QUIT.")
        .open("relocalize.show", "filter=conflict;query=")
        .target("relocalize.token.PRACTICE_QUIT")
        .missing("PRACTICE_QUIT is a row in the table. Click All above the table if it is hidden.")
        .action("Click PRACTICE_QUIT.")
        .on_click()
        .press("relocalize.token.PRACTICE_QUIT");
#define QUIT CLEAR ";token=PRACTICE_QUIT"
    file_step(t, "The 2 texts",
              "Each box is the text from 1 file, with the file name and line number under it. The marked box is the "
              "text that is used now.")
        .open("relocalize.show", QUIT)
        .target("relocalize.candidate.addon_french.txt")
        .missing("The boxes are on the right, under CONFLICT IN 2 SOURCES.");
    file_step(t, "Pick a text yourself", "Click the text from practice_french.txt to keep the game's own wording.")
        .open("relocalize.show", QUIT)
        .target("relocalize.candidate.practice_french.txt")
        .missing("The boxes are on the right, under CONFLICT IN 2 SOURCES.")
        .action("Click the text from practice_french.txt.")
        .on_state("relocalize.picked")
        .press("relocalize.candidate.practice_french.txt");
    file_step(t, "Or set a rule: Last wins",
              "The rule applies to every conflict you did not settle by hand. Last wins uses the file that is lowest "
              "in the SOURCES list. This is common for mods, which are added after the game.")
        .open("relocalize.show", QUIT)
        .target("relocalize.prefer.last")
        .missing("Last wins is on the right, beside CONFLICT IN 2 SOURCES.");
    file_step(t, "First wins", "First wins uses the file that is highest in the list. Changing the rule also clears your "
                               "own pick for this token.")
        .open("relocalize.show", QUIT)
        .target("relocalize.prefer.first")
        .missing("First wins is on the right, beside CONFLICT IN 2 SOURCES.")
        .action("Click First wins.")
        .on_state("relocalize.first_wins")
        .press("relocalize.prefer.first");
    file_step(t, "Or write a new text",
              "You can also type your own text in the french box. It is used instead of both.")
        .open("relocalize.show", QUIT)
        .target("relocalize.text")
        .missing("The french box is on the right, under the english box. A token must be selected.");
#undef QUIT
}

// --------------------------------------------------------------------------------------------------------- checks
RSR_TUTORIAL("relocalize.checks", "relocalize", "Check scripts and fonts",
             "Find tokens that have no text, and characters that a font cannot draw.")
{
    begin(t);
    open_all(t, "Open the practice files", "They come with a small script and a small font to check against.");
    file_step(t, "Give it scripts to read",
              "Add beside SCAN FOR REFERENCES takes a script, a menu file or a folder of them. ReLocalize looks for token "
              "names in quotes that start with #.")
        .target("relocalize.small.scan")
        .missing("Add is at the right of SCAN FOR REFERENCES on the left.")
        .action("Look, then click Next.");
    file_step(t, "What it found",
              "The row shows the folder and how many references were found. Right click it and choose Remove to stop "
              "using it.")
        .target("relocalize.path.scan")
        .missing("The practice folder is on the left, under SCAN FOR REFERENCES.");
    file_step(t, "A token without a text",
              "The script asks for PRACTICE_CREDITS, but no language has it. Add it to your files, or correct the name "
              "in the script.")
        .open("relocalize.show", "filter=unresolved;query=")
        .target("relocalize.token.PRACTICE_CREDITS")
        .missing("PRACTICE_CREDITS is a row in the table when Unresolved is on.")
        .action("Click PRACTICE_CREDITS.")
        .on_click()
        .press("relocalize.token.PRACTICE_CREDITS");
    file_step(t, "Give it a font",
              "Add beside FONTS takes a .ttf or .otf file, or a font that RUT exported from a game. ReLocalize then "
              "checks whether the font has every character.")
        .target("relocalize.small.font")
        .missing("Add is at the right of FONTS on the left.")
        .action("Look, then click Next.");
    file_step(t, "What the font contains",
              "The number shows how many characters the font can draw. RUT calls them codepoints. This practice font "
              "has no shapes, only a list of characters. A real font is checked in the same way.")
        .target("relocalize.path.practice_font.json")
        .missing("practice_font.json is on the left, under FONTS.");
    file_step(t, "A character the font lacks",
              "GLYPHS shows the characters of this token that the font lacks. Hover over one to see its name. Players "
              "would see a gap or an empty box there.")
        .open("relocalize.show", CLEAR ";token=PRACTICE_HEART_CRATE")
        .target("relocalize.glyphs")
        .missing("GLYPHS is on the right, under the texts. A token must be selected.");
    file_step(t, "When nothing is missing",
              "This token uses only characters the font has, so GLYPHS says that every character is in the font.")
        .open("relocalize.show", CLEAR ";token=PRACTICE_PLAY")
        .target("relocalize.glyphs")
        .missing("GLYPHS is on the right, under the texts. A token must be selected.");
}

// --------------------------------------------------------------------------------------------------------- issues
RSR_TUTORIAL("relocalize.issues", "relocalize", "Issues, Output and Log",
             "Use the list of problems, and find out what went wrong.")
{
    begin(t);
    open_all(t, "Open the practice files", "They contain a few problems on purpose.");
    file_step(t, "The Issues tab", "Issues lists every problem in every language, not only in the language you are "
                                   "working on.")
        .open("relocalize.show", "tab=1")
        .target("relocalize.tab.issues")
        .missing("Issues is the first tab at the bottom of ReLocalize.")
        .action("Click Issues.")
        .on_click()
        .press("relocalize.tab.issues");
    file_step(t, "Read a line",
              "The first word is the kind of problem. Next comes the language, or all when every language has it. The "
              "rest names the token, file and line.")
        .open("relocalize.show", "tab=0")
        .target("relocalize.issues")
        .missing("The list is at the bottom of ReLocalize.");
    file_step(t, "Jump to it",
              "Show takes you to the problem. It switches the language, filters the table and selects the token.")
        .open("relocalize.show", "tab=0")
        .target("relocalize.show_issue.conflict.french")
        .missing("Show is at the right end of a line in Issues. Scroll the list to find the conflict line.")
        .action("Click Show on the conflict line.")
        .on_click()
        .press("relocalize.show_issue.conflict.french");
    file_step(t, "A duplicate",
              "PRACTICE_SCORE is in the French file twice, on 2 lines. The later line is used. Duplicates have no button "
              "above the table, so look for them here.")
        .open("relocalize.show", CLEAR ";tab=0")
        .target("relocalize.show_issue.duplicate.french")
        .missing("Show is at the right end of a line in Issues. Scroll the list to find the duplicate line.")
        .action("Click Show on the duplicate line.")
        .on_click()
        .press("relocalize.show_issue.duplicate.french");
    file_step(t, "The Output tab",
              "Output lists the files you wrote since RUT started. It also says whether a file is installable, which "
              "means that the game can use it as it is.")
        .open("relocalize.show", CLEAR ";tab=0")
        .target("relocalize.tab.output")
        .missing("Output is the second tab at the bottom of ReLocalize.")
        .action("Click Output.")
        .on_click()
        .press("relocalize.tab.output");
    file_step(t, "The Log tab",
              "Log shows everything ReLocalize did, with warnings and errors. Look here first when a file does not "
              "load or a new file is not written.")
        .target("relocalize.tab.log")
        .missing("Log is the third tab at the bottom of ReLocalize.")
        .action("Click Log.")
        .on_click()
        .press("relocalize.tab.log");
}

// --------------------------------------------------------------------------------------------------------- write
RSR_TUTORIAL("relocalize.write", "relocalize", "Write a new file", "Choose the name, then use Merge or Write output.")
{
    begin(t);
    open_all(t, "Open the practice files",
             "Everything you write in this tutorial goes to a practice folder, not to your game.");
    file_step(t, "Name the new file",
              "You can type another name here. It must be a file that does not exist yet, because ReLocalize never "
              "overwrites a file.")
        .target("relocalize.out")
        .missing("New file is at the right end of the top bar.")
        .action("Look at the path, then click Next.");
    file_step(t, "Or choose it in a file window", "This button opens a window where you pick a folder and type a name.")
        .target("relocalize.out_pick")
        .missing("The button is at the right end of the New file box.");
    file_step(t, "Merge",
              "Merge combines all French files into 1 new file. It uses your conflict picks, but not the texts you "
              "typed. Use it to combine a game file and a mod.")
        .target("relocalize.merge")
        .missing("Merge is in the top bar, right of Check.")
        .action("Look, then click Next. You decide when to use it.");
    file_step(t, "Make an edit first", "Write output needs an edit or a conflict pick. Make a small change to this text.")
        .open("relocalize.show", CLEAR ";token=PRACTICE_EMPTY_CRATE")
        .target("relocalize.text")
        .missing("The french box is on the right, under the english box. A token must be selected.")
        .action("Change the French text.")
        .on_state("relocalize.changed")
        .type("relocalize.text", "Rien dans cette caisse");
    file_step(t, "Write output",
              "Write output does the same as Merge and includes your edits. In this tutorial the file goes to the "
              "practice folder, so it is safe to click.")
        .target("relocalize.write")
        .missing("Write output is at the right end of the top bar.")
        .action("Click Write output.")
        .on_state("relocalize.written");
    file_step(t, "Look at the result",
              "The new file keeps the layout of the original, so the game reads it in the same way. The path is shown "
              "here.")
        .open("relocalize.show", "tab=1")
        .target("relocalize.issues")
        .missing("Output is a tab at the bottom of ReLocalize.")
        .path("relocalize/game");
    file_step(t, "Writing a second time",
              "Your edits stay in the table after writing, so you can continue. Give the next file a new name, because "
              "the first file already exists.")
        .target("relocalize.out")
        .missing("New file is at the right end of the top bar.")
        .action("Look, then click Next.");
    file_step(t, "Each language has its own file",
              "Only the language in the Language box is written. To write another one, switch the language and write "
              "again.")
        .target("relocalize.language_box")
        .missing("Language is in the top bar, right of Reference.");
}

// --------------------------------------------------------------------------------------------------------- exports
RSR_TUTORIAL("relocalize.exports", "relocalize", "Texts from Apex packages",
             "Work with LOCL exports, where tokens have codes instead of names.")
{
    begin(t);
    t.step("What LOCL is",
           "Apex keeps its texts inside .rpak packages, in a type of asset called LOCL. ReLocalize can load such a "
           "package, or a LOCL file that RUT exported. This tutorial uses 2 tiny practice exports, because a real "
           "package comes with the game.");
    t.step("Open the practice exports", "They have a few texts in English and French. The files you had open come back later.")
        .target("relocalize.sources")
        .missing("SOURCES is on the left of ReLocalize.")
        .action("Click Do it for me.")
        .path("relocalize/exports")
        .on_state("relocalize.locl_open")
        .request("relocalize.load_example", EXPORTS)
        .wait_state("relocalize.locl_open");
#define NEED .need("relocalize.locl_open", "This step needs the practice exports.")
    t.step("Codes instead of names",
           "The TOKEN column shows a code of 16 letters and digits. Apex stores only this code, not the name. The "
           "texts beside it show what it is for.")
        NEED.open("relocalize.show", CLEAR)
        .target("relocalize.table")
        .missing("The table is in the middle of ReLocalize.");
    t.step("Restore the names",
           "If you also load a language .txt file that has the names, ReLocalize matches them with the codes and shows "
           "the names.")
        NEED.target("relocalize.small.add")
        .missing("Add is at the right of the SOURCES title on the left.")
        .action("Look, then click Next.");
    t.step("The rest is the same", "Compare, search and edit as with any other file. This text has no French yet.")
        NEED.open("relocalize.show", CLEAR)
        .target("relocalize.token.3333cccc4444dddd")
        .missing("3333cccc4444dddd is a row in the table. Click All above the table if it is hidden.")
        .action("Click 3333cccc4444dddd.")
        .on_click()
        .press("relocalize.token.3333cccc4444dddd");
    t.step("What you can do with the result",
           "RUT can write the result as LOCL text, but it cannot yet pack that text back into a package. Output says "
           "not installable for such a file. Files made from .txt sources do not have this limit.")
        NEED.target("relocalize.tab.output")
        .missing("Output is the second tab at the bottom of ReLocalize.");
#undef NEED
}
} // namespace
