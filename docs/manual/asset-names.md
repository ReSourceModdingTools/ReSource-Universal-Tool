# Names of converted and packed assets

[Back to the contents](README.md)

RUT gives the assets it converts or packs for a mod or a map a private name, so that they never replace an asset of the game or of another mod. These names are **deterministic**: the same source with the same settings gets the same name on every PC and in every build.

For you this means:

- Scripts that you give to others find the assets that somebody else built from the same sources.
- Building a mod again keeps its names. Scripts go on working.
- Another source, another option or another mod gives another name.

## What a name is made from

| Asset | Made from |
|---|---|
| Models and animation libraries | The source files of the game and the options of the conversion |
| Materials | The path in the source game and the files behind it |
| Recolored materials | The material behind it and what the look changes |
| Textures | The original file and the options |
| Shaders and shader sets | The source code and its options |
| Effects | The effect file, its parts, the assets it uses and the options |
| HUD widgets | The source |
| Assets of a map | What the source package holds |

The time, random values, folders on your PC and the other mods you have installed never play a part.

## What you have to do

- **Give each mod and map an ID of its own.** The ID is part of the names. 2 different mods with the same ID can get equal names.
- **Name your own models with care.** The file name of your own model is used as it is.
- **Build older mods again.** Mods made with RUT 1.7.0 or older can have names that were not deterministic. Build them again with their scripts, and change scripts of your own that hold an old name.

## Compare 2 builds

2 builds of the same mod are equal except for the time in each RPAK. The game stores it in bytes 8 to 15 of the file, so leave these out when you compare.
