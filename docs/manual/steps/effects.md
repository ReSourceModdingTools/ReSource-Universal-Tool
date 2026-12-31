# Particle effects

ReIgnite makes and edits particle effects.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md).

## Jobs on this page

- [Build your first effect](#build-your-first-effect)
- [Elements and child links](#elements-and-child-links)
- [Operators in detail](#operators-in-detail)
- [Materials and packages](#materials-and-packages)
- [Judge it in the preview](#judge-it-in-the-preview)
- [Check and save](#check-and-save)

## Build your first effect

Start with an empty effect and add 1 rule at a time until it looks like a fountain.

1. **What we will build.** An effect needs 3 things before you can see it: something that makes particles, a lifetime, and something that draws them.
2. **New effect.** Click the New effect card. The start page has a card for a new effect, and the File menu has the same command. Nothing is written to disk until you save.
3. **Name it.** Type `my_first_effect`. The name identifies the effect inside a package. Use lowercase letters and underscores so it is easy to type in scripts.
4. **Pick a template.** Click Blank. The list holds templates, ready-made starting points such as sparks or a smoke plume. With nothing open, 1 click creates the effect.
5. **Nothing to see yet.** The new effect has 1 empty element with no rules, so the preview stays empty. The Issues tab also tells you that nothing draws the particles.
6. **Open the list of operators.** Click Add operator. Operators are the rules of an element. Add operator opens the list of them. Click one to select it, then use the Add button, or double-click it.
7. **Make particles.** Double-click `emit_continuously`. Emitters create particles. `emit_continuously` makes a steady stream, set as a number of particles per second. `emit_instantaneously` makes them all at once, as in an explosion.
8. **Draw particles.** Search for sprites, then double-click `render_animated_sprites`. Renderers draw the particles. `render_animated_sprites` draws each one as a sprite, a flat picture in the air. Use the search box to find an operator by name.
9. **Give them a lifetime.** Double-click Lifetime Random. Initializers set the starting values of each new particle. Lifetime Random decides how many seconds it lives, a random time between 2 numbers.
10. **Longest life.** Set `lifetime_max` to 1.8. `lifetime_max` is the longest lifetime in seconds. It starts at 0, which is too short to see once a rule removes old particles. Drag sideways to change a number, or double-click to type it.
11. **Shortest life.** Set `lifetime_min` to 1.2. `lifetime_min` is the shortest lifetime. A gap between the 2 numbers looks natural, because the particles do not all vanish together.
12. **Remove old particles.** Double-click Lifespan Decay. The group called Operators acts on particles throughout their life. Lifespan Decay removes a particle when its lifetime is over. Without a rule like this, old particles are not removed.
13. **Set the size.** Double-click Radius Random. Radius Random sets the size of each particle. The radius is the distance from its middle to its edge, in game units.
14. **Bigger drops.** Set `radius_max` to 4. `radius_max` is the largest radius a particle can start with. A changed field turns gold, so you can see at a glance what is no longer at its default.
15. **Send them out.** Double-click Position Within Sphere Random. Right now every particle appears at the same point and stays there. Position Within Sphere Random places new particles inside a ball and can give them a starting speed.
16. **A wider start.** Set `distance_max` to 24. `distance_max` is how far from the middle a particle may appear. A small number keeps the source tight, and a large one makes a cloud.
17. **Let them move.** Double-click Movement Basic. Movement Basic moves the particles every frame. It also holds gravity, the pull that makes them fall, and drag, which slows them down.
18. **Add gravity.** Set the third number of gravity to -120. gravity has 3 numbers: X and Y are sideways, and Z is up. A negative Z pulls particles down, and a positive Z makes them rise like smoke.
19. **Fade them.** Double-click Alpha Fade and Decay. Alpha is how solid a particle looks: 1 is solid and 0 is invisible. Alpha Fade and Decay fades each particle in and out during its life, so none appears or vanishes abruptly.
20. **Undo a change.** Click Undo. Every edit can be undone, so try things freely. Hover over the button to read what it will undo.
21. **Bring it back.** Click Redo. Redo repeats the change you just undid.
22. **Your first effect.** You built a working effect from 8 rules. So far it is only in memory. To keep it, use File, then Save JSON as, and choose a folder of your own.

## Elements and child links

Add, copy, order and connect the layers of an effect.

1. **Why effects have layers.** A campfire has flames, smoke and sparks. Each looks and moves differently, so each is its own element. The effect plays them together.
2. **Add an element.** Click the plus button above the list. The plus button adds an empty element at the end of the list.
3. **Name the element.** Click in Name, type a name and press Enter. A clear name helps you find a layer later. Give every element its own name, because the effect check warns about 2 with the same name.
4. **Max particles.** Set Max particles to 100. Max particles is the most particles this element can have alive at once. Too low leaves gaps in the effect, and too high wastes memory in the game. It may not be 0.
5. **Copy an element.** Right-click the card and choose Duplicate element. Copying is the fastest way to make a variation. Right-click any element card for its menu, or use the Edit menu at the top.
6. **Change the order.** Right-click the copy and choose Move up. Drag an element card onto another to move it, or use Move up and Move down in the right-click menu. Child links follow the element when it moves, so nothing breaks.
7. **Delete an element.** Right-click the copy and choose Delete element. Delete selection in the Edit menu removes the selected element or operator. Undo brings it back.
8. **What a child link is.** A child link lets 1 element start another. The first is the parent and the second is the child.
9. **Look at the links.** This list has every element that the water starts. The first box is the child. Lights after is the delay in seconds after the parent starts.
10. **Add a child link.** Click Add child link. A new link points to the first element. You then choose the right target.
11. **A link to itself is wrong.** The new link points to the first element, which is this one. ReIgnite gives it a red edge, because an element that starts itself would never end. The check lists it as an error.
12. **Choose the target.** In the last link, open the list and pick splash or the mist. Open the list and choose the element to start.
13. **Set the delay.** Drag the number Lights after to about 0.3 s. A short delay can make an effect feel natural, such as smoke that follows a flash.
14. **Flags, order and removal.** Flags is a raw number from the file. Leave it as it is unless you know what it means. The arrows change the order of the links, and the last button removes one.
15. **Layers done.** You can now add, name, copy, order and connect elements.

## Operators in detail

The 6 groups of rules, how to edit their fields, and what dropped at load means.

1. **Rules in 6 groups.** Every operator belongs to 1 of 6 groups, which decides when the rule runs. The Stack gives each group its own colour and column.
2. **Emitters and Initializers.** Emitters create particles. Initializers run once for each new particle and set how it starts: its place, speed, size, colour and lifetime.
3. **Operators and Renderers.** The group Operators runs again and again while a particle lives. It handles movement, fading, growth and removal. Renderers decide what is drawn: a sprite, a trail, a rope, a model or a light.
4. **Forces and Constraints.** Forces push particles, such as turbulence or a pull towards a point. Constraints limit where particles may go, such as staying in a box or stopping at a wall. Both need Movement Basic to have an effect.
5. **Select an operator.** Click `emit_continuously`. Click an operator in the Stack to open its fields in Properties. A field is 1 setting of the operator.
6. **Change a field.** Set `emission_rate` to 120. `emission_rate` is how many particles appear each second. A higher number makes a thicker stream. Watch the particle count in the preview.
7. **What does a field do?** Hover over a field name to read what is known about it, its default and its place in the file. Fields that cannot be edited safely are grey.
8. **Reset a field.** Click R at the right end of `emission_rate`. A gold field means the value is not the default. The R button at its right end restores the default.
9. **All the fields.** Properties shows every field of the operator. Scroll down to see the rest. Here they include the starting speed of the particles.
10. **About this operator.** At the bottom, About this operator explains what the rule does and which values it reads and writes. Notes in yellow mark parts that are not understood yet.
11. **Schema confidence and raw data.** The schema is ReIgnite's description of the fields. Schema confidence tells you how certain it is. Raw data shows the bytes for experts and is read only. An operator without a schema shows only raw data.
12. **Copy an operator.** Right-click the operator and choose Duplicate. Right-click an operator in the Stack to open its menu.
13. **Order inside a group.** Right-click the selected copy and choose Move up. The operators in a group are listed in order. Use Move up and Move down in the same menu, or drag an operator onto another. You can also drag it to the same group of another element.
14. **Remove an operator.** Right-click the selected copy and choose Delete. Delete in the same menu removes the rule. Undo brings it back.
15. **Reading the list of operators.** The grey words behind each name are the schema confidence. The red words dropped at load mean the game has no code for that operator in that group and skips it. You can still add it, but it does nothing in the game.
16. **Dropped operators in an effect.** An effect from another game can hold operators that this game does not know. They are red in the Stack, and Properties shows a warning.

## Materials and packages

Where a particle's picture comes from and how to load real ones.

1. **What a material is.** A texture is a picture. A material is an asset that says which textures to use and how to draw them, for example glowing or see-through. An element names 1 material, and all its particles use it.
2. **The Material field.** This is the name of the material, not a file on your disk. The material must exist in a package the game loads. ReIgnite does not store pictures in the effect.
3. **Change the material.** This step only practises the edit.
4. **When a material is missing.** Click the Issues tab at the top of Properties. The Issues tab says which material was not found in the loaded packages. The placeholder is only for the preview and is never saved.
5. **Loaded packages.** Click the package name or count. To show real materials, ReIgnite needs the package that holds them. The package name or count at the top opens the list of loaded packages.
6. **Add RPak.** Add RPak asks for a package file and loads it for viewing. The file is only read. If you added none here and ReSearch already has packages open, ReIgnite uses those. You do not need to click anything now.
7. **Auto-load common.rpak.** Many effects use materials from common.rpak, a package that comes with the game. With this on, ReIgnite loads it for you when it can find the game folder. Without the game there is nothing to load.
8. **Clear.** Clear removes the packages you added here from the list. The files stay on your disk.
9. **Open an effect from a package.** In the File menu, Open from loaded packages lists every effect in the loaded packages. Search by name, select one and click Open. Add to current document puts it beside the effect you have open. Open PCF of TF|2 converts particle files of Titanfall 2 to a new RPAK and opens it.

## Judge it in the preview

Camera, time, light and bloom. None of them changes the effect.

1. **Look around with Orbit.** Orbit turns the camera around the effect. Hold the right mouse button and drag to turn, and use the wheel to zoom.
2. **Fly.** Click Fly. Fly moves the camera freely, as in a game. Hold the look button shown in the status bar, then use W, A, S and D to move and Q and E to go up and down.
3. **Back to Orbit.** Click Orbit. Orbit suits most effects, because the effect stays in the middle.
4. **Tools on the preview.** This row opens Control points, Lighting, Environment, Bloom, Visualization and Weapon view. Fit, in the bar above, moves the camera so the whole effect is in view. Use it when you lose sight of the effect.
5. **Slow it down.** Drag it to about 0.25x. This number is the playback speed, and 1.00x is normal. A slow preview shows problems you would otherwise miss. Right-click the number to return to normal.
6. **Restart and Loop.** Click Restart, the round arrow after Play. Restart plays the effect from the beginning. Loop repeats it when it ends, which helps with short effects such as an explosion.
7. **Go to any moment.** Drag along the fuse to move through time. Pause first if you want to stay at 1 moment.
8. **Particle seed.** Effects use random numbers. The seed decides which ones the preview uses, so the same seed looks the same each time. The game uses its own random numbers.
9. **Preview window.** An effect that never ends has no length of its own. Window sets how many seconds the preview plays before it starts over.
10. **Lighting.** These settings change the light in the preview scene. Ambient light comes from everywhere, Key light is the main light with a direction, and Fill light softens the shadows. Try the sliders.
11. **Environment.** Reflections need surroundings. A cubemap is a picture of the surroundings in every direction. ReIgnite makes a simple studio cubemap, and uses a real one when a loaded package has it.
12. **Bloom and exposure.** Bloom is the glow around bright parts. Bloom threshold sets how bright a part must be to glow, Bloom strength how much it glows and Bloom radius how far. Exposure is the brightness of the whole view.
13. **Visualization.** These sliders change the size, brightness and tint of the particles in the preview only. Set them back to normal before you judge an effect, or it will look different in the game.
14. **Control points.** A control point is a position the game gives to the effect, such as the end of a gun barrel. This panel lists the operators that use one and how. Click an operator to edit it.
15. **Only a preview.** Nothing you set here is written into the effect. Always make the final test in the game, because its lighting and materials decide the final look.

## Check and save

Find mistakes with Issues, save your work and put an effect into a copy of a package.

1. **Open an effect with mistakes.** ReIgnite checks an effect after every edit, so you can find problems before you test in the game.
2. **The Issues list.** Errors are red and must be fixed. Warnings are yellow and mean something may not work as you expect. Notes are grey.
3. **Jump to a problem.** Click the red line in the list. Click a line to select the part it describes. The error here says that Max particles is 0, so the element has no room for a single particle.
4. **Fix the error.** Set Max particles to 64. Give the element room for its particles.
5. **Fix the double name.** Click in Name, type a name and press Enter. Both elements have the same name, so you cannot tell them apart.
6. **Remove what the game skips.** Right-click the red operator and choose Delete. Movement Basic was placed in Forces, where the game has no such rule. It is red in the Stack. The game would skip it, so remove it.
7. **The Log.** The Log keeps the messages of this session, such as what was saved and what failed. Look here when something does not work.
8. **Save as JSON.** Click Save JSON. JSON is your working copy. It keeps everything and is easy to back up. For a new effect, ReIgnite asks for a file name.
9. **Now the package.** The game does not read JSON. It needs the effect inside a package.
10. **2 ways to a package.** Save RPak in the File menu writes a new package with only your effects. Save into RPak takes an existing package and replaces only the effects with the same GUID, so everything else stays.
11. **The source package.** Save into RPak opens this panel. The box holds the package to start from. For your own work, choose one with Browse...
12. **Copy or overwrite.** Save as a copy writes a new file and leaves the source alone, which is the safe choice. Overwrite the original package changes the source itself.
13. **If you ever overwrite.** Close the game first. Keep a backup saves a copy beside the source, with .rut-backup at the end, only the first time. ReIgnite asks once more before it writes.
14. **Effects that are new.** With this on, an effect whose GUID is not in the package is added. With it off, only effects that are already there are replaced.
15. **Write the copy.** Click Save copy..., paste your path and save. A window asks for the output file. ReIgnite writes the new package there and changes nothing else.
16. **The result.** The report shows where the file is and how many effects were replaced and added. Read any warnings it lists.
17. **Load in ReSearch.** ReSearch is the module that browses packages. This button loads the new package there, so you can check what is inside. Click it if you like, or go on.
