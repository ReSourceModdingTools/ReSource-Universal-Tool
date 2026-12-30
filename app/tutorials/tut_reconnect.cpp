// ReConnect tutorials. Contract: research/tutorials/API.md. Target ids live in modules/ReInterface/prompts/prompts_ui.inl.
// Example files are original text files shipped in app/tutorials/examples/reconnect.
#include "foundation/ui_tutorial.hpp"

namespace
{
constexpr const char *kNeedItems = "This step needs the practice document with its interactables open.";
constexpr const char *kNeedHold = "Turn on Hold first, on the Prompts tab.";
constexpr const char *kNeedSpawn = "Set Source to Spawn model on the Placement tab first.";
constexpr const char *kPane = "It is in the panel on the right of the Stage view.";
constexpr const char *kPreview = "It is in the strip directly under the black preview.";
constexpr const char *kBar = "It is in the bar at the top of ReConnect.";
constexpr const char *kList = "The list is on the left side.";
constexpr const char *kChecks = "The checks are under the Event log in the Stage view.";
constexpr const char *kPressCard = "It is in the Press card on the Prompts tab.";
constexpr const char *kHoldCard = "It is in the Hold card on the Prompts tab.";
constexpr const char *kWhoTab = "It is on the Who can use tab.";
constexpr const char *kPlaceTab = "It is on the Placement tab.";
constexpr const char *kOpenAction = "Click Open and choose the file below.";
constexpr const char *kExample = "reconnect/example_interactables.rutinteract.json";

RSR_TUTORIAL_LESSON("reconnect.practice_items", "Open the practice document")
{
    t.step("Open the practice document",
           "These steps use a practice document made for this tutorial, so your own files stay untouched. A document "
           "is the file ReConnect saves your work in.")
        .open("reconnect.show_view", "stage")
        .target("reconnect.open")
        .action(kOpenAction)
        .path(kExample)
        .on_state("reconnect.practice_items")
        .request("reconnect.load_example", kExample)
        .missing(kBar);
}

// ---------------------------------------------------------------------------------------------------- basics
RSR_TUTORIAL("reconnect.basics", "reconnect", "ReConnect basics",
             "What an interactable is and what each part of the screen is for.")
{
    t.examples("reconnect");
    t.unsaved("reconnect.unsaved");

    t.step("What an interactable is",
           "An interactable is an object in a map that a player can use, such as a door, a switch or a console. When "
           "the player walks up to it, a short text shows a key and what it does. Pressing that key makes something "
           "happen. The text is called the prompt.");
    t.step("What ReConnect makes",
           "Here you write the prompt, choose the key press and choose what happens. ReConnect then writes the script "
           "files for you. A script is a text file with instructions the game runs. The result is a mod for Apex "
           "Season 3, which is a folder of added files that the game loads.");
    t.step("Open the practice document",
           "A document holds all the interactables of 1 mod. Its file name ends in .rutinteract.json. Opening the "
           "practice document does not change your own files.")
        .open("reconnect.show_view", "stage")
        .target("reconnect.open")
        .action(kOpenAction)
        .path(kExample)
        .on_state("reconnect.practice_items")
        .request("reconnect.load_example", kExample)
        .missing(kBar);
    t.step("The list",
           "Every interactable in the document has a row here. The small text under each name shows which key presses "
           "are turned on: Press, Hold or Alternate. The rest of the screen always shows the selected interactable.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.list")
        .missing(kList);
    t.step("Select another interactable", "Click a row to load its settings and its preview.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.list")
        .action("Click Example console in the list.")
        .on_state("reconnect.other_item")
        .press("reconnect.item.example_console")
        .missing(kList);
    t.step("The preview",
           "The black area shows the prompt as the player would see it, drawn with the game's own screen layout. That "
           "layout is read from your game files. If no game folder is set in Settings, a message appears here instead, "
           "and the rest of this tutorial still works.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "stage")
        .target("reconnect.stage")
        .missing("The preview is in the middle, at the top.");
    t.step("The preview controls",
           "Use these to try the interactable without starting the game: a use key, an alternate key and how far away "
           "the player stands. A separate tutorial covers them.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "stage")
        .target("reconnect.preview.controls")
        .missing(kPreview);
    t.step("The settings panel",
           "All settings of the selected interactable are here, on 3 tabs. Prompts sets what the player reads and what "
           "happens. Who can use sets who, how close and how often. Placement sets which object it belongs to.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "stage")
        .target("reconnect.settings")
        .missing("The settings panel is on the right in the Stage view.");
    t.step("Look at Who can use", "Switching tabs changes nothing in your document.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.tab.who")
        .action("Click Who can use.")
        .on_state("reconnect.pane_who")
        .press("reconnect.tab.who")
        .missing(kPane);
    t.step("Go back to Prompts", "You will use this tab the most.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "stage")
        .target("reconnect.tab.prompts")
        .action("Click Prompts.")
        .on_state("reconnect.pane_prompts")
        .press("reconnect.tab.prompts")
        .missing(kPane);
    t.step("The generated scripts",
           "This is the text ReConnect writes for you. It updates shortly after each change. You never have to edit "
           "it, but you can read it or copy a part.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.scripts")
        .missing("The scripts are under the preview in the Stage view, and on the right in the Flow view.");
    t.step("Event log and checks",
           "Event log lists what you did and what happened in the preview, newest first. The lines below it are the "
           "checks. ReConnect tests your work after every change and reports any problems there.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.log")
        .focus("reconnect.checks")
        .missing("The event log is at the bottom, to the left of the settings panel.");
    t.step("2 views of the same work",
           "Stage shows a large preview with the settings beside it. Flow shows each key press as a row of connected "
           "boxes. Both edit the same document, so use the one you prefer.")
        .need("reconnect.practice_items", kNeedItems)
        .target("kit.segmented.##interact-view")
        .missing(kBar);
    t.step("The top bar",
           "The first field is the mod name, and the second limits the mod to 1 map. The buttons beside them create, "
           "open and save documents. Validate, Install to game and Export mod are on the right.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.bar")
        .missing("It is the strip at the top of ReConnect.");
    t.step("Basics done",
           "Next, make an interactable from scratch. When a tutorial ends, the practice document closes and the saved "
           "document you had open before comes back.");
}

// ---------------------------------------------------------------------------------------------------- first item
RSR_TUTORIAL("reconnect.first", "reconnect", "Make your first interactable",
             "Start with an empty document and build a working switch.")
{
    t.examples("reconnect");
    t.unsaved("reconnect.unsaved");

    t.step("New starts an empty document",
           "For your own mods, click New. It replaces the open document without asking, so save first. For practice, "
           "you will open a prepared empty document instead.")
        .open("reconnect.show_view", "stage")
        .target("reconnect.new")
        .missing(kBar);
    t.step("Open the empty practice document", "It has a mod name but no interactables yet.")
        .target("reconnect.open")
        .action(kOpenAction)
        .path("reconnect/blank.rutinteract.json")
        .on_state("reconnect.practice_empty")
        .request("reconnect.load_example", "reconnect/blank.rutinteract.json")
        .missing(kBar);
    t.step("Add an interactable",
           "The New button above the list adds 1 interactable. If one is already selected, the new one starts as a "
           "copy of it. The list is empty now, so you get a blank one.")
        .need("reconnect.practice_open", "Open the empty practice document first. Back returns to that step.")
        .target("reconnect.new_item")
        .action("Click New above the list.")
        .on_state("reconnect.practice_items")
        .press("reconnect.new_item")
        .missing("It is in the Interactables heading on the left, once a document is open.");
    t.step("Turn on Press",
           "There are 3 ways to use an object. Press is a quick tap of the use key, E on a keyboard. Hold means "
           "keeping that key down for a while. Alternate is a second key, X on a keyboard. In a blank interactable, "
           "all 3 are off.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.press.on")
        .focus("reconnect.press.card")
        .action("Tick the box beside Press.")
        .on_state("reconnect.press_on")
        .set_bool("reconnect.press.on", true)
        .missing("It is at the top of the Prompts tab.");
    t.step("Write the prompt",
           "This is the text the player reads. Write %use% where the key should appear, and the game shows the "
           "player's own key there. The grey Sample Text is only a hint. An empty prompt is an error.")
        .need("reconnect.press_on", "Turn on Press first, on the Prompts tab.")
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.press.prompt")
        .focus("reconnect.stage")
        .action("Type: Press %use% to test the switch")
        .on_edit()
        .type("reconnect.press.prompt", "Press %use% to test the switch")
        .missing("It appears in the Press card once the Press box is ticked.");
    t.step("Add an action",
           "An action is 1 thing that happens when the key is used. You can add several, and they run from top to "
           "bottom. Without an action, the prompt appears but using the object does nothing.")
        .need("reconnect.press_on", "Turn on Press first, on the Prompts tab.")
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.press.add_action")
        .action("Click Add action.")
        .on_click()
        .press("reconnect.press.add_action")
        .missing("It is at the bottom of the Press card.");
    t.step("Choose what it does",
           "A new action starts as Play sound. Open the list to see all 9 kinds. Show message displays a text on the "
           "player's screen and is the easiest kind to test.")
        .need("reconnect.press_action", "Add an action to Press first.")
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.press.action_type")
        .action("Choose Show message.")
        .on_state("reconnect.press_message")
        .set_int("reconnect.press.action_type", 7)
        .missing(kPressCard);
    t.step("Write the message",
           "The field beside the kind holds its value. What to enter depends on the kind, and the grey hint in an "
           "empty field shows the format.")
        .need("reconnect.press_action", "Add an action to Press first.")
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.press.action_value")
        .action("Type: The switch works")
        .on_edit()
        .type("reconnect.press.action_value", "The switch works")
        .missing(kPressCard);
    t.step("Say which object it is",
           "The interactable must know which object it belongs to. Every object placed in a map is called an entity "
           "here. An entity can have a script name, a label that scripts use to find it. You set that name in the map "
           "editor.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.tab.placement")
        .action("Click Placement.")
        .on_state("reconnect.pane_placement")
        .press("reconnect.tab.placement")
        .missing(kPane);
    t.step("Enter the script name",
           "The mod sets up every entity in the map that has exactly this script name. Spaces and quotes are not allowed.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "placement")
        .target("reconnect.script_name")
        .action("Type: example_switch")
        .on_edit()
        .type("reconnect.script_name", "example_switch")
        .missing("It is on the Placement tab while Source is Map entity.");
    t.step("Give it a clear name",
           "Name is only for you. It is the title in the list and on the script tab. Script id, below it, names the "
           "generated file. It must start with a lowercase letter, use only a-z, 0-9 and _, and be different for every "
           "interactable.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "placement")
        .target("reconnect.name")
        .focus("reconnect.script_id")
        .action("Type: My switch")
        .on_edit()
        .type("reconnect.name", "My switch")
        .missing("It is at the top of the Placement tab.");
    t.step("Try it",
           "This button acts like the use key. After a click, the Event log shows a Press line with your message. If "
           "your game files are available, the preview also shows the message itself.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "stage")
        .target("reconnect.preview.use")
        .focus("reconnect.log")
        .focus("reconnect.stage")
        .action("Click the E button under the preview.")
        .on_state("reconnect.press_ran")
        .request("reconnect.preview_press")
        .missing(kPreview);
    t.step("Read the checks",
           "Red lines are errors, which must be fixed before the mod can be made. Orange lines are warnings. When no "
           "red line is left, the scripts beside the log are ready.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.checks")
        .focus("reconnect.scripts")
        .missing(kChecks);
    t.step("You made an interactable",
           "It has an object, a prompt and an action, which is all an interactable needs. The other tutorials add "
           "hold, alternate and rules, and show how to save and export.");
}

// ---------------------------------------------------------------------------------------------------- prompts, actions
RSR_TUTORIAL("reconnect.prompts", "reconnect", "Prompts, hold and actions",
             "Every field of Press, Hold and Alternate, and all 9 kinds of action.")
{
    t.examples("reconnect");
    t.unsaved("reconnect.unsaved");

    t.step("Open the practice document", "Its first interactable is a switch with only Press turned on.")
        .open("reconnect.show_view", "stage")
        .target("reconnect.open")
        .action(kOpenAction)
        .path(kExample)
        .on_state("reconnect.practice_items")
        .request("reconnect.load_example", kExample)
        .missing(kBar);
    t.step("Turn on Hold",
           "With Hold, the player keeps the key down while a bar fills. Use it for things that should take effort or "
           "should not happen by accident. Press and Hold can both be on and share the same key.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.hold.on")
        .focus("reconnect.hold.card")
        .action("Tick the box beside Hold.")
        .on_state("reconnect.hold_on")
        .set_bool("reconnect.hold.on", true)
        .missing("The Hold card is under the Press card on the Prompts tab.");
    t.step("Write the hold prompt", "In a hold prompt, write %use_long% where the key should appear.")
        .need("reconnect.hold_on", kNeedHold)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.hold.prompt")
        .action("Type: Hold %use_long% to reset")
        .on_edit()
        .type("reconnect.hold.prompt", "Hold %use_long% to reset")
        .missing(kHoldCard);
    t.step("While holding", "This text replaces the prompt while the bar fills.")
        .need("reconnect.hold_on", kNeedHold)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.hold.busy")
        .action("Type: Resetting")
        .on_edit()
        .type("reconnect.hold.busy", "Resetting")
        .missing(kHoldCard);
    t.step("Seconds",
           "This sets how long the key must be held. In a blank interactable it starts at 0, so always enter a time.")
        .need("reconnect.hold_on", kNeedHold)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.hold.seconds")
        .action("Enter 2.")
        .on_edit()
        .set_float("reconnect.hold.seconds", 2.0f)
        .missing(kHoldCard);
    t.step("Tap window",
           "Press and Hold share a key, so the game must tell them apart. Releasing the key within this many seconds "
           "counts as a Press. Releasing it later cancels the hold. The value must be shorter than Seconds, and 0.3 is "
           "normal.")
        .need("reconnect.hold_on", kNeedHold)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.hold.tap_window")
        .missing(kHoldCard);
    t.step("Lock movement",
           "This stops the player from walking during the hold. Use it when waiting should put the player at risk.")
        .need("reconnect.hold_on", kNeedHold)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.hold.lock_movement")
        .action("Tick Lock movement.")
        .on_edit()
        .set_bool("reconnect.hold.lock_movement", true)
        .missing(kHoldCard);
    t.step("Holster weapon", "This puts the player's weapon away during the hold.")
        .need("reconnect.hold_on", kNeedHold)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.hold.holster")
        .missing(kHoldCard);
    t.step("One player only", "This makes the hold exclusive. While 1 player holds, others cannot use the object.")
        .need("reconnect.hold_on", kNeedHold)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.hold.exclusive")
        .missing(kHoldCard);
    t.step("Hold sounds",
           "Loop sound plays during the hold, and Finish sound plays when it completes. Both take a sound alias, the "
           "name the game uses for a sound. Leave them empty for silence. The preview does not play sounds.")
        .need("reconnect.hold_on", kNeedHold)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.hold.loop_sound")
        .focus("reconnect.hold.finish_sound")
        .missing(kHoldCard);
    t.step("Give the hold an action", "These actions run only when the hold completes.")
        .need("reconnect.hold_on", kNeedHold)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.hold.add_action")
        .action("Click Add action in the Hold card.")
        .on_click()
        .press("reconnect.hold.add_action")
        .missing(kHoldCard);
    t.step("Choose Move object",
           "Open the list and look through the kinds. The next 4 steps explain what each one does and what to write in "
           "the field beside it.")
        .need("reconnect.hold_action", "Add an action to Hold first.")
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.hold.action_type")
        .focus("reconnect.hold.action_value")
        .action("Choose Move object.")
        .on_state("reconnect.hold_move")
        .set_int("reconnect.hold.action_type", 4)
        .missing(kHoldCard);
    t.step("Doors and messages",
           "Open or close door takes toggle, open, close, lock or unlock. Toggle opens a closed door and closes an "
           "open one. To control another door, add a colon and its script name, for example open:example_door. Show "
           "message takes the text to show.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.hold.card")
        .missing("The Hold card is on the Prompts tab.");
    t.step("Sound, effect and animation",
           "Play sound takes a sound alias. Play effect takes a particle asset, the name of a visual effect such as "
           "smoke or sparks. Play animation takes a sequence, the name of an animation made for the object's model. "
           "None of these names may contain spaces.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.hold.card")
        .missing("The Hold card is on the Prompts tab.");
    t.step("Move object and Deploy zipline",
           "Move object takes a distance as x,y,z in map units, then a semicolon and the time in seconds. For example, "
           "0,0,64; 2 raises the object by 64 in 2 seconds, and each use adds the distance again. Deploy zipline takes "
           "a start point and an end point, separated by a semicolon. Add seconds to build it slowly.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.hold.card")
        .missing("The Hold card is on the Prompts tab.");
    t.step("Spawn loot and Run function",
           "Spawn loot takes a loot ref, the game's name for an item players can pick up. The item appears on top of "
           "the object unless you add a semicolon and an x,y,z offset. Run function takes the name of a script "
           "function, a named set of instructions. The function receives the object and the player.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.hold.card")
        .missing("The Hold card is on the Prompts tab.");
    t.step("Fill in the value",
           "Now give your action a value. The small button with the cross beside an action removes it.")
        .need("reconnect.hold_action", "Add an action to Hold first.")
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.hold.action_value")
        .action("Type: 0,0,64; 2")
        .on_edit()
        .type("reconnect.hold.action_value", "0,0,64; 2")
        .missing(kHoldCard);
    t.step("Turn on Alternate",
           "Alternate uses a second key, X on a keyboard. Use it to offer an extra choice on the same object. It has "
           "its own prompt and actions, just like Press.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.alt.on")
        .focus("reconnect.alt.card")
        .action("Tick the box beside Alternate.")
        .on_state("reconnect.alt_on")
        .set_bool("reconnect.alt.on", true)
        .missing("The Alternate card is the last one on the Prompts tab.");
    t.step("Write the alternate prompt",
           "In this prompt, write %use_alt% where the key should appear. When several key presses are on, the player "
           "sees their prompts one below the other.")
        .need("reconnect.alt_on", "Turn on Alternate first, on the Prompts tab.")
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.alt.prompt")
        .focus("reconnect.stage")
        .action("Type: Press %use_alt% to inspect")
        .on_edit()
        .type("reconnect.alt.prompt", "Press %use_alt% to inspect")
        .missing("It is in the Alternate card on the Prompts tab.");
    t.step("Texts that start with #",
           "A prompt that starts with # is a localization token, the name of a text the game already has. Your own "
           "texts do not need the #. ReConnect puts them in an English text file inside the mod.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.press.prompt")
        .missing(kPressCard);
}

// ---------------------------------------------------------------------------------------------------- preview
RSR_TUTORIAL("reconnect.preview", "reconnect", "Try it in the preview",
             "Press, hold, cancel and walk away without starting the game.")
{
    t.examples("reconnect");
    t.unsaved("reconnect.unsaved");

    t.step("Open the practice document", "Its second interactable, Example console, has both Press and Hold turned on.")
        .open("reconnect.show_view", "stage")
        .target("reconnect.open")
        .action(kOpenAction)
        .path(kExample)
        .on_state("reconnect.practice_items")
        .request("reconnect.load_example", kExample)
        .missing(kBar);
    t.step("Select Example console", "The preview always plays the selected interactable.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.list")
        .action("Click Example console.")
        .on_state("reconnect.other_item")
        .press("reconnect.item.example_console")
        .missing(kList);
    t.step("A quick press",
           "A short click counts as a Press. You can also use the E key on your keyboard while ReConnect is active "
           "and you are not typing in a field.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "stage")
        .target("reconnect.preview.use")
        .focus("reconnect.log")
        .focus("reconnect.stage")
        .action("Click the E button and let go at once.")
        .on_state("reconnect.press_ran")
        .request("reconnect.preview_press")
        .missing(kPreview);
    t.step("A full hold",
           "Keep the button down until the hold time has passed. The log then shows a Hold line with its actions. This "
           "interactable has a cooldown of 2 seconds and does not react right after a use, so wait a moment first.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "stage")
        .target("reconnect.preview.use")
        .focus("reconnect.log")
        .focus("reconnect.stage")
        .action("Hold the E button down for 2 seconds.")
        .on_state("reconnect.hold_ran")
        .wait(2.5f)
        .request("reconnect.preview_hold")
        .missing(kPreview);
    t.step("Cancel a hold",
           "Releasing the button too late for a Press but too early for a Hold cancels the hold. No action runs, and "
           "the log says cancelled. Moving far away during a hold also cancels it.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "stage")
        .target("reconnect.preview.use")
        .focus("reconnect.log")
        .action("Hold the E button for about 1 second, then let go.")
        .on_state("reconnect.hold_cancelled")
        .wait(2.5f)
        .request("reconnect.preview_hold")
        .wait(1.0f)
        .request("reconnect.preview_release")
        .missing(kPreview);
    t.step("Walk away",
           "Distance is how far the player stands from the object. Beyond the interactable's own limit, the prompt "
           "disappears and the key does nothing. For Example console, that limit is 96.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "stage")
        .target("reconnect.preview.distance")
        .focus("reconnect.stage")
        .action("Drag Distance above the limit.")
        .on_state("reconnect.out_of_range")
        .set_float("reconnect.preview.distance", 150.0f)
        .missing(kPreview);
    t.step("Come back", "Move close again so that the interactable can be used.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "stage")
        .target("reconnect.preview.distance")
        .focus("reconnect.stage")
        .action("Drag Distance back below the limit.")
        .on_state("reconnect.in_range")
        .set_float("reconnect.preview.distance", 40.0f)
        .missing(kPreview);
    t.step("Gamepad",
           "This shows the buttons a gamepad player would see: X for use and Y for alternate. It changes only the "
           "preview, not your mod. The note that appears says that tap and hold on a gamepad also depend on a setting "
           "each player has.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "stage")
        .target("reconnect.preview.gamepad")
        .focus("reconnect.stage")
        .focus("reconnect.preview.controls")
        .action("Click Gamepad.")
        .on_state("reconnect.gamepad")
        .press("reconnect.preview.gamepad")
        .missing(kPreview);
    t.step("Keyboard", "Switch back to show the keyboard keys.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "stage")
        .target("reconnect.preview.keyboard")
        .action("Click Keyboard.")
        .on_state("reconnect.keyboard")
        .press("reconnect.preview.keyboard")
        .missing(kPreview);
    t.step("Reset",
           "In the preview, an interactable marked Single use works only once, and a cooldown blocks it for a while. "
           "Reset clears both and empties the Event log. Your document is not changed.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "stage")
        .target("reconnect.preview.reset")
        .focus("reconnect.log")
        .action("Click Reset.")
        .on_click()
        .press("reconnect.preview.reset")
        .missing("It is at the right end of the strip under the preview.");
    t.step("What the preview cannot tell you",
           "The preview shows prompts, timing and messages. Doors, sounds, effects, animations, moves, loot, ziplines "
           "and functions are only named in the log, so test those in the game.");
}

// ---------------------------------------------------------------------------------------------------- who can use
RSR_TUTORIAL("reconnect.who", "reconnect", "Who can use it, and how often",
             "Limit an interactable by group, distance, angle and time.")
{
    t.examples("reconnect");
    t.unsaved("reconnect.unsaved");

    t.step("Open the practice document", "You will set rules for its first interactable.")
        .open("reconnect.show_view", "stage")
        .target("reconnect.open")
        .action(kOpenAction)
        .path(kExample)
        .on_state("reconnect.practice_items")
        .request("reconnect.load_example", kExample)
        .missing(kBar);
    t.step("Open Who can use", "These rules decide when the game lets a player use the object.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.tab.who")
        .action("Click Who can use.")
        .on_state("reconnect.pane_who")
        .press("reconnect.tab.who")
        .missing(kPane);
    t.step("Who",
           "This is the group of players allowed to use the object. The names are the game's own, and pilot is its "
           "word for a player character. Keep pilot unless you want to limit the object to its owner, to friendlies or "
           "to enemies. The preview does not test this.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "who")
        .target("reconnect.who")
        .missing(kWhoTab);
    t.step("Distance",
           "This is how close the player must be, in map units. 0 keeps the game's normal distance, for which the "
           "preview uses 80.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "who")
        .target("reconnect.distance")
        .action("Enter 120.")
        .on_edit()
        .set_float("reconnect.distance", 120.0f)
        .missing(kWhoTab);
    t.step("View angle",
           "This is how directly the player must look at the object, in degrees. 0 keeps the game's normal angle. The "
           "preview does not test this.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "who")
        .target("reconnect.view_angle")
        .action("Enter 45.")
        .on_edit()
        .set_float("reconnect.view_angle", 45.0f)
        .missing(kWhoTab);
    t.step("Priority",
           "This sets the game's use priority for the object: Low, Medium or High. It is meant for places where "
           "several usable objects are close together. Keep Low if you do not need it.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "who")
        .target("reconnect.priority")
        .missing(kWhoTab);
    t.step("Cooldown",
           "This is how many seconds the object cannot be used after each use. It stops players from triggering it "
           "repeatedly. 0 means no wait.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "who")
        .target("reconnect.cooldown")
        .action("Enter 3.")
        .on_edit()
        .set_float("reconnect.cooldown", 3.0f)
        .missing(kWhoTab);
    t.step("Single use", "The object stops working after its first use. When this is on, Cooldown has no effect.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "who")
        .target("reconnect.single_use")
        .action("Tick Single use.")
        .on_edit()
        .set_bool("reconnect.single_use", true)
        .missing(kWhoTab);
    t.step("Use it once", "Now test the rule.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "stage")
        .target("reconnect.preview.use")
        .focus("reconnect.log")
        .focus("reconnect.stage")
        .action("Click the E button.")
        .on_state("reconnect.press_ran")
        .request("reconnect.preview_press")
        .missing(kPreview);
    t.step("Now it is used up",
           "A second click does nothing, and the prompt is gone. Reset makes the object usable again in the preview.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "stage")
        .target("reconnect.preview.reset")
        .focus("reconnect.preview.use")
        .focus("reconnect.stage")
        .action("Click the E button again to see, then click Reset.")
        .on_click()
        .press("reconnect.preview.reset")
        .missing("It is at the right end of the strip under the preview.");
}

// ---------------------------------------------------------------------------------------------------- objects and list
RSR_TUTORIAL("reconnect.objects", "reconnect", "Objects, copies and map import",
             "Connect to map objects, spawn your own and manage the list.")
{
    t.examples("reconnect");
    t.unsaved("reconnect.unsaved");

    t.step("Open the practice document", "It has 2 interactables that belong to map entities.")
        .open("reconnect.show_view", "stage")
        .target("reconnect.open")
        .action(kOpenAction)
        .path(kExample)
        .on_state("reconnect.practice_items")
        .request("reconnect.load_example", kExample)
        .missing(kBar);
    t.step("Open Placement", "This tab sets which object the interactable belongs to.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.tab.placement")
        .action("Click Placement.")
        .on_state("reconnect.pane_placement")
        .press("reconnect.tab.placement")
        .missing(kPane);
    t.step("Map entity: Script name and Class",
           "With Source set to Map entity, the interactable uses an object that is already placed in the map. Script "
           "name is the label of that entity. Class is its type, and prop_dynamic is a model placed in the map. Both "
           "must match the map.")
        .need("reconnect.source_map", "Set Source to Map entity on the Placement tab to see these fields.")
        .open("reconnect.show_pane", "placement")
        .target("reconnect.script_name")
        .focus("reconnect.class")
        .missing("Both are on the Placement tab while Source is Map entity.");
    t.step("Pick in ReBuild",
           "ReBuild is the map editor, and this button is meant to copy the entity selected there. When ReConnect "
           "cannot see a selected entity, it switches to ReBuild and leaves a notice here. You can always type the "
           "script name by hand.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "placement")
        .target("reconnect.pick_in_rebuild")
        .missing(kPlaceTab);
    t.step("Change to Spawn model",
           "With Spawn model, the mod creates the object itself when the map loads. Use it to add something to a map "
           "you cannot edit.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "placement")
        .target("reconnect.source")
        .action("Open Source and choose Spawn model.")
        .on_state("reconnect.source_spawn")
        .set_int("reconnect.source", 0)
        .missing(kPlaceTab);
    t.step("Model",
           "The model is the object's 3D shape. Enter its path inside the game files, ending in .rmdl, the Season 3 "
           "model format. The path typed here is only an example. A real mod needs a model that exists in the game.")
        .need("reconnect.source_spawn", kNeedSpawn)
        .open("reconnect.show_pane", "placement")
        .target("reconnect.model")
        .action("Type: mdl/example/lever.rmdl")
        .on_edit()
        .type("reconnect.model", "mdl/example/lever.rmdl")
        .missing("It is on the Placement tab while Source is Spawn model.");
    t.step("Position and Angles",
           "Position is where the object stands in the map, as x, y and z. Angles is how it is turned, in degrees: "
           "pitch, yaw and roll. Yaw, the middle one, turns it left and right.")
        .need("reconnect.source_spawn", kNeedSpawn)
        .open("reconnect.show_pane", "placement")
        .target("reconnect.position")
        .focus("reconnect.angles")
        .missing("Both are on the Placement tab while Source is Spawn model.");
    t.step("Duplicate",
           "A copy keeps every setting but gets a new name and script id. If it belongs to a map entity, give the copy "
           "another script name, because 2 interactables cannot set up the same object.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.list")
        .action("Right-click a row and choose Duplicate.")
        .on_state("reconnect.item_added")
        .request("reconnect.duplicate_item")
        .missing(kList);
    t.step("Delete",
           "This removes the selected interactable from the document at once, without asking and with no undo. The "
           "saved file changes only when you save. You can also right-click a row and choose Delete.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "placement")
        .target("reconnect.delete_item")
        .focus("reconnect.list")
        .action("Click Delete interactable to remove the practice copy.")
        .on_state("reconnect.item_deleted")
        .missing("It is at the bottom of the Placement tab.");
    t.step("Import from map",
           "This reads a map file and adds an interactable for every entity that has both a script name and a model. "
           "It does not change the map. Fix red errors first, because nothing is added while the document has any.")
        .target("reconnect.import")
        .missing(kBar);
    t.step("Import the practice map",
           "You can import .bsp files, which are finished maps, and .ent files, which are plain text lists of "
           "entities. The practice file is an .ent. The file window does not list that type, so paste the full path. "
           "Do it for me shows the finished result instead.")
        .open("reconnect.load_example", kExample)
        .target("reconnect.import")
        .action("Click Import from map and paste the path below.")
        .path("reconnect/example_map.ent")
        .on_state("reconnect.idle_prompt")
        .request("reconnect.load_example", "reconnect/example_after_import.rutinteract.json")
        .missing(kBar);
    t.step("What was added",
           "The practice map has 3 entities. 2 became interactables, and the third was left out because it has no "
           "model. Each new one has Press turned on with a general game prompt but no action yet, so add an action to "
           "each.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.list")
        .missing(kList);
}

// ---------------------------------------------------------------------------------------------------- checks
RSR_TUTORIAL("reconnect.checks", "reconnect", "Find and fix problems",
             "Read every kind of message and repair a broken interactable.")
{
    t.examples("reconnect");
    t.unsaved("reconnect.unsaved");

    t.step("Open the broken document", "It has 1 interactable with 4 deliberate mistakes.")
        .open("reconnect.show_view", "stage")
        .target("reconnect.open")
        .action(kOpenAction)
        .path("reconnect/example_broken.rutinteract.json")
        .on_state("reconnect.practice_errors")
        .request("reconnect.load_example", "reconnect/example_broken.rutinteract.json")
        .missing(kBar);
    t.step("Red and orange",
           "A red line is an error. Until it is fixed, no scripts are made and nothing can be exported. An orange line "
           "is a warning. The mod can still be made, but check the cause. These lines cover the selected interactable "
           "and the document as a whole.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.checks")
        .focus("reconnect.scripts")
        .missing(kChecks);
    t.step("Validate finds the problems",
           "Validate runs the same checks for every interactable at once and writes the results to the Event log. "
           "Lines about an interactable give its name and the field. Validate changes nothing in your document.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.validate")
        .focus("reconnect.log")
        .action("Click Validate.")
        .on_state("reconnect.validated")
        .missing("It is on the right of the bar at the top of ReConnect.");
    t.step("Read a line",
           "Each line starts with Error or Warning, then the interactable's name, then the field. Here, Broken console "
           "with tap.text means the Prompt field of Press. In field names, tap is Press, hold is Hold and alt is "
           "Alternate. target is Script name, fov is View angle, and actions[0] is the first action, because counting "
           "starts at 0.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.log")
        .missing("The Event log is at the bottom of the Stage view.");
    t.step("Fix: Prompt text is empty",
           "Every key press that is turned on needs a prompt. Write one, or turn that key press off.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.press.prompt")
        .focus("reconnect.checks")
        .action("Type: Press %use% to read the screen")
        .on_edit()
        .type("reconnect.press.prompt", "Press %use% to read the screen")
        .missing(kPressCard);
    t.step("Fix: expected a sound alias",
           "A message with a kind of action and the word expected means that the action's value has the wrong format. "
           "Here the sound name contains a space, which is not allowed.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.press.action_value")
        .focus("reconnect.checks")
        .action("Type: example_sound")
        .on_edit()
        .type("reconnect.press.action_value", "example_sound")
        .missing(kPressCard);
    t.step("Fix: tapWindow must be shorter",
           "The tap window is longer than the hold itself, so the game could never tell a Press from a Hold.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "prompts")
        .target("reconnect.hold.tap_window")
        .focus("reconnect.hold.seconds")
        .focus("reconnect.checks")
        .action("Set Tap window to 0.3.")
        .on_edit()
        .set_float("reconnect.hold.tap_window", 0.3f)
        .missing(kHoldCard);
    t.step("Fix: Map items need the script name",
           "The interactable does not know which object it belongs to. Enter the entity's script name, or set Source "
           "to Spawn model.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_pane", "placement")
        .target("reconnect.script_name")
        .focus("reconnect.checks")
        .action("Type: example_console")
        .on_edit()
        .type("reconnect.script_name", "example_console")
        .missing("It is on the Placement tab while Source is Map entity.");
    t.step("No red lines left",
           "The checks run again shortly after each change. When the last error is fixed, the scripts come back. If a "
           "red line remains, read it and correct that field.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.checks")
        .focus("reconnect.scripts")
        .focus("reconnect.settings")
        .on_state("reconnect.error_free")
        .missing(kChecks);
    t.step("Other errors you may see",
           "\"Turn on at least 1 of tap, hold or alt\": tick a box on Prompts. \"Duplicate id\": change Script id. "
           "\"already sets up script name\": 2 interactables use the same object, so change or delete one. \"Mod id\": "
           "the mod name needs 4 or more characters, and only letters, dots and _ are allowed.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.log")
        .missing("The Event log is at the bottom of the Stage view.");
    t.step("Common warnings",
           "\"Prompt does not show the\" and a key name: add that key, such as %use%, to the text. \"No actions\": "
           "using the object will do nothing. \"The document has no items\": the list is empty.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.checks")
        .missing(kChecks);
    t.step("Warnings about APIs",
           "An API is a function the game offers to scripts. With a game folder set in Settings, ReConnect checks that "
           "every function it uses exists in that game. Without one it cannot check everything, and an orange line "
           "says so. \"pass --game\" in that line also means: set the game folder.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.checks")
        .missing(kChecks);
}

// ---------------------------------------------------------------------------------------------------- save and ship
RSR_TUTORIAL("reconnect.ship", "reconnect", "Save, export and install",
             "Name the mod, read its files, save your work and make the finished mod.")
{
    t.examples("reconnect");
    t.unsaved("reconnect.unsaved");

    t.step("Open the practice document", "It has no errors, so it is ready to become a mod.")
        .open("reconnect.show_view", "stage")
        .target("reconnect.open")
        .action(kOpenAction)
        .path(kExample)
        .on_state("reconnect.practice_items")
        .request("reconnect.load_example", kExample)
        .missing(kBar);
    t.step("Mod name",
           "This is the mod's id and the name of its folder. Use at least 4 characters, and only letters, dots and _, "
           "with no numbers or spaces. Choose a name that no other mod uses.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.mod_name")
        .action("Type: Practice.Interact")
        .on_edit()
        .type("reconnect.mod_name", "Practice.Interact")
        .missing("It is the first field in the bar at the top.");
    t.step("Every map, or 1 map",
           "Leave this field empty to run the mod on every map, or enter a map's name to run it only there. If the "
           "field is empty when you import a .bsp, Import from map fills it in.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.map_name")
        .missing("It is the second field in the bar at the top.");
    t.step("Look through the files",
           "Each tab is 1 file of the mod: a script for every interactable, a start script named Mod init, a list of "
           "scripts, the mod description and the texts. The path at the top of the text shows where the file goes.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.scripts")
        .action("Click another tab, for example mod.vdf.")
        .on_state("reconnect.other_script")
        .press("reconnect.script.mod.vdf")
        .missing("The tabs are under the preview in the Stage view.");
    t.step("Copy", "This copies the shown file to the clipboard, so you can paste it into a text editor or a message.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.copy_script")
        .missing("It is at the right end of the script tabs.");
    t.step("Save",
           "The word Unsaved in the bar means that some changes are not in your file yet. Save writes the document, "
           "here into the tutorial folder. For a new document, it first asks where to save. Ctrl+S does the same.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.save")
        .action("Click Save.")
        .on_state("reconnect.saved")
        .missing(kBar);
    t.step("Save is not Export",
           "The saved document is your work file. Keep it, because you open it again to make changes, and the mod is "
           "made from it. Do not edit the mod's script files by hand, since the next export replaces them.");
    t.step("Export mod",
           "This asks for a folder and writes the finished mod there, in a new folder with the mod's name. If "
           "ReConnect made a folder with that name there before, it is replaced. If something else made it, it is left "
           "alone and you get a message.")
        .need("reconnect.practice_items", kNeedItems)
        .target("kit.button.Export mod")
        .focus("reconnect.log")
        .action("Click Export mod and choose the folder that holds the file below.")
        .path("reconnect/out/readme.txt")
        .on_state("reconnect.exported")
        .missing("It is at the right end of the bar at the top.");
    t.step("Read the result",
           "The Event log lists every file that was written, with its full path. If the export stopped, the log shows "
           "the reasons as errors.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.log")
        .missing("The Event log is at the bottom of the Stage view.");
    t.step("Install to game",
           "For your own mod, this puts it straight into the mods folder of your game. If a game folder is set in "
           "Settings, it installs there at once without asking. If not, it asks for the folder. Do not click it now, "
           "or the practice mod ends up in your game.")
        .need("reconnect.practice_items", kNeedItems)
        .target("reconnect.install")
        .missing("It is on the right of the bar at the top.");
    t.step("After installing",
           "Installing again replaces only a mod that ReConnect made. A mod name that another mod uses is refused. If "
           "the log says the mod is disabled, turn it on in the game's mod menu. Then start the map, walk to the "
           "object and use it.");
    t.step("The whole process",
           "Make the interactable, fix the red lines, save, export or install, then test in the game. The practice "
           "document closes now, and the saved document you had open before comes back.");
}

// ---------------------------------------------------------------------------------------------------- flow view
RSR_TUTORIAL("reconnect.flow", "reconnect", "The Flow view", "See and edit each key press as a row of boxes.")
{
    t.examples("reconnect");
    t.unsaved("reconnect.unsaved");

    t.step("Open the practice document", "Flow shows the same document as Stage, arranged differently.")
        .open("reconnect.show_view", "stage")
        .target("reconnect.open")
        .action(kOpenAction)
        .path(kExample)
        .on_state("reconnect.practice_items")
        .request("reconnect.load_example", kExample)
        .missing(kBar);
    t.step("Switch to Flow", "Use Flow when an interactable has many actions and you want to see their order.")
        .need("reconnect.practice_items", kNeedItems)
        .target("kit.segmented.##interact-view")
        .action("Click Flow.")
        .on_state("reconnect.view_flow")
        .request("reconnect.show_view", "flow")
        .missing(kBar);
    t.step("Behaviour",
           "Press, Hold and Alternate have 1 row each. Read a row from left to right: the key, the prompt, then each "
           "action in the order it runs. Rows that are turned off look faded.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "flow")
        .target("reconnect.lanes")
        .missing("It fills the lower part of the Flow view.");
    t.step("Turn a row on", "The tick box at the start of a row turns that key press on or off.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "flow")
        .target("reconnect.hold.on")
        .focus("reconnect.lanes")
        .action("Tick the box in the Hold row.")
        .on_state("reconnect.hold_on")
        .set_bool("reconnect.hold.on", true)
        .missing("It is in the box named Hold, at the left of the second row.");
    t.step("The hold box",
           "The Hold row has an extra box. Its 2 numbers are the hold time and the tap window. Below them are the text "
           "shown while holding, Lock movement and Holster. One player only and the hold sounds are only in the Stage "
           "view.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "flow")
        .target("reconnect.hold.seconds")
        .focus("reconnect.hold.tap_window")
        .focus("reconnect.hold.busy")
        .focus("reconnect.hold.lock_movement")
        .focus("reconnect.hold.holster")
        .missing("It is in the Hold row, after the prompt.");
    t.step("Add an action", "Add puts a new action box at the end of the row.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "flow")
        .target("reconnect.press.add_action")
        .focus("reconnect.lanes")
        .action("Click Add in the Press row.")
        .on_click()
        .press("reconnect.press.add_action")
        .missing("It is at the end of the first row.");
    t.step("Change the action",
           "Click the title of a box to choose another kind of action. The field under it holds the value. The cross "
           "removes the box.")
        .need("reconnect.press_action", "Add an action to the Press row first.")
        .open("reconnect.show_view", "flow")
        .target("reconnect.press.action_type")
        .focus("reconnect.press.action_value")
        .action("Click the title of the last box and choose Show message.")
        .on_state("reconnect.press_message")
        .set_int("reconnect.press.action_type", 7)
        .missing("It is the last box in the Press row.");
    t.step("Fill in the value", "An empty message is an error, so enter a text.")
        .need("reconnect.press_action", "Add an action to the Press row first.")
        .open("reconnect.show_view", "flow")
        .target("reconnect.press.action_value")
        .action("Type: Second message")
        .on_edit()
        .type("reconnect.press.action_value", "Second message")
        .missing("It is in the last box of the Press row.");
    t.step("The other settings",
           "Who can use and Placement are beside the preview, with the same fields as in Stage. The Event log is under "
           "the list, and the scripts fill the right side.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "flow")
        .target("reconnect.settings")
        .focus("reconnect.log")
        .focus("reconnect.scripts")
        .missing("They are beside the preview in the Flow view.");
    t.step("Checks in Flow", "Errors and warnings appear at the right of the Behaviour heading.")
        .need("reconnect.practice_items", kNeedItems)
        .open("reconnect.show_view", "flow")
        .target("reconnect.checks")
        .missing("They are in the Behaviour heading.");
    t.step("Back to Stage", "You can switch views at any time without losing anything.")
        .need("reconnect.practice_items", kNeedItems)
        .target("kit.segmented.##interact-view")
        .action("Click Stage.")
        .on_state("reconnect.view_stage")
        .request("reconnect.show_view", "stage")
        .missing(kBar);
}
} // namespace
