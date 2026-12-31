// ReIgnite tutorials. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/reignite.
#include "formats/efct_edit.hpp"
#include "foundation/ui_tutorial.hpp"

#include <fstream>
#include <iterator>

#define FOUNTAIN "reignite/tutorial_fountain.json"
#define FOUNTAIN_RPAK "reignite/tutorial_fountain.rpak"
#define NEEDS_FIXING "reignite/tutorial_needs_fixing.json"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

// The example package holds the example effect, written by RUT's own RPak writer.
bool make_fountain_rpak(const std::filesystem::path &out, std::string &error)
{
    try
    {
        std::ifstream in(out.parent_path() / "tutorial_fountain.json", std::ios::binary);
        if (!in)
        {
            error = "The example effect tutorial_fountain.json is missing.";
            return false;
        }
        const std::string text{std::istreambuf_iterator<char>(in), {}};
        const auto effects = rsr::efct_edit::from_pack_json(text);
        rsr::efct_edit::save_rpak(effects, out);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
RSR_TUTORIAL_EXAMPLE(FOUNTAIN_RPAK, make_fountain_rpak);

// A step that works on an example or practice effect.
Step practice_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("reignite.practice", "This step works on the example effect.");
}
// A step about one operator field of the selected element.
Step field_step(Tutorial &t, const char *title, const char *body, const char *op, const char *field)
{
    return practice_step(t, title, body)
        .open("reignite.select_operator", op)
        .target(field)
        .focus("reignite.viewport")
        .missing("The settings of the operator are on the right after you select it. Open More settings if it is not in "
                 "view.");
}

RSR_TUTORIAL_LESSON("reignite.practice", "Open the example effect")
{
    t.step("Open the example effect",
           "This part uses a small fountain made for the tutorial. Your own effects are not changed.")
        .target("kit.header_menu.File")
        .action("Click Do it for me, or use Open JSON in this menu and pick the file below.")
        .missing("The File menu is at the top left of ReIgnite.")
        .path(FOUNTAIN)
        .on_state("reignite.practice")
        .request("reignite.load_example", FOUNTAIN);
}

// ================================================================================================= 1. first look
RSR_TUTORIAL("reignite.basics", "reignite", "Meet ReIgnite",
             "What a particle effect is, how to open one, and what each part of the screen does.")
{
    t.examples("reignite");
    t.unsaved("reignite.unsaved");

    t.step("What ReIgnite is for",
           "ReIgnite edits particle effects. A particle is usually 1 small picture, such as a spark or a puff of "
           "smoke. An effect draws many of them together to make fire, dust, water or magic.");

    t.step("How effects are stored",
           "The game keeps an effect as an asset, 1 item the game can load. Assets are bundled in "
           "a package, a file that ends in .rpak. ReIgnite can also save an effect as JSON, a text file that is easy "
           "to keep and share.");

    t.step("Open an effect",
           "The File menu opens effects from a package, from packages that are already loaded, or from JSON. This "
           "tutorial uses a small fountain made for it.")
        .target("kit.header_menu.File")
        .action("Click Do it for me, or use Open JSON in this menu and pick the file below.")
        .missing("The File menu is at the top left of ReIgnite.")
        .path(FOUNTAIN)
        .on_state("reignite.practice")
        .request("reignite.load_example", FOUNTAIN);

    practice_step(t, "The preview",
                  "The middle of the screen plays your effect. The bar at the bottom counts the particles "
                  "that are alive right now. The preview updates after every edit.")
        .target("reignite.viewport")
        .missing("The preview fills the middle of ReIgnite.");

    practice_step(t, "Preview notes",
                  "The example uses a made-up material name, so no loaded package has its picture. ReIgnite draws a "
                  "soft glow instead and counts that as a preview note in the bar at the bottom. The motion, size and "
                  "timing you see still come from the effect.")
        .target("reignite.status")
        .focus("reignite.viewport")
        .missing("The status bar is at the bottom of ReIgnite.");

    practice_step(t, "Elements",
                  "Elements lists everything inside the effect in the order it starts, with the start time at the "
                  "right. An element is 1 layer of the effect. This fountain has 2: the water and the mist.")
        .open("reignite.show", "outliner")
        .target("reignite.outliner")
        .missing("Choose Elements in the View menu to show the list on the left.");

    practice_step(t, "Select the mist",
                  "Select an element to see and change its settings. The selected row is orange.")
        .open("reignite.show", "outliner")
        .target("reignite.outliner.element.tutorial_fountain_mist")
        .focus("reignite.properties")
        .action("Click the row tutorial_fountain_mist.")
        .missing("The row is in Elements on the left.")
        .on_state("reignite.selected.second_element")
        .request("reignite.select_element", "tutorial_fountain_mist");

    practice_step(t, "Settings",
                  "The right side shows the settings of the selected item. For an element these are the ones you change "
                  "most: how many particles, how they look and how they move.")
        .open("reignite.show", "element")
        .target("reignite.properties")
        .missing("Choose Settings in the View menu to show the right side.");

    practice_step(t, "Find any setting",
                  "The search looks through every setting of every operator in the effect. Click a result to go "
                  "to it.")
        .open("reignite.show", "element")
        .target("reignite.search")
        .missing("The search box is at the top of the right side.");

    practice_step(t, "The effect itself",
                  "The name at the top opens the settings of the whole effect. Name is what the effect is called. "
                  "The asset ID is the number the game uses to find it. To replace an effect of the game, keep that "
                  "number.")
        .open("reignite.show", "element")
        .target("reignite.effect_name")
        .focus("reignite.properties")
        .action("Click the name of the effect.")
        .missing("The name is in the bar at the top of ReIgnite.")
        .on_state("reignite.tab.effect")
        .request("reignite.show", "effect");

    practice_step(t, "All operators",
                  "An operator is 1 rule for the particles, such as how long they live or how they fall. This "
                  "page lists every operator of the selected element, sorted by group. All operators, at the bottom of "
                  "an element's settings, opens it.")
        .open("reignite.show", "stack")
        .target("reignite.properties")
        .missing("Choose Settings in the View menu to show the right side.");

    practice_step(t, "Play and pause",
                  "The row under the preview controls time, as in a video player.")
        .target("reignite.button.play")
        .focus("reignite.viewport")
        .action("Click the pause button.")
        .missing("The button is at the left end of the row under the preview.")
        .on_state("reignite.paused")
        .request("reignite.playback", "pause");

    practice_step(t, "Start it again",
                  "A paused effect stays at the same moment, so you can study it closely.")
        .target("reignite.button.play")
        .focus("reignite.viewport")
        .action("Click the play button.")
        .missing("The button is at the left end of the row under the preview.")
        .on_state("reignite.playing")
        .request("reignite.playback", "play");

    practice_step(t, "Only the preview",
                  "The button at the right end of these tools hides everything but the preview, which is good for judging "
                  "the result.")
        .target("reignite.button.maximize")
        .action("Click the button.")
        .missing("The button is at the top right of the preview.")
        .on_state("reignite.layout.is_preview")
        .request("reignite.show", "layout_preview");

    practice_step(t, "Back to editing",
                  "The same button shows the panels again. The View menu shows and hides each of them.")
        .target("reignite.button.maximize")
        .action("Click it again, or choose Layout Edit in the View menu.")
        .missing("The button is at the top right of the preview.")
        .on_state("reignite.layout.is_edit")
        .request("reignite.show", "layout_edit");

    t.step("The status bar",
           "This bar shows how many particles are alive, how many errors, warnings and preview notes there are, and what "
           "ReIgnite did last. Click the notes to read them.")
        .target("reignite.status")
        .missing("The status bar is at the bottom of ReIgnite.");

    t.step("You know the screen",
           "Choose an element on the left, change it on the right and check it in the preview. The next tutorial builds an "
           "effect from nothing.");
}

// ============================================================================================= 2. build an effect
RSR_TUTORIAL("reignite.first_effect", "reignite", "Build your first effect",
             "Start with an empty effect and add 1 rule at a time until it looks like a fountain.")
{
    t.examples("reignite");
    t.unsaved("reignite.unsaved");

    t.step("What we will build",
           "An effect needs 3 things before you can see it: something that makes particles, a lifetime, and something "
           "that draws them. We add them 1 by 1 and look at the change each time.");

    t.step("Start with nothing open",
           "First, the tutorial puts away the effect that is open now. If it is your own, it comes back when the "
           "tutorial ends.")
        .target("reignite.viewport")
        .action("Click Do it for me.")
        .missing("The preview fills the middle of ReIgnite.")
        .on_state("reignite.nothing_open")
        .request("reignite.start_empty");

    t.step("New effect",
           "The start page has a button for a new effect, and the File menu has the same command. Nothing is written "
           "to disk until you save.")
        .target("reignite.start.new")
        .action("Click New effect.")
        .missing("New effect is on the start page. You can also choose it in the File menu.")
        .on_state("reignite.dock.new_effect")
        .request("reignite.dock", "New EFCT");

    t.step("Name it",
           "The name identifies the effect inside a package. Use lowercase letters and underscores so it is easy "
           "to type in scripts.")
        .open("reignite.dock", "New EFCT")
        .target("reignite.new_name")
        .action("Type my_first_effect.")
        .missing("The box Name appears after you click New effect.")
        .on_edit()
        .type("reignite.new_name", "my_first_effect");

    t.step("Pick a template",
           "The list holds templates, ready-made starting points such as sparks or a smoke plume. We choose Blank "
           "to learn every part. With nothing open, 1 click creates the effect.")
        .open("reignite.dock", "New EFCT")
        .target("reignite.new_blank")
        .action("Click Blank.")
        .missing("The list appears after you click New effect.")
        .on_state("reignite.practice")
        .request("reignite.create_blank", "my_first_effect");

    practice_step(t, "Nothing to see yet",
                  "The new effect has 1 empty element with no rules, so the preview stays empty. The bar at the "
                  "bottom also counts a warning, because nothing draws the particles.")
        .open("reignite.show", "outliner")
        .target("reignite.outliner")
        .focus("reignite.viewport")
        .missing("Choose Elements in the View menu to show the list on the left.");

    practice_step(t, "Open the list of operators",
                  "Operators are the rules of an element. The plus beside a group opens the list of them. Click "
                  "one to select it, then use the Add button, or double-click it.")
        .open("reignite.show", "stack")
        .target("reignite.list.add.Emitters")
        .action("Click the plus beside Emitters.")
        .missing("The plus is on the All operators page on the right. The Add menu has Operator too.")
        .on_state("reignite.dock.add_operator")
        .request("reignite.dock", "Add operator");

    practice_step(t, "Make particles",
                  "Emitters create particles. emit_continuously makes a steady stream, set as a number of particles "
                  "per second. emit_instantaneously makes them all at once, as in an explosion.")
        .open("reignite.dock", "Add operator")
        .target("reignite.palette.emit_continuously")
        .action("Double-click emit_continuously.")
        .missing("The list opens on the right with Add operator. It is under Emitters.")
        .on_state("reignite.has.emit_continuously")
        .request("reignite.add_operator", "emit_continuously");

    practice_step(t, "Draw particles",
                  "Renderers draw the particles. render_animated_sprites draws each one as a sprite, a flat picture "
                  "in the air. Use the search box to find an operator by name.")
        .open("reignite.dock", "Add operator")
        .target("reignite.palette.render_animated_sprites")
        .focus("reignite.palette_filter")
        .action("Search for sprites, then double-click render_animated_sprites.")
        .missing("The list opens on the right with Add operator. It is under Renderers.")
        .on_state("reignite.has.render_animated_sprites")
        .request("reignite.add_operator", "render_animated_sprites");

    practice_step(t, "Give them a lifetime",
                  "Initializers set the starting values of each new particle. Lifetime Random decides how many seconds "
                  "it lives, a random time between 2 numbers.")
        .open("reignite.dock", "Add operator")
        .target("reignite.palette.Lifetime Random")
        .action("Double-click Lifetime Random.")
        .missing("The list opens on the right with Add operator. It is under Initializers.")
        .on_state("reignite.has.lifetime")
        .request("reignite.add_operator", "Lifetime Random");

    field_step(t, "Longest life",
               "The second number of Lifetime is the longest one in seconds. It starts at 0, which is too short to see "
               "once a rule "
               "removes old particles. Drag sideways to change a number, or double-click to type it.",
               "Lifetime Random", "reignite.field.lifetime_max")
        .action("Set the second number of Lifetime to 1.8.")
        .on_state("reignite.changed.lifetime_max")
        .request("reignite.set_field", "Lifetime Random/lifetime_max=1.8");

    field_step(t, "Shortest life",
               "The first number of Lifetime is the shortest one. A gap between the 2 numbers looks natural, because the "
               "particles do not all vanish together.",
               "Lifetime Random", "reignite.field.lifetime_min")
        .action("Set the first number of Lifetime to 1.2.")
        .on_state("reignite.changed.lifetime_min")
        .request("reignite.set_field", "Lifetime Random/lifetime_min=1.2");

    practice_step(t, "Remove old particles",
                  "The group called Operators acts on particles throughout their life. Lifespan Decay removes a "
                  "particle when its lifetime is over. Without a rule like this, old particles are not removed.")
        .open("reignite.dock", "Add operator")
        .target("reignite.palette.Lifespan Decay")
        .action("Double-click Lifespan Decay.")
        .missing("The list opens on the right with Add operator. It is under Operators.")
        .on_state("reignite.has.lifespan_decay")
        .request("reignite.add_operator", "Lifespan Decay");

    practice_step(t, "Set the size",
                  "Radius Random sets the size of each particle. The radius is the distance from its middle to its "
                  "edge, in game units.")
        .open("reignite.dock", "Add operator")
        .target("reignite.palette.Radius Random")
        .action("Double-click Radius Random.")
        .missing("The list opens on the right with Add operator. It is under Initializers.")
        .on_state("reignite.has.radius")
        .request("reignite.add_operator", "Radius Random");

    field_step(t, "Bigger drops",
               "The second number of Radius is the largest radius a particle can start with. A changed setting turns gold, "
               "so you can see at a glance what is no longer at its default.",
               "Radius Random", "reignite.field.radius_max")
        .action("Set the second number of Radius to 4.")
        .on_state("reignite.changed.radius_max")
        .request("reignite.set_field", "Radius Random/radius_max=4");

    practice_step(t, "Send them out",
                  "Right now every particle appears at the same point and stays there. Position Within Sphere Random "
                  "places new particles inside a ball and can give them a starting speed.")
        .open("reignite.dock", "Add operator")
        .target("reignite.palette.Position Within Sphere Random")
        .action("Double-click Position Within Sphere Random.")
        .missing("The list opens on the right with Add operator. It is under Initializers.")
        .on_state("reignite.has.position")
        .request("reignite.add_operator", "Position Within Sphere Random");

    field_step(t, "A wider start",
               "The second number of Start distance is how far from the middle a particle may appear. A small number "
               "keeps the source tight, "
               "and a large one makes a cloud.",
               "Position Within Sphere Random", "reignite.field.distance_max")
        .action("Set the second number of Start distance to 24.")
        .on_state("reignite.changed.distance_max")
        .request("reignite.set_field", "Position Within Sphere Random/distance_max=24");

    practice_step(t, "Let them move",
                  "Movement Basic moves the particles every frame. It also holds gravity, the pull that makes them "
                  "fall, and drag, which slows them down.")
        .open("reignite.dock", "Add operator")
        .target("reignite.palette.Movement Basic")
        .action("Double-click Movement Basic.")
        .missing("The list opens on the right with Add operator. It is under Operators.")
        .on_state("reignite.has.movement")
        .request("reignite.add_operator", "Movement Basic");

    field_step(t, "Add gravity",
               "Gravity has 3 numbers: X and Y are sideways, and Z is up. A negative Z pulls particles down, and a "
               "positive Z makes them rise like smoke.",
               "Movement Basic", "reignite.field.gravity")
        .action("Set the third number of Gravity to -120.")
        .on_state("reignite.changed.gravity")
        .request("reignite.set_field", "Movement Basic/gravity=0 0 -120");

    practice_step(t, "Fade them",
                  "Alpha is how solid a particle looks: 1 is solid and 0 is invisible. Alpha Fade and Decay fades each "
                  "particle in and out during its life, so none appears or vanishes abruptly.")
        .open("reignite.dock", "Add operator")
        .target("reignite.palette.Alpha Fade and Decay")
        .action("Double-click Alpha Fade and Decay.")
        .missing("The list opens on the right with Add operator. It is under Operators.")
        .on_state("reignite.has.fade")
        .request("reignite.add_operator", "Alpha Fade and Decay");

    practice_step(t, "Undo a change",
                  "Every edit can be undone, so try things freely. Hover over the button to read what it will undo.")
        .target("reignite.button.undo")
        .action("Click Undo.")
        .missing("Undo is the left arrow in the bar at the top, after the menus.")
        .on_state("reignite.undone")
        .request("reignite.edit", "undo");

    practice_step(t, "Bring it back",
                  "Redo repeats the change you just undid.")
        .target("reignite.button.redo")
        .action("Click Redo.")
        .missing("Redo is the right arrow in the bar at the top, after the menus.")
        .on_state("reignite.redone")
        .request("reignite.edit", "redo");

    practice_step(t, "Your first effect",
                  "You built a working effect from 8 rules. So far it is only in memory. To keep it, use File, then "
                  "Save JSON as, and choose a folder of your own. The next tutorials open the example fountain in its "
                  "place.")
        .target("reignite.viewport")
        .missing("The preview fills the middle of ReIgnite.");
}

// ====================================================================================== 3. elements and child links
RSR_TUTORIAL("reignite.elements", "reignite", "Elements and child links",
             "Add, copy, order and connect the layers of an effect.")
{
    t.examples("reignite");
    t.unsaved("reignite.unsaved");

    t.step("Why effects have layers",
           "A campfire has flames, smoke and sparks. Each looks and moves differently, so each is its own element. The "
           "effect plays them together.");

    practice_step(t, "Add an element",
                  "The plus button adds an empty element at the end of the list.")
        .open("reignite.show", "outliner")
        .target("reignite.outliner.add")
        .action("Click the plus button above the list.")
        .missing("The plus is at the top right of Elements.")
        .on_state("reignite.element_added")
        .request("reignite.edit", "add_element");

    practice_step(t, "Name the element",
                  "A clear name helps you find a layer later. Give every element its own name, because the effect "
                  "check warns about 2 with the same name.")
        .open("reignite.show", "element_settings")
        .target("reignite.element.Name")
        .action("Click in Name, type splash and press Enter.")
        .missing("Name is at the top of Element settings, a row in the settings of the element at the right.")
        .on_state("reignite.element_renamed")
        .request("reignite.set_element", "name=splash");

    practice_step(t, "Max particles",
                  "Max particles is the most particles this element can have alive at once. Too low leaves gaps in the "
                  "effect, and too high wastes memory in the game. It may not be 0.")
        .open("reignite.show", "element")
        .target("reignite.element.Max particles")
        .action("Set Max particles to 100.")
        .missing("Max particles is under Amount, in the settings of the element at the right.")
        .on_state("reignite.max_particles_edited")
        .request("reignite.set_element", "max=100");

    practice_step(t, "Copy an element",
                  "Copying is the fastest way to make a variation. Right-click any element for its menu, or "
                  "use the Edit menu at the top.")
        .open("reignite.select_element", "tutorial_fountain_mist")
        .target("reignite.outliner.element.tutorial_fountain_mist")
        .action("Right-click the row and choose Duplicate element.")
        .missing("The row is in Elements on the left.")
        .on_state("reignite.element_duplicated")
        .request("reignite.edit", "duplicate_element");

    practice_step(t, "Change the order",
                  "The list follows the time each element starts. Elements that start together keep the order they are "
                  "stored in: Move up and Move down in the right-click menu change it. Child links follow the element "
                  "when it moves, so nothing breaks.")
        .open("reignite.show", "outliner")
        .target("reignite.outliner")
        .action("Right-click the copy and choose Move up.")
        .missing("Choose Elements in the View menu to show the list on the left.")
        .on_state("reignite.element_moved")
        .request("reignite.edit", "move_element_up");

    practice_step(t, "Delete an element",
                  "Delete selection in the Edit menu removes the selected element or operator. Undo brings it back.")
        .open("reignite.show", "outliner")
        .target("reignite.outliner")
        .action("Right-click the copy and choose Delete element.")
        .missing("Choose Elements in the View menu to show the list on the left.")
        .on_state("reignite.selection_deleted")
        .request("reignite.edit", "delete_selection");

    t.step("What a child link is",
           "A child link lets 1 element start another. The first is the parent and the second is the child. In the "
           "example, the water starts the mist half a second later.");

    practice_step(t, "Look at the links",
                  "Children lists every element that the water starts, with the delay in seconds after the parent starts.")
        .open("reignite.select_element", "tutorial_fountain")
        .target("reignite.child_links")
        .missing("Children is at the end of the settings of the element, at the right.");

    practice_step(t, "Add a child link",
                  "A new link points to the first element. You then choose the right target.")
        .open("reignite.select_element", "tutorial_fountain")
        .target("reignite.child_add")
        .action("Click Add child link.")
        .missing("Add child link is under Children, at the end of the settings of the element.")
        .on_state("reignite.child_added")
        .request("reignite.edit", "add_child");

    practice_step(t, "A link to itself is wrong",
                  "The new link points to the first element, which is this one. ReIgnite gives it a red edge, "
                  "because an element that starts itself would never end. The check lists it as an error.")
        .target("reignite.child_links")
        .missing("Children is at the end of the settings of the element, at the right.");

    practice_step(t, "Choose the target",
                  "Open the list and choose the element to start.")
        .target("reignite.child_links")
        .action("In the last link, open the list and pick splash or the mist.")
        .missing("Children is at the end of the settings of the element, at the right.")
        .on_state("reignite.child_target_set")
        .request("reignite.set_child", "target");

    practice_step(t, "Set the delay",
                  "A short delay can make an effect feel natural, such as smoke that follows a flash.")
        .target("reignite.child_links")
        .action("Drag the number Lights after to about 0.3 s.")
        .missing("Children is at the end of the settings of the element, at the right.")
        .on_state("reignite.child_time_edited")
        .request("reignite.set_child", "time=0.3");

    practice_step(t, "Order and removal",
                  "The arrows change the order of the links, and the last button removes one.")
        .target("reignite.child_links")
        .missing("Children is at the end of the settings of the element, at the right.");

    t.step("Layers done",
           "You can now add, name, copy, order and connect elements. The next tutorial looks closely at operators.");
}

// ================================================================================================== 4. operators
RSR_TUTORIAL("reignite.operators", "reignite", "Operators in detail",
             "The 6 groups of rules, how to edit their fields, and what not in game means.")
{
    t.examples("reignite");
    t.unsaved("reignite.unsaved");

    practice_step(t, "Rules in 6 groups",
                  "Every operator belongs to 1 of 6 groups, which decides when the rule runs. The All operators page has "
                  "a heading for each group.")
        .open("reignite.show", "stack")
        .target("reignite.properties")
        .missing("Choose Settings in the View menu to show the right side.");

    t.step("Emitters and Initializers",
           "Emitters create particles. Initializers run once for each new particle and set how it starts: its place, "
           "speed, size, colour and lifetime.");
    t.step("Operators and Renderers",
           "The group Operators runs again and again while a particle lives. It handles movement, fading, growth and "
           "removal. Renderers decide what is drawn: a sprite, a trail, a rope, a model or a light.");
    t.step("Forces and Constraints",
           "Forces push particles, such as turbulence or a pull towards a point. Constraints limit where particles may "
           "go, such as staying in a box or stopping at a wall. Both need Movement Basic to have an effect.");

    practice_step(t, "Select an operator",
                  "Click an operator to open its settings.")
        .open("reignite.show", "stack")
        .target("reignite.outliner.operator.emit_continuously")
        .focus("reignite.properties")
        .action("Click emit_continuously.")
        .missing("The operator is under Emitters on the All operators page.")
        .on_state("reignite.selected.emit_continuously")
        .request("reignite.select_operator", "emit_continuously");

    field_step(t, "Change a setting",
               "Particles each second is how many particles appear. A higher number makes a thicker stream. Watch "
               "the particle count in the preview.",
               "emit_continuously", "reignite.field.emission_rate")
        .action("Set Particles each second to 120.")
        .on_state("reignite.field_edited")
        .request("reignite.set_field", "emit_continuously/emission_rate=120");

    field_step(t, "What does a setting do?",
               "Hover over a value to see its real name in the format and its default. Timing and strength, below the "
               "settings, sets when the operator works.",
               "emit_continuously", "reignite.field.emission_duration");

    practice_step(t, "Reset a setting",
                  "A gold value is not the default. Right-click a value to put the default back, or to copy and "
                  "paste it.")
        .open("reignite.select_operator", "emit_continuously")
        .target("reignite.field.emission_rate")
        .action("Right-click Particles each second and choose Reset to default.")
        .missing("Choose Settings in the View menu to show the right side.")
        .on_state("reignite.field_reset")
        .request("reignite.reset_field", "emit_continuously/emission_rate");

    practice_step(t, "All the settings",
                  "The page starts with the settings you change most. More settings has the others, under their "
                  "names in the format, so nothing is left out.")
        .open("reignite.select_operator", "Position Within Sphere Random")
        .target("reignite.properties")
        .missing("Choose Settings in the View menu to show the right side.");

    practice_step(t, "What an operator does",
                  "The text at the top explains what the rule does. The same text shows when you hover over an operator "
                  "in a list.")
        .open("reignite.select_operator", "Movement Basic")
        .target("reignite.properties")
        .missing("Choose Settings in the View menu to show the right side.");

    practice_step(t, "Curves",
                  "Graph Scalar and Graph Vector change a value over the life of a particle and show it as a curve. "
                  "Click the line to add a point, and drag a point to move it. Drives, below the curve, says which value "
                  "it changes, such as Opacity or Radius. This fountain has none, so there is nothing to click here.")
        .open("reignite.show", "stack")
        .target("reignite.properties")
        .missing("Choose Settings in the View menu to show the right side.");

    practice_step(t, "Unknown data",
                  "Unknown data, at the very bottom, holds what RUT cannot name. You do not need it to make effects. RUT "
                  "keeps it as it is when you save.")
        .open("reignite.select_operator", "render_animated_sprites")
        .target("reignite.properties")
        .missing("Choose Settings in the View menu to show the right side.");

    practice_step(t, "Copy an operator",
                  "Right-click an operator on the All operators page to open its menu.")
        .open("reignite.select_operator", "Radius Random")
        .target("reignite.outliner.operator.Radius Random")
        .action("Right-click the operator and choose Duplicate.")
        .missing("The operator is under Initializers on the All operators page.")
        .on_state("reignite.operator_duplicated")
        .request("reignite.edit", "duplicate_operator");

    practice_step(t, "Order inside a group",
                  "The operators in a group are listed in order. Use Move up and Move down in the same menu, or "
                  "drag an operator onto another. You can also drag it to the same group of another element.")
        .open("reignite.show", "stack")
        .target("reignite.outliner.operator.Radius Random")
        .action("Right-click the selected copy and choose Move up.")
        .missing("The operator is under Initializers on the All operators page.")
        .on_state("reignite.operator_moved")
        .request("reignite.edit", "move_operator_up");

    practice_step(t, "Remove an operator",
                  "Delete in the same menu removes the rule. Undo brings it back.")
        .open("reignite.show", "stack")
        .target("reignite.outliner.operator.Radius Random")
        .action("Right-click the selected copy and choose Delete.")
        .missing("The operator is under Initializers on the All operators page.")
        .on_state("reignite.selection_deleted")
        .request("reignite.edit", "delete_selection");

    practice_step(t, "Reading the list of operators",
                  "Hover over a name to read what the operator does. The red words not in game mean "
                  "the game does not have that operator and skips it. You can still add it, but it "
                  "does nothing in the game.")
        .open("reignite.dock", "Add operator")
        .target("reignite.palette_list")
        .focus("reignite.palette_filter")
        .missing("Click the plus beside a group on the All operators page.");

    practice_step(t, "Operators the game does not have",
                  "An effect from another game can hold operators that this game does not know. They are red in "
                  "All operators, and their settings show a warning. The saving tutorial shows how to find and remove "
                  "them.")
        .open("reignite.show", "stack")
        .target("reignite.properties")
        .missing("Choose Settings in the View menu to show the right side.");
}

// ==================================================================================== 5. materials and packages
RSR_TUTORIAL("reignite.materials", "reignite", "Materials and packages",
             "Where a particle's picture comes from and how to load real ones.")
{
    t.examples("reignite");
    t.unsaved("reignite.unsaved");

    t.step("What a material is",
           "A texture is a picture. A material is an asset that says which textures to use and how to draw them, for "
           "example glowing or see-through. An element names 1 material, and all its particles use it.");

    practice_step(t, "The material of an element",
                  "This is the name of the material, not a file on your disk. The material must exist in a package the "
                  "game loads. ReIgnite does not store pictures in the effect.")
        .open("reignite.select_element", "tutorial_fountain")
        .target("reignite.element.Material")
        .missing("Material is under Look, in the settings of the element at the right.");

    practice_step(t, "Change the material",
                  "The example name is made up, so any other made-up name shows the same soft placeholder. This step "
                  "only practises the edit.")
        .open("reignite.select_element", "tutorial_fountain")
        .target("reignite.element.Material")
        .action("Type tutorial\\other_dot.vmt and press Enter.")
        .missing("Material is under Look, in the settings of the element at the right.")
        .on_state("reignite.material_edited")
        .request("reignite.set_element", "material=tutorial\\other_dot.vmt");

    practice_step(t, "When a material is missing",
                  "The notes say which material was not found in the loaded packages. The placeholder is "
                  "only for the preview and is never saved.")
        .target("reignite.status")
        .focus("reignite.properties")
        .action("Click the preview notes in the bar at the bottom.")
        .missing("The status bar is at the bottom of ReIgnite. The View menu has Notes and log too.")
        .on_state("reignite.tab.issues")
        .request("reignite.show", "issues");

    t.step("Loaded packages",
           "To show real materials, ReIgnite needs the package that holds them. Packages in the File "
           "menu opens the list of loaded packages.")
        .target("kit.header_menu.File")
        .action("Choose Packages in the File menu.")
        .missing("The File menu is at the top left of ReIgnite.")
        .on_state("reignite.dock.packages")
        .request("reignite.dock", "Packages");

    t.step("Add RPak",
           "Add RPak asks for a package file and loads it for viewing. The file is only read. If you added none here "
           "and ReSearch already has packages open, ReIgnite uses those. You do not need to click anything now.")
        .open("reignite.dock", "Packages")
        .target("reignite.button.Add RPak")
        .missing("Add RPak is at the bottom of the Packages panel.");

    t.step("Load the game's shared materials",
           "Many effects use materials from common.rpak, a package that comes with the game. With this on, ReIgnite "
           "loads it for you when it can find the game folder. Without the game there is nothing to load.")
        .open("reignite.dock", "Packages")
        .target("reignite.packages.common")
        .missing("The checkbox is in the Packages panel.");

    t.step("Clear",
           "Clear removes the packages you added here from the list. The files stay on your disk.")
        .open("reignite.dock", "Packages")
        .target("reignite.button.Clear")
        .missing("Clear is beside Add RPak in the Packages panel.");

    t.step("Open an effect from a package",
           "In the File menu, Open from loaded packages lists every effect in the loaded packages. Search by name, "
           "select one and click Open. Add to this file puts it beside the effect you have open. Open PCF of "
           "TF|2 converts particle files of Titanfall 2 to a new RPAK and opens it.")
        .open("reignite.dock", "")
        .target("kit.header_menu.File")
        .missing("The File menu is at the top left of ReIgnite.");
}

// ==================================================================================================== 6. preview
RSR_TUTORIAL("reignite.preview", "reignite", "Judge it in the preview",
             "Camera, time, light and bloom. None of them changes the effect.")
{
    t.examples("reignite");
    t.unsaved("reignite.unsaved");

    practice_step(t, "Look around with Orbit",
                  "Orbit turns the camera around the effect. Hold the right mouse button and drag to turn, and use the "
                  "wheel to zoom.")
        .target("reignite.viewport")
        .missing("The preview fills the middle of ReIgnite.");

    practice_step(t, "Fly",
                  "Fly moves the camera freely, as in a game. Hold the look button shown in the status bar, then "
                  "use W, A, S and D to move and Q and E to go up and down.")
        .target("kit.header_menu.View")
        .action("Choose Fly camera in the View menu.")
        .missing("The View menu is at the top left of ReIgnite.")
        .on_state("reignite.camera.is_fly")
        .request("reignite.set_camera", "fly");

    practice_step(t, "Back to Orbit",
                  "Orbit suits most effects, because the effect stays in the middle.")
        .target("kit.header_menu.View")
        .action("Choose Orbit camera in the View menu.")
        .missing("The View menu is at the top left of ReIgnite.")
        .on_state("reignite.camera.is_orbit")
        .request("reignite.set_camera", "orbit");

    practice_step(t, "Tools on the preview",
                  "Look has light, background, bloom and camera. Control points shows the points the effect follows. "
                  "Weapon puts the effect on a weapon of the game or of an open mod, and Another model... on any other "
                  "model. Fit camera, in the View menu, moves the camera so the whole "
                  "effect is in view.")
        .target("reignite.tools")
        .missing("The tools are at the top right of the preview.");

    practice_step(t, "Slow it down",
                  "The number at the right end of the row under the preview is the speed, and 1x is normal. A slow "
                  "preview shows problems you would otherwise miss.")
        .target("reignite.button.speed")
        .focus("reignite.viewport")
        .action("Click the speed and choose 0.25x.")
        .missing("Speed is at the right end of the row under the preview.")
        .on_state("reignite.slow")
        .set_float("reignite.speed", 0.25f);

    practice_step(t, "Restart and Loop",
                  "Restart plays the effect from the beginning. Loop repeats it when it ends, which helps with "
                  "short effects such as an explosion.")
        .target("reignite.timeline")
        .action("Click Restart, the round arrow after Play.")
        .missing("The row is under the preview.")
        .on_state("reignite.restarted")
        .request("reignite.playback", "restart");

    practice_step(t, "Go to any moment",
                  "Drag along the fuse to move through time. The marks on it show when each element starts. Pause first "
                  "if you want to stay at 1 moment.")
        .target("reignite.scrubber")
        .missing("The fuse is under the preview.");

    practice_step(t, "Particle seed",
                  "Effects use random numbers. The seed decides which ones the preview uses, so the same seed "
                  "looks the same each time. The game uses its own random numbers.")
        .open("reignite.dock", "Look")
        .target("reignite.task")
        .missing("Random seed opens with the speed, at the right end of the row under the preview. Look has it too, under "
                 "Playback.");

    practice_step(t, "Preview length",
                  "An effect that never ends has no length of its own. Length sets how many seconds the preview "
                  "plays before it starts over.")
        .open("reignite.dock", "Look")
        .target("reignite.task")
        .missing("Length opens with the speed, at the right end of the row under the preview. Look has it too, under "
                 "Playback.");

    practice_step(t, "Lighting",
                  "Look changes the light in the preview scene. Ambient light comes from everywhere, Key "
                  "light is the main light with a direction, and Fill light softens the shadows. Try the sliders.")
        .open("reignite.dock", "Look")
        .target("reignite.task")
        .focus("reignite.viewport")
        .missing("Click Look at the top right of the preview.");

    practice_step(t, "Environment",
                  "Reflections need surroundings. A cubemap is a picture of the surroundings in every direction. "
                  "ReIgnite makes a simple studio cubemap, and uses a real one when a loaded package has it.")
        .open("reignite.dock", "Look")
        .target("reignite.task")
        .focus("reignite.viewport")
        .missing("Click Look at the top right of the preview.");

    practice_step(t, "Bloom and exposure",
                  "Bloom is the glow around bright parts. Bloom threshold sets how bright a part must be to glow, "
                  "Bloom strength how much it glows and Bloom radius how far. Exposure is the brightness of the "
                  "whole view.")
        .open("reignite.dock", "Look")
        .target("reignite.task")
        .focus("reignite.viewport")
        .missing("Click Look at the top right of the preview.");

    practice_step(t, "Particles in the preview",
                  "Particles, further down in Look, changes the size, brightness and tint of the particles in the preview "
                  "only. Set "
                  "them back to normal before you judge an effect, or it will look different in the game.")
        .open("reignite.dock", "Look")
        .target("reignite.task")
        .focus("reignite.viewport")
        .missing("Click Look at the top right of the preview.");

    practice_step(t, "Control points",
                  "A control point is a position the game gives to the effect, such as the end of a gun barrel. "
                  "Drag a point in the preview to move it. The panel lists the operators that use each point. Click one "
                  "to edit it.")
        .open("reignite.dock", "Control points")
        .target("reignite.task")
        .missing("Click Control points at the top right of the preview.");

    practice_step(t, "Only a preview",
                  "Nothing you set here is written into the effect. Always make the final test in the game, because "
                  "its lighting and materials decide the final look.")
        .open("reignite.dock", "")
        .target("reignite.viewport")
        .missing("The preview fills the middle of ReIgnite.");
}

// ============================================================================================= 7. check and save
RSR_TUTORIAL("reignite.save", "reignite", "Check and save",
             "Find mistakes with the notes, save your work and put an effect into a copy of a package.")
{
    t.examples("reignite");
    t.unsaved("reignite.unsaved");

    t.step("Open an effect with mistakes",
           "This second example has mistakes on purpose. ReIgnite checks an effect after every edit, so you can find "
           "problems before you test in the game.")
        .target("kit.header_menu.File")
        .action("Click Do it for me, or use Open JSON in this menu and pick the file below.")
        .missing("The File menu is at the top left of ReIgnite.")
        .path(NEEDS_FIXING)
        .on_state("reignite.example_loaded")
        .request("reignite.load_example", NEEDS_FIXING);

    practice_step(t, "The list of problems",
                  "Errors are red and must be fixed. Warnings are yellow and mean something may not work as you "
                  "expect. Notes are grey.")
        .open("reignite.show", "issues")
        .target("reignite.properties")
        .missing("Click the notes in the bar at the bottom, or choose Notes and log in the View menu.");

    practice_step(t, "Jump to a problem",
                  "Click a line to select the part it describes. The error here says that Max particles is 0, so the "
                  "element has no room for a single particle.")
        .open("reignite.show", "issues")
        .target("reignite.properties")
        .action("Click the red line in the list.")
        .missing("Click the notes in the bar at the bottom, or choose Notes and log in the View menu.")
        .on_state("reignite.selected.second_element")
        .request("reignite.edit", "select_first_error");

    practice_step(t, "Fix the error", "Give the element room for its particles.")
        .open("reignite.show", "element")
        .target("reignite.element.Max particles")
        .action("Set Max particles to 64.")
        .missing("Max particles is under Amount, in the settings of the element at the right.")
        .on_state("reignite.no_errors")
        .request("reignite.set_element", "max=64");

    practice_step(t, "Fix the double name", "Both elements have the same name, so you cannot tell them apart.")
        .open("reignite.show", "element_settings")
        .target("reignite.element.Name")
        .action("Click in Name, type mist and press Enter.")
        .missing("Name is at the top of Element settings, a row in the settings of the element at the right.")
        .on_state("reignite.element_renamed")
        .request("reignite.set_element", "name=mist");

    practice_step(t, "Remove what the game skips",
                  "Movement Basic was placed in Forces, where the game has no such rule. It is red in All operators. "
                  "The game would skip it, so remove it.")
        .open("reignite.select_dropped")
        .target("reignite.properties")
        .action("Click All operators, right-click the red operator and choose Delete.")
        .missing("Choose Settings in the View menu to show the right side.")
        .on_state("reignite.no_warnings")
        .request("reignite.edit", "delete_dropped");

    practice_step(t, "The Log",
                  "The Log keeps the messages of this session, such as what was saved and what failed. Look here when "
                  "something does not work.")
        .open("reignite.show", "log")
        .target("reignite.properties")
        .missing("Choose Notes and log in the View menu. The log is at the end of that page.");

    practice_step(t, "Save as JSON",
                  "JSON is your working copy. It keeps everything and is easy to back up. This example is saved over "
                  "its own file in the tutorial folder, not over your files. For a new effect, ReIgnite asks for a "
                  "file name.")
        .target("kit.header_menu.File")
        .action("Choose Save in the File menu.")
        .missing("The File menu is at the top left of ReIgnite.")
        .on_state("reignite.json_saved");

    t.step("Now the package",
           "The game does not read JSON. It needs the effect inside a package. We open the fountain again, because "
           "the example package holds the same effect.")
        .target("kit.header_menu.File")
        .action("Click Do it for me, or use Open JSON in this menu and pick the file below.")
        .missing("The File menu is at the top left of ReIgnite.")
        .path(FOUNTAIN)
        .on_state("reignite.example_loaded")
        .request("reignite.load_example", FOUNTAIN);

    practice_step(t, "2 ways to a package",
                  "Save RPak in the File menu writes a new package with only your effects. Save into RPak takes an "
                  "existing package and replaces only the same effects, so everything else stays.")
        .target("reignite.button.save-rpak")
        .missing("Save into RPak is at the top right of ReIgnite.");

    practice_step(t, "The source package",
                  "Save into RPak opens this panel. The box holds the package to start from. The tutorial has filled "
                  "in the example package. For your own work, choose one with Browse...")
        .open("reignite.open_patch", FOUNTAIN_RPAK)
        .target("reignite.patch.source")
        .missing("Click Save into RPak at the top right to open the panel.")
        .path(FOUNTAIN_RPAK);

    practice_step(t, "Copy or overwrite",
                  "Save as a copy writes a new file and leaves the source alone, which is the safe choice. Overwrite "
                  "the original package changes the source itself. We use the copy.")
        .open("reignite.open_patch", FOUNTAIN_RPAK)
        .target("reignite.patch.copy")
        .focus("reignite.patch.overwrite")
        .missing("Click Save into RPak at the top right to open the panel.");

    practice_step(t, "If you ever overwrite",
                  "Close the game first. Keep a backup saves a copy beside the source, with .rut-backup at the end, "
                  "only the first time. ReIgnite asks once more before it writes. We do not do this here.")
        .open("reignite.open_patch", FOUNTAIN_RPAK)
        .target("reignite.patch.backup")
        .missing("Click Save into RPak at the top right to open the panel.");

    practice_step(t, "Effects that are new",
                  "Options can add effects the package does not have yet. With that off, only effects that "
                  "are already there are replaced.")
        .open("reignite.open_patch", FOUNTAIN_RPAK)
        .target("reignite.patch.options")
        .missing("Click Save into RPak at the top right to open the panel.");

    practice_step(t, "Write the copy",
                  "A window asks for the output file. Paste the path below, which is in the tutorial folder. ReIgnite "
                  "writes the new package there and changes nothing else.")
        .open("reignite.open_patch", FOUNTAIN_RPAK)
        .target("reignite.patch.save")
        .action("Click Save, paste the path below and save.")
        .missing("Click Save into RPak at the top right to open the panel.")
        .path("reignite/my_fountain_copy.rpak")
        .on_state("reignite.package_saved");

    practice_step(t, "The result",
                  "The report shows where the file is and how many effects were replaced and added. Read any warnings "
                  "it lists.")
        .target("reignite.task")
        .missing("The report opens on the right after the package is written.");

    practice_step(t, "Load in ReSearch",
                  "ReSearch is the module that browses packages. This button loads the new package there, so you can "
                  "check what is inside. Click it if you like, or go on.")
        .target("reignite.result.research")
        .missing("The button is in the report, which appears after a package is written.");

    t.step("Where to go next",
           "Work in JSON, check the notes, save into a copy, then test in the game. ReDeploy shows the mods that are "
           "installed in the game.")
        .open("reignite.dock", "");
}
} // namespace
