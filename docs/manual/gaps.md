# What is not known yet

[Back to the contents](README.md)

This page lists what this manual leaves open. Nothing here was guessed on the other pages.

## Not tested in the game

- NPC dropships and gunships that fly along a `path_track`.
- Most default values and limits. They were read from the game's code and files, not measured while playing. "Seen in the game" marks what was watched.
- The worked examples in [Units and formulas](units-and-formulas.md). They are calculated.
- The script examples. The functions were looked up in the game's scripts, but the examples were not run.
- Whether loose files of a mod that is turned off are still found by the game. The code says yes.

## Not known

- `sky_camera`: which key wins when `scale` and `skyscale` are both set.
- Weapon files: which value wins when 2 `#base` files of the same file set the same name.
- Trigger shapes: how many are possible above 64 groups with 128 planes.
- Zipline: exactly how `ZiplineAutoDetachDistance` sets the point where the player lets go.
- Native functions: 1180 in the [list](lists/native-functions.md) are marked "not checked" for the place where they run. 757 more are left out, because their form is not certain.

## Does not work

These were tried in the game and do not work yet:

- NPCs that rappel from a rope.
- The zipline gun. The rider hangs far from the rope.

## Not in this manual

- Files and settings of other seasons. They can differ.
- NPC Intellect. It has its own pages: [features](../npc_intellect_features.md) and [scripting](../npc_intellect_scripting.md).
