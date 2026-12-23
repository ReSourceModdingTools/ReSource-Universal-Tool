// ReArmory tutorials. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/rearmory.
// The rearmory.* requests are handled by tutorial_hooks in modules/ReArmory/rearmory_ui.inl.
#include "../universal_internal.hpp"
#include "foundation/ui_tutorial.hpp"

#include <atomic>
#include <fstream>
#include <iterator>
#include <mutex>

#define BLASTER "rearmory/workspace/practice_blaster"
#define CARBINE "rearmory/import/practice_carbine.txt"
#define STATS "right=stats;naming=;add=0;modadd=0"
#define KEYS "lower=keys;filter=;naming=;add=0;modadd=0"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

// The practice weapon shows a wooden crate. ReMDL builds it from the shipped practice source, once per run of RUT.
struct ModelFolder
{
    std::filesystem::path path;
    ~ModelFolder()
    {
        std::error_code ec;
        if (!path.empty())
            std::filesystem::remove_all(path, ec);
    }
};
std::string read_first(const std::filesystem::path &folder, const char *extension)
{
    for (const auto &entry : std::filesystem::recursive_directory_iterator(folder))
        if (entry.is_regular_file() && entry.path().extension() == extension)
        {
            std::ifstream in(entry.path(), std::ios::binary);
            return {std::istreambuf_iterator<char>(in), {}};
        }
    return {};
}
bool make_model(const std::filesystem::path &out, std::string &error, bool vertices)
{
    namespace ui = rsr::universal_internal;
    static std::mutex mutex;
    static std::string model, vertexData;
    static std::atomic<unsigned> serial{0};
    std::scoped_lock lock(mutex);
    if (model.empty() || vertexData.empty())
    {
        ModelFolder folder;
        const auto path = std::filesystem::temp_directory_path() /
                          ("rut-rearmory-tutorial-" + std::to_string(GetCurrentProcessId()) + "-" +
                           std::to_string(GetTickCount64()) + "-" + std::to_string(serial.fetch_add(1)));
        if (!std::filesystem::create_directory(path))
        {
            error = "Could not make a temporary folder for the practice model.";
            return false;
        }
        folder.path = path;
        std::string report;
        if (ui::process({"studio", "compile", "--target", "apex-s3", "--outputs", "rmdl", "--bvh", "render", "--out",
                         rsr::path_text(path, false),
                         rsr::path_text(ui::root() / "app/tutorials/examples/remdl/crate.qc", false)},
                        ui::state().python, &report, nullptr) != 0)
        {
            error = report.empty() ? "ReMDL could not build the practice model." : report;
            return false;
        }
        auto first = read_first(path, ".rmdl"), second = read_first(path, ".vg");
        if (first.empty() || second.empty())
        {
            error = "ReMDL did not write the practice model.";
            return false;
        }
        model = std::move(first);
        vertexData = std::move(second);
    }
    const auto &bytes = vertices ? vertexData : model;
    std::ofstream file(out, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), std::streamsize(bytes.size()));
    file.close();
    if (!file)
        error = "Could not write " + rsr::path_text(out, false);
    return bool(file);
}
bool make_model_rmdl(const std::filesystem::path &out, std::string &error)
{
    return make_model(out, error, false);
}
bool make_model_vg(const std::filesystem::path &out, std::string &error)
{
    return make_model(out, error, true);
}
RSR_TUTORIAL_EXAMPLE("rearmory/workspace/practice_blaster/models/practice/crate.rmdl", make_model_rmdl);
RSR_TUTORIAL_EXAMPLE("rearmory/workspace/practice_blaster/models/practice/crate.vg", make_model_vg);

void begin(Tutorial &t)
{
    t.examples("rearmory");
    t.unsaved("rearmory.unsaved");
}
Step weapon_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("rearmory.example_open", "This step needs the practice weapon.");
}

RSR_TUTORIAL_LESSON("rearmory.example_open", "Open the practice weapon")
{
    t.step("Open the practice weapon",
           "The practice weapon is a small file made for this tutorial. It is kept in the tutorial folder, so nothing "
           "you try here can harm your own work. Whatever you had open comes back when the tutorial ends.")
        .target("rearmory.weapons")
        .missing("The weapon list is on the left of ReArmory, under Weapons.")
        .action("Click Do it for me.")
        .path(BLASTER)
        .on_state("rearmory.example_open")
        .request("rearmory.load_example", "practice_blaster")
        .wait_state("rearmory.example_open");
}

// ------------------------------------------------------------------------------------------------------------ start here
RSR_TUTORIAL("rearmory.start", "rearmory", "Start here", "Open a weapon, edit it, check it and turn it into a mod.")
{
    begin(t);
    t.step("What ReArmory is for",
           "Every weapon in the game has a text file that defines how it behaves: damage, magazine size, fire rate and "
           "much more. ReArmory opens that file and shows it as fields, charts and a model. When you change a value, "
           "the whole page updates.");
    t.step("Open a practice weapon",
           "Weapons are kept in a workspace, a plain folder with 1 folder inside for each weapon. This tutorial uses a "
           "practice workspace. Yours comes back at the end.")
        .target("rearmory.weapons")
        .missing("The weapon list is on the left of ReArmory, under Weapons.")
        .action("Click Do it for me.")
        .path(BLASTER)
        .on_state("rearmory.example_open")
        .request("rearmory.load_example", "practice_blaster")
        .wait_state("rearmory.example_open");
    weapon_step(t, "The weapon list",
                "Each row is a weapon in the workspace. Click a row to open it. If you set a game folder in Settings, "
                "weapons from the game can be listed here too, so you may see more than the practice weapons.")
        .target("rearmory.weapons")
        .missing("The weapon list is on the left of ReArmory, under Weapons.");
    weapon_step(t, "The model",
                "The middle shows the model that the weapon file names. The practice weapon uses a wooden crate, "
                "because the tutorials do not contain game models. Drag to turn it and use the wheel to zoom.")
        .target("rearmory.viewport")
        .missing("The model view is in the middle of ReArmory. It appears when a weapon is open.");
    weapon_step(t, "The values",
                "The right side holds the values people change most, grouped as Identity, Damage, and Ammo and "
                "handling. These are the base values, before any attachment is added.")
        .open("rearmory.show", STATS)
        .target("rearmory.inspector")
        .missing("The values are on the right of ReArmory, in the Stats tab.");
    weapon_step(t, "Change the magazine",
                "Magazine is the number of shots before a reload. Set it to 30. The change is saved to the weapon file "
                "when you press Enter or leave the field.")
        .open("rearmory.show", STATS)
        .target("rearmory.field.ammo_clip_size")
        .missing("Magazine is on the right, in the Stats tab, under Ammo and handling. Scroll down if you do not see "
                 "it.")
        .action("Type 30 in Magazine and press Enter.")
        .on_state("rearmory.edited")
        .wait_state("rearmory.idle")
        .request("rearmory.set_key", "ammo_clip_size=30");
    weapon_step(t, "See what changed",
                "The stat chart turns the values into bars. It also calculates numbers that are not in the file, such "
                "as damage per second. It is the quickest way to notice that a weapon has become too strong.")
        .target("rearmory.stats")
        .missing("The stat chart is under the model. It appears when a weapon is open.");
    weapon_step(t, "Try an attachment",
                "A mod is a set of changes that the game applies on top of the base values, such as a bigger magazine. "
                "Tick Extended mag and watch the chart. This is only a preview and does not change the file.")
        .target("rearmory.mod_check.extended_ammo")
        .missing("Mods are on the lower left, under the weapon list. Extended mag is a row there.")
        .action("Tick Extended mag.")
        .on_state("rearmory.mod_applied")
        .press("rearmory.mod_check.extended_ammo")
        .wait_state("rearmory.mod_applied");
    weapon_step(t, "Check for mistakes",
                "Validate reads the whole weapon and looks for problems, such as a mod that does nothing. Use it "
                "before you share a weapon.")
        .target("rearmory.validate")
        .missing("Validate is in the bar at the top of ReArmory, on the right.")
        .action("Click Validate.")
        .on_click()
        .wait_state("rearmory.idle")
        .press("rearmory.validate");
    weapon_step(t, "Read the result",
                "The practice weapon has 1 deliberate warning: a mod with nothing in it. A warning is worth checking. "
                "An error should be fixed before you go on.")
        .open("rearmory.show", "lower=validation")
        .target("rearmory.validation")
        .missing("Validation is at the bottom of ReArmory. It shows results after you click Validate.");
    weapon_step(t, "Turn it into a mod",
                "Export mod writes a folder that the game can load as a mod. It asks for a new, empty folder. You do "
                "not need to click it now. Use it when your own weapon is ready.")
        .target("rearmory.export")
        .missing("Export mod is at the right end of the bar at the top of ReArmory.");
    t.step("You know the basics",
           "Open a weapon, change values, check the chart, validate and export. The other ReArmory tutorials cover "
           "each part in detail. Find them in the Tutorials menu in the menu bar.");
}

// --------------------------------------------------------------------------------------------------------------- weapons
RSR_TUTORIAL("rearmory.weapons", "rearmory", "Weapons and workspaces", "Find, create, copy and import weapons.")
{
    begin(t);
    weapon_step(t, "Your workspace",
                "Open chooses a workspace folder or a single weapon project. ReArmory remembers your workspace and "
                "opens it next time. The practice workspace is not remembered.")
        .target("rearmory.open")
        .missing("Open is in the bar at the top left of ReArmory.");
    weapon_step(t, "Other places weapons come from",
                "Sources lists extra folders to search. The game folder from Settings is included once you have set "
                "it. ReArmory finds the weapons in these folders and lists them with your own.")
        .target("rearmory.sources")
        .missing("Sources is in the bar at the top left of ReArmory.")
        .action("Click Sources.")
        .on_click()
        .press("rearmory.sources");
    weapon_step(t, "Add or remove a source",
                "Add folder adds a folder with weapon files. Remove takes a folder off the list, and Restore puts back "
                "a folder that was found automatically. None of these delete files.")
        .target("rearmory.sources_list")
        .missing("The list opens when you click Sources in the bar at the top.")
        .action("Look at the list, then press Next.");
    weapon_step(t, "Search",
                "With a game folder set, the list can be long. Type part of a name to shorten it. Clear the text to "
                "see everything again.")
        .open("rearmory.show", "search=;naming=")
        .target("rearmory.search")
        .missing("Search weapons is on the left, above the weapon list.")
        .action("Type pistol.")
        .on_edit()
        .type("rearmory.search", "pistol");
    weapon_step(t, "Open another weapon",
                "Click Practice Pistol. The model, the values and the chart all switch to that weapon. The pistol "
                "names no model, so its view stays empty.")
        .open("rearmory.show", "search=pistol;naming=")
        .target("rearmory.weapon.practice_pistol")
        .missing("Practice Pistol is a row in the weapon list on the left. Clear the search if it is hidden.")
        .action("Click Practice Pistol.")
        .on_state("rearmory.pistol_open")
        .press("rearmory.weapon.practice_pistol")
        .wait_state("rearmory.pistol_open");
    weapon_step(t, "Start a new weapon",
                "New creates a weapon from scratch. The button is in the bar at the top and also above the weapon "
                "list. Both do the same thing.")
        .open("rearmory.show", "search=;naming=")
        .target("rearmory.list_new")
        .missing("New is on the left, on the same line as Weapons.")
        .action("Click New.")
        .on_state("rearmory.naming_new")
        .press("rearmory.list_new")
        .wait_state("rearmory.naming_new");
    weapon_step(t, "Give it a name",
                "This is the file name of the weapon, not the name players see. Use only letters, digits and "
                "underscores, and do not start with a digit.")
        .open("rearmory.show", "search=;naming=new")
        .target("rearmory.name")
        .missing("The name field opens under Weapons on the left after you click New.")
        .action("Type practice_rifle.")
        .on_edit()
        .type("rearmory.name", "practice_rifle");
    weapon_step(t, "Create it",
                "Create makes the weapon folder in the workspace, here the practice workspace, and opens the weapon. "
                "Cancel closes the field without creating anything.")
        .open("rearmory.show", "search=;naming=new")
        .target("rearmory.create")
        .missing("Create is beside the name field on the left. It needs a valid name first.")
        .action("Click Create, or press Next to go on without it.")
        .on_state("rearmory.created");
    weapon_step(t, "Copy a weapon",
                "Duplicate copies the open weapon under a new name. This is the best way to start, because a working "
                "weapon already has the values the game needs.")
        .open("rearmory.show", "search=;naming=")
        .target("rearmory.duplicate")
        .missing("Duplicate is on the left, on the same line as Weapons.")
        .action("Click Duplicate.")
        .on_state("rearmory.naming_duplicate")
        .press("rearmory.duplicate")
        .wait_state("rearmory.naming_duplicate");
    weapon_step(t, "Name the copy or cancel",
                "Type a name and click Create to make the copy. You do not need one now, so click Cancel.")
        .open("rearmory.show", "search=;naming=duplicate")
        .target("rearmory.name_cancel")
        .missing("Cancel is beside the name field on the left. It closes the field.")
        .action("Click Cancel.")
        .on_click()
        .press("rearmory.name_cancel");
    weapon_step(t, "Import a TF|2 weapon",
                "Import TF|2 weapon copies a weapon file into your workspace as a project. The original is not "
                "changed. If the open weapon came from a source folder, the button copies that weapon and does not ask "
                "for a file. A real weapon file has many more values than this example.")
        .target("rearmory.import")
        .missing("Import TF|2 weapon is in the bar at the top of ReArmory.")
        .action("Click it and choose the practice file below, or press Next.")
        .path(CARBINE)
        .on_state("rearmory.created");
    t.step("Done", "You can now find, create, copy and import weapons. Next, learn what the values mean in Weapon values.");
}

// ---------------------------------------------------------------------------------------------------------------- values
RSR_TUTORIAL("rearmory.stats", "rearmory", "Weapon values", "Learn what each value does and how to read the chart.")
{
    begin(t);
    weapon_step(t, "The Stats tab",
                "Stats shows the base values. A field saves when you press Enter or leave it. There is no undo button, "
                "so note the old number before you experiment.")
        .open("rearmory.show", STATS)
        .target("rearmory.tab.stats")
        .missing("Stats is a tab at the top of the right side.");
    weapon_step(t, "Name",
                "Name is what players see. In a game weapon it is often a word that starts with #. That is a token, "
                "which the game replaces with text in the player's language. ReLocalize edits those texts.")
        .open("rearmory.show", STATS)
        .target("rearmory.field.printname")
        .missing("Name is at the top of the Stats tab, under Identity.");
    weapon_step(t, "Fire mode",
                "Fire mode sets what holding the trigger does. automatic keeps firing. semi-auto fires once per press. "
                "Class and Type above it set what kind of weapon the game treats this as.")
        .open("rearmory.show", STATS)
        .target("rearmory.field.fire_mode")
        .missing("Fire mode is in the Stats tab, under Identity.");
    weapon_step(t, "Near damage",
                "This is the damage of 1 hit at close range. Change it to 25 and watch the chart under the model.")
        .open("rearmory.show", STATS)
        .target("rearmory.field.damage_near_value")
        .missing("Near and far is in the Stats tab, under Damage. The left field is near.")
        .action("Type 25 in the left field of Near and far and press Enter.")
        .on_state("rearmory.edited")
        .wait_state("rearmory.idle")
        .request("rearmory.set_key", "damage_near_value=25");
    weapon_step(t, "Distance",
                "Damage drops with range. Up to the near distance, a hit does near damage. At the far distance, it "
                "does far damage. In between, it changes gradually from near to far. The numbers are game units, and 1 "
                "unit is about 1 inch.")
        .open("rearmory.show", STATS)
        .target("rearmory.field.damage_near_distance")
        .missing("Distance is in the Stats tab, under Damage.");
    weapon_step(t, "Headshots",
                "Headshot multiplies the damage of a hit to the head. 1.5 means 50 percent more damage. 1 means no bonus.")
        .open("rearmory.show", STATS)
        .target("rearmory.field.damage_headshot_scale")
        .missing("Headshot is in the Stats tab, under Damage.");
    weapon_step(t, "Fire rate",
                "Fire rate is the number of shots per second. Raising it by 10 percent raises damage per second as "
                "much as raising damage by 10 percent. Try 10.")
        .open("rearmory.show", STATS)
        .target("rearmory.field.fire_rate")
        .missing("Fire rate is in the Stats tab, under Ammo and handling. Scroll down if you do not see it.")
        .action("Type 10 in Fire rate and press Enter.")
        .on_state("rearmory.edited")
        .wait_state("rearmory.idle")
        .request("rearmory.set_key", "fire_rate=10");
    weapon_step(t, "Reload",
                "Reload is the time in seconds for a full reload. The fields after it are for a reload that was "
                "interrupted and continues from a later point, so their times are shorter.")
        .open("rearmory.show", STATS)
        .target("rearmory.field.reload_time")
        .missing("Reload is in the Stats tab, under Ammo and handling.");
    weapon_step(t, "Aiming",
                "ADS means aim down sights. ADS zoom holds the field of view while aiming, where a smaller number "
                "zooms in more, and the seconds it takes to get there. ADS out is the time it takes to leave the "
                "sights.")
        .open("rearmory.show", STATS)
        .target("rearmory.field.zoom_fov")
        .missing("ADS zoom is in the Stats tab, near the end of Ammo and handling.");
    weapon_step(t, "The chart",
                "The rulers show the values that matter in a fight. Damage falloff is a curve: left is close, right is "
                "far, and the line drops as damage drops. When mods are ticked, the chart includes their changes.")
        .target("rearmory.stats")
        .missing("The chart is under the model. It appears when a weapon is open.");
    t.step("Done", "Values that have no field here are in the full list, which the tutorial Every key and the file "
                   "explains.");
}

// ------------------------------------------------------------------------------------------------------------------ mods
RSR_TUTORIAL("rearmory.mods", "rearmory", "Mods and attachments", "Preview, edit and add mods for a weapon.")
{
    begin(t);
    weapon_step(t, "What a mod is",
                "A mod is a named set of changes inside the weapon file. The game switches it on when a player adds "
                "the attachment. ReArmory shows friendly names where it knows them, such as Extended mag.")
        .target("rearmory.mods")
        .missing("Mods are on the lower left of ReArmory, under the weapon list.");
    weapon_step(t, "Tick to preview",
                "Ticking a mod adds it to the preview and the chart. You can tick several to see them together. The "
                "file does not change.")
        .target("rearmory.mod_check.silencer")
        .missing("Suppressor is a row under Mods on the lower left.")
        .action("Tick Suppressor.")
        .on_click()
        .press("rearmory.mod_check.silencer");
    weapon_step(t, "Select to edit",
                "Click the name to select the mod without ticking it. The values it changes are then listed under the "
                "mods.")
        .target("rearmory.mod.extended_ammo")
        .missing("Extended mag is a row under Mods on the lower left.")
        .action("Click the name Extended mag.")
        .on_click()
        .press("rearmory.mod.extended_ammo");
    weapon_step(t, "What the mod changes",
                "Each row is a key and what happens to it. A key is the name of a value in the file. *1.15 multiplies "
                "the base value by 1.15. ++8 adds 8. --8 subtracts 8. A plain number replaces the base value.")
        .open("rearmory.show", "mod=extended_ammo;modadd=0")
        .target("rearmory.mod_sets")
        .missing("The list is under Mods on the lower left, once a mod is selected.");
    weapon_step(t, "Change an override",
                "Make the extended magazine bigger. Write ++12 to add 12 shots to the base magazine, whatever its size.")
        .open("rearmory.show", "mod=extended_ammo;modadd=0")
        .target("rearmory.mod_set.ammo_clip_size")
        .missing("ammo_clip_size is a row in the list under Mods. Select Extended mag first.")
        .action("Type ++12 beside ammo_clip_size and press Enter.")
        .on_state("rearmory.edited")
        .wait_state("rearmory.idle")
        .request("rearmory.set_mod_key", "ammo_clip_size=++12");
    weapon_step(t, "Add a key to the mod",
                "A mod can change any value of the weapon. Add key opens a small form where you name the value and its "
                "change.")
        .open("rearmory.show", "mod=extended_ammo;modadd=0")
        .target("rearmory.mod_add")
        .missing("Add key is on the line above the list of changes, on the lower left.")
        .action("Click Add key.")
        .on_state("rearmory.mod_adding")
        .press("rearmory.mod_add")
        .wait_state("rearmory.mod_adding");
    weapon_step(t, "Name the key", "A bigger magazine is heavier, so the weapon should take longer to raise. The key "
                                   "for that time is deploy_time.")
        .open("rearmory.show", "mod=extended_ammo;modadd=1")
        .target("rearmory.mod_key")
        .missing("The Key field opens under the mods after you click Add key.")
        .action("Type deploy_time in Key.")
        .on_edit()
        .type("rearmory.mod_key", "deploy_time");
    weapon_step(t, "Set the change", "*1.2 makes it take 20 percent longer. The base value itself is not changed.")
        .open("rearmory.show", "mod=extended_ammo;modadd=1")
        .target("rearmory.mod_value")
        .missing("The field Value or operator is beside Key.")
        .action("Type *1.2 in Value or operator.")
        .on_edit()
        .type("rearmory.mod_value", "*1.2");
    weapon_step(t, "Add it", "Add writes the key into the mod and saves the weapon file.")
        .open("rearmory.show", "mod=extended_ammo;modadd=1")
        .target("rearmory.mod_key_add")
        .missing("Add is beside the Value or operator field. It needs a key and a value.")
        .action("Click Add.")
        .on_state("rearmory.edited")
        .wait_state("rearmory.idle")
        .request("rearmory.set_mod_key", "deploy_time=*1.2");
    weapon_step(t, "Make a new mod",
                "New mod asks for a name and adds an empty mod. Fill it with Add key. The game only uses the mod if a "
                "script or an attachment switches it on by that name.")
        .open("rearmory.show", "naming=;modadd=0")
        .target("rearmory.new_mod")
        .missing("New mod is on the same line as Mods on the lower left.")
        .action("Click New mod.")
        .on_state("rearmory.naming_mod")
        .press("rearmory.new_mod")
        .wait_state("rearmory.naming_mod");
    weapon_step(t, "Create or cancel", "Type a name and click Create to add it, or Cancel to leave the weapon as it is.")
        .open("rearmory.show", "naming=mod")
        .target("rearmory.name_cancel")
        .missing("Cancel is beside the name field, under Mods.")
        .action("Click Cancel.")
        .on_click()
        .press("rearmory.name_cancel");
    t.step("Done", "You can now preview, edit and add mods. Untick a mod to go back to the plain weapon.");
}

// ------------------------------------------------------------------------------------------------------------------ keys
RSR_TUTORIAL("rearmory.keys", "rearmory", "Every key and the file", "See all values of a weapon and edit its text.")
{
    begin(t);
    weapon_step(t, "All keys",
                "The Stats tab shows the common values. All keys shows every value in the weapon file, including those "
                "that have no field.")
        .open("rearmory.show", KEYS)
        .target("rearmory.keys")
        .missing("The list is in the lower middle of ReArmory, in the tab All keys.");
    weapon_step(t, "Read a row",
                "Key is the name and Value is what the weapon uses. Changed by mods lists the mods that affect it. "
                "With a Season 3 game folder set, a last column says Known or Unknown, which tells you whether the "
                "game reads that key at all.")
        .open("rearmory.show", KEYS)
        .target("rearmory.keys")
        .missing("The list is in the lower middle of ReArmory, in the tab All keys.");
    weapon_step(t, "Filter", "A game weapon can have hundreds of keys. Type part of a key to find it.")
        .open("rearmory.show", KEYS)
        .target("rearmory.key_filter")
        .missing("Filter keys is on the line with the tabs All keys and Weapon file.")
        .action("Type damage.")
        .on_edit()
        .type("rearmory.key_filter", "damage");
    weapon_step(t, "Edit in the list", "Click a value and type a new one. It saves when you press Enter or leave the "
                                       "field, as in the Stats tab.")
        .open("rearmory.show", "lower=keys;filter=damage;add=0")
        .target("rearmory.key.damage_far_value")
        .missing("damage_far_value is a row in All keys. Clear the filter or scroll if you do not see it.")
        .action("Type 16 beside damage_far_value and press Enter.")
        .on_state("rearmory.edited")
        .wait_state("rearmory.idle")
        .request("rearmory.set_key", "damage_far_value=16");
    weapon_step(t, "Add a key", "Use this for a value that is not in the file yet.")
        .open("rearmory.show", KEYS)
        .target("rearmory.add_key")
        .missing("Add key is on the line with the tabs All keys and Weapon file, on the right.")
        .action("Click Add key.")
        .on_state("rearmory.adding")
        .press("rearmory.add_key")
        .wait_state("rearmory.adding");
    weapon_step(t, "The key", "Write the name exactly as the game knows it. For this example, use ammo_per_shot.")
        .open("rearmory.show", "lower=keys;filter=;add=1")
        .target("rearmory.new_key")
        .missing("The Key field opens above the list after you click Add key.")
        .action("Type ammo_per_shot in Key.")
        .on_edit()
        .type("rearmory.new_key", "ammo_per_shot");
    weapon_step(t, "Its value", "2 means that every shot uses 2 rounds.")
        .open("rearmory.show", "lower=keys;filter=;add=1")
        .target("rearmory.new_value")
        .missing("The Value field is beside Key.")
        .action("Type 2 in Value.")
        .on_edit()
        .type("rearmory.new_value", "2");
    weapon_step(t, "Add it", "Add writes the key to the file. Cancel closes the form.")
        .open("rearmory.show", "lower=keys;filter=;add=1")
        .target("rearmory.new_key_add")
        .missing("Add is beside the Value field.")
        .action("Click Add.")
        .on_state("rearmory.edited")
        .wait_state("rearmory.idle")
        .request("rearmory.set_key", "ammo_per_shot=2");
    weapon_step(t, "The file itself", "Weapon file shows the text that the game reads. It includes every field you "
                                      "changed.")
        .target("rearmory.tab.file")
        .missing("Weapon file is a tab in the lower middle, beside All keys.")
        .action("Click Weapon file.")
        .on_click()
        .press("rearmory.tab.file");
    weapon_step(t, "Write in the file",
                "Add a line at the top that starts with //. That is a comment, a note for people that the game skips. "
                "The tab shows a * while there is unsaved text.")
        .open("rearmory.show", "lower=file")
        .target("rearmory.text")
        .missing("The text is in the lower middle, in the tab Weapon file.")
        .action("Type a line that starts with // at the top.")
        .on_state("rearmory.text_changed")
        .request("rearmory.add_text", "My first note")
        .wait_state("rearmory.text_changed");
    weapon_step(t, "Save the text",
                "This text is the only thing here that you save by hand, with Save or Ctrl S. Save before you change a "
                "field, tick a mod or open another weapon, because those read the file again and discard unsaved text.")
        .open("rearmory.show", "lower=file")
        .target("rearmory.save")
        .missing("Save is in the bar at the top. It is dim when there is no unsaved text.")
        .action("Click Save.")
        .on_click();
    t.step("Done", "Use the fields for common values, All keys for the rest, and Weapon file for full control.");
}

// --------------------------------------------------------------------------------------------------------------- preview
RSR_TUTORIAL("rearmory.preview", "rearmory", "The model view", "Look at the weapon and play its animations.")
{
    begin(t);
    weapon_step(t, "World model and First person",
                "Most weapons have 2 models. World model is what other players see. First person is what you see in "
                "your own hands. The practice weapon uses the same crate for both.")
        .target("rearmory.segment.views.World model")
        .missing("World model is at the top left of the model view.")
        .action("Click World model.")
        .on_click()
        .press("rearmory.segment.views.World model");
    weapon_step(t, "Move around the model",
                "In Orbit, drag to turn the model and use the wheel to zoom. Free roam lets you fly through the view "
                "with the camera keys while you hold the look button.")
        .target("rearmory.segment.camera.Orbit")
        .focus("rearmory.viewport")
        .missing("Orbit is at the bottom right of the model view. It appears when a model is shown.")
        .action("Drag in the model view, then press Next.");
    weapon_step(t, "Frame", "If you lose sight of the model, Frame moves the camera so that the whole model fits.")
        .target("rearmory.frame")
        .missing("Frame is at the bottom right of the model view. It appears when a model is shown.")
        .action("Click Frame.")
        .on_click();
    weapon_step(t, "Camera settings", "Camera holds the camera speed and the switches for the grid and the axes.")
        .target("rearmory.camera")
        .missing("Camera is at the bottom right of the model view. It appears when a model is shown.")
        .action("Click Camera.")
        .on_click()
        .press("rearmory.camera");
    weapon_step(t, "Animations",
                "Idle, Fire, Reload and ADS play the matching animation. They need a model from the game's own "
                "packages, so they are dim for the practice crate. To use them, set a game folder in Settings and open "
                "a game weapon.")
        .target("rearmory.segment.anims.Idle")
        .missing("Idle is at the top of the model view.");
    weapon_step(t, "Game shaders",
                "When this is on, the model is drawn with its materials. When it is off, the model is drawn as a plain "
                "solid shape, which makes its form easier to judge.")
        .target("rearmory.game_shaders")
        .missing("Game shaders is at the top right of the model view.")
        .action("Click Game shaders to see the difference, then click it again to go back.")
        .on_click();
    weapon_step(t, "Bloom and Shadows",
                "Bloom adds a soft glow around bright parts. Shadows is dim because this preview does not draw them yet.")
        .target("rearmory.bloom")
        .focus("rearmory.shadows")
        .missing("Bloom is at the top right of the model view.");
    weapon_step(t, "Take the model to ReMDL",
                "Open in ReMDL opens the model file in the model module, where you can change it. It works when the "
                "model is a loose file, as it is here. It is dim for models inside game packages.")
        .target("rearmory.open_remdl")
        .missing("Open in ReMDL is at the top right of the model view.");
    t.step("Done",
           "With a game weapon in First person you also get Arms, where you choose the hands that hold it. Game models "
           "need a game folder in Settings.");
}

// ------------------------------------------------------------------------------------------------------------ references
RSR_TUTORIAL("rearmory.references", "rearmory", "Models and sounds", "Choose which models and sounds a weapon uses.")
{
    begin(t);
    weapon_step(t, "References",
                "A weapon file does not contain models or sounds. It only refers to them by name. The References tab "
                "lists those names.")
        .target("rearmory.tab.references")
        .missing("References is a tab at the top of the right side.")
        .action("Click References.")
        .on_click()
        .press("rearmory.tab.references");
    weapon_step(t, "Models",
                "World model holds the path of the model. The path starts at the game folder or at the weapon's own "
                "folder. The crate is a file inside the practice weapon's folder.")
        .open("rearmory.show", "right=references")
        .target("rearmory.ref.playermodel")
        .missing("World model is on the right, in the References tab.");
    weapon_step(t, "Look at it",
                "Preview shows this model in the middle. Use it to check that a path is correct before you rely on it.")
        .open("rearmory.show", "right=references")
        .target("rearmory.act.playermodel")
        .missing("Preview is beside World model in the References tab.")
        .action("Click Preview.")
        .on_click();
    weapon_step(t, "Sounds",
                "Fire sounds come in 2 versions: first person is what you hear, and third person is what others hear. "
                "Each is the name of a sound event. The practice names do not exist in the game, so they play nothing.")
        .open("rearmory.show", "right=references")
        .target("rearmory.ref.fire_sound_1_player_1p")
        .missing("Fire sound is on the right, in the References tab, under the models.");
    weapon_step(t, "Browse",
                "Browse lists the models or sounds that RUT found in your game, so you do not have to type names. "
                "Without a game folder in Settings there is nothing to list and the button is dim.")
        .open("rearmory.show", "right=references")
        .target("rearmory.browse.fire_sound_1_player_1p")
        .missing("Browse is at the right end of each row in the References tab.");
    weapon_step(t, "Back to the values", "The Stats tab shows the values again.")
        .target("rearmory.tab.stats")
        .missing("Stats is a tab at the top of the right side.")
        .action("Click Stats.")
        .on_click()
        .press("rearmory.tab.stats");
    t.step("Done", "To make your own sounds, use ReAudition. To make your own models, use ReMDL.");
}

// ----------------------------------------------------------------------------------------------------- check and publish
RSR_TUTORIAL("rearmory.publish", "rearmory", "Check, export and install", "Take a finished weapon into the game as a mod.")
{
    begin(t);
    weapon_step(t, "The target",
                "Target is the game that the weapon is for. It decides what Validate checks and what Export mod "
                "writes.")
        .target("rearmory.target")
        .missing("Target is in the bar at the top of ReArmory, on the right.");
    weapon_step(t, "Validate",
                "Validate checks the models and sounds, the keys and the mods. Checks against the game need a game "
                "folder in Settings and are left out without one.")
        .target("rearmory.validate")
        .missing("Validate is in the bar at the top of ReArmory, on the right.")
        .action("Click Validate.")
        .on_click()
        .wait_state("rearmory.idle")
        .press("rearmory.validate");
    weapon_step(t, "Findings",
                "Each row is Error, Warning or OK. With a game folder set, expect more rows here, because the practice "
                "sound names are not in the game. A wrong name in your own weapon looks the same.")
        .open("rearmory.show", "lower=validation")
        .target("rearmory.validation")
        .missing("Validation is at the bottom of ReArmory.");
    weapon_step(t, "Export mod",
                "This writes a complete mod folder: the weapon file, a mod.vdf that describes the mod, and a report. "
                "It asks where to put it. Choose a new, empty folder, because it does not overwrite other files.")
        .target("rearmory.export")
        .missing("Export mod is at the right end of the bar at the top.")
        .action("Click it to try, or press Next.")
        .on_state("rearmory.exported");
    weapon_step(t, "Install to game",
                "This goes further and puts the mod in your game folder. It needs a game folder in Settings. The "
                "tutorial never does this for you, and you should not install the practice weapon.")
        .target("rearmory.install")
        .missing("Install to game is in the bar at the top, on the right.")
        .action("Do not click it now. Press Next.");
    t.step("What happens when you install",
           "ReArmory first does a trial run that changes nothing. A strip then says how many files it would copy. Only "
           "Install in that strip copies them. If the mod is already there, the button is Replace and install, and it "
           "asks again.");
    weapon_step(t, "The status line",
                "The bottom line shows what ReArmory is doing. Messages about finished work and errors appear above "
                "the page. Dismiss closes them.")
        .target("rearmory.status")
        .missing("The status line is at the very bottom of ReArmory.");
    t.step("After installing",
           "ReDeploy lists the mods in your game. There you can switch a mod off, see conflicts and undo a change.");
}
} // namespace
