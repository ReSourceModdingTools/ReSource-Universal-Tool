// Camo tab tutorials. Contract: research/tutorials/API.md. Example pictures: app/tutorials/examples/repaint.
// Ids and the camo.load request: modules/ReDesign/camo/universal_camo_ui.inl. The practice camos take the place of the
// user's camo design until the tutorial ends and are never stored in the project.
#include "foundation/ui_tutorial.hpp"

#define PRACTICE_CAMOS                                                                                                 \
    "repaint/palette/practice_forest.dds repaint/palette/practice_night.dds repaint/palette/practice_sand.dds"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

Step load_step(Tutorial &t)
{
    return t.step("Load the practice camos",
                  "3 small pictures are added to the list, marked yours. Your own camos come back when the tutorial ends.")
        .target("camo.list")
        .missing("The list is under the model view.")
        .action("Click Do it for me.")
        .path("repaint")
        .on_state("camo.tried")
        .request("camo.load", PRACTICE_CAMOS)
        .wait_state("camo.ready");
}

RSR_TUTORIAL_LESSON("camo.tried", "Try a camo on")
{
    load_step(t);
}
RSR_TUTORIAL_LESSON("camo.ready", "Wait for the models")
{
    t.step("Wait for the models", "The models and camos of the installed game are read once. The status bar shows how far it is.")
        .on_state("camo.ready");
}

RSR_TUTORIAL("repaint.start", "repaint", "Start here", "Try a camo on a model, add your own and choose where it shows.")
{
    t.examples("repaint");
    t.step("What a camo is",
           "A camo is a pattern in the camo list of the game. A gun, Pilot or Titan with a camo skin can show every camo of "
           "the list, so a new camo needs 1 picture and no new materials.")
        .need("camo.ready", "The models of the installed game are needed.");
    t.step("Choose a model",
           "With camos shows the models that have a camo skin. All also shows the models that need a camo mask first.")
        .target("camo.models")
        .missing("The models are at the left. Leave full view to see them.");
    load_step(t);
    t.step("Add your own", "This card adds pictures from your PC. You can also drop pictures or a folder on the page.")
        .target("camo.add")
        .missing("Add your own is the first card of the list. Scroll the list to the top.");
    t.step("See it on the model",
           "Click a camo to try it on and click it again to take it off. Drag to turn the model, scroll to zoom.")
        .target("camo.view")
        .focus("camo.list")
        .missing("The model view is in the middle.");
    t.step("The camo mask",
           "The ticked materials show the camo. The game has a mask for each camo skin; change the ticks to make your own. "
           "A material needs a detail texture in its shader.")
        .target("camo.mask")
        .missing("The camo mask is at the right, under the selected camo.");
    t.step("Set the camo", "This gives the model the camo in your mod.")
        .need("camo.tried", "This step needs a camo on the model.")
        .target("camo.set")
        .missing("The button is at the bottom right. It reads Take off camo when the model already has this camo.")
        .action("Click Set as this model's camo.")
        .on_state("camo.worn");
    t.step("Save as mod",
           "Save as mod at the top right makes the mod: your camos, the camo of each model and the script that puts it on. "
           "It goes into the mods folder of your game, or into another folder that you choose. Saving again replaces your "
           "older one, and mods of other people stay as they are. It is off while this tutorial has the page. "
           "RePaint Companion has to be installed in the game.");
}
} // namespace
