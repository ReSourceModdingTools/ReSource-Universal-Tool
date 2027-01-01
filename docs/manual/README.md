# RUT manual

The full facts for people who make maps and mods for Season 3 with RUT.

The Cheat Sheet in RUT has 1 line per fact. This manual explains the same subjects in full.

## Do something

Step by step, for each part of RUT:

| Page | What you can do |
|---|---|
| [First start and the main window](steps/getting-started.md) | Start RUT, and find modules, commands and the job log |
| [Making maps](steps/maps.md) | Build, light and test a map in ReBuild |
| [Finding and exporting](steps/find-and-export.md) | Find an asset and take it out |
| [Porting](steps/porting.md) | Bring assets from other games to Season 3 |
| [Packages and mods](steps/packages-and-mods.md) | Make RPAKs, and install mods |
| [Mods that come with RUT](steps/bundled-mods.md) | Install the mods made from Titanfall 1 and Titanfall 2 |
| [Models](steps/models.md) | Models and animations |
| [Materials](steps/materials.md) | Materials and textures |
| [Effects](steps/effects.md) | Particle effects |
| [Sound](steps/sound.md) | Sound events and banks |
| [Interface](steps/interface.md) | HUD widgets and menus |
| [Scripts and weapons](steps/scripts-and-weapons.md) | Scripts, weapon files and tables |
| [Interactions and scenes](steps/interactions-and-scenes.md) | Buttons, events and scripted scenes |
| [Projects and settings](steps/projects-and-settings.md) | Projects, folders and options |
| [Finding out what is wrong](steps/diagnostics.md) | Look into a crash or an error |
| [Test in a running game](steps/live-test.md) | Send commands and script code to a running game and read the answer |
| [Command line](command-line.md) | Run RUT without its window, and write networking scripts with ReSync |

[Controls and shortcuts](controls.md) has every key, in RUT and in the game.

## Look something up

| Page | What is in it |
|---|---|
| [Units and formulas](units-and-formulas.md) | Distance, angles, speed, damage, light and time, each with an example |
| [Entities](entities.md) | What each one needs, and how to connect them |
| [Triggers](triggers.md) | Areas that do something |
| [NPCs and navigation](npcs-and-navigation.md) | What an NPC needs to exist, move and fight |
| [Weapons](weapons.md) | Weapon files, mods and callbacks |
| [Light, sky, fog and sound](light-sky-sound.md) | The look and the sound of a map |
| [Script basics](script-basics.md) | How scripts load, wait and work together |
| [Script functions](script-functions.md) | The functions you need most, with examples |
| [Launch options, console and mod files](launch-and-console.md) | Testing, and how a mod is laid out |
| [Names of converted assets](asset-names.md) | Why converted and packed assets have the same name on every PC |
| [Names the game looks for](hardcoded-names.md) | Names chosen by Respawn, and what happens without them |
| [Fixed lists](hardcoded-lists.md) | Teams, damage types, slots, names of weapons and Legends |
| [Limits](limits.md) | How much fits |
| [What is not known yet](gaps.md) | What is open or not tested |

## Full lists

| Page | What is in it |
|---|---|
| [Entity classes](lists/entity-classes.md) | Every class |
| [Weapon settings](lists/weapon-settings.md) | Every setting of a weapon file |
| [Native functions](lists/native-functions.md) | Functions of the game itself |
| [Callback functions](lists/callback-functions.md) | Functions that tell you when something happens |
| [Constants](lists/constants.md) | Fixed names and their numbers |
| [Playlist settings](lists/playlist-settings.md) | Every setting of a playlist |
| [Commands](lists/commands.md) | Every command of RUT with its options |
| [Mods that come with RUT](lists/bundled-mods.md) | What each mod does and needs |

## NPC Intellect

- [Features](../npc_intellect_features.md)
- [Scripting](../npc_intellect_scripting.md)

## How to read this manual

- "Seen in the game" means that somebody watched it happen. Everything else was read from the game's code, scripts and files, or from RUT.
- "Not tested in the game" means that it should work, but nobody has watched it.
- "When not set" is the value that the game uses when you leave a setting out.
- Text `like this` is typed exactly as it stands.
- A unit is the length that maps are measured in. 1 unit is 1 inch.
- Everything is about Season 3. Other seasons can differ.
