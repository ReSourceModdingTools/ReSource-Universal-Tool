# ReSource Animation Tools

Blender add-on for animating with Titanfall 2 and Apex Season 3 rigs. Needs Blender 5.0 or later. The add-on is plain Python, so `resource_weapon_rig_tools/` is both the source and what you install.

It adds a ReSource tab to the sidebar of the 3D View:

- Character: control rigs for Pilots and Northstar.
- Weapon: merges a weapon into your rig.
- Parent Switch: changes what a bone follows without moving it.
- FK/IK Snapping: matches FK and IK controls.
- Export: builds the model (RMDL), animation (RSEQ) and rig (RRIG) for Season 3, into a folder or an installed mod. It can also start the game.

## Install

1. Copy the `resource_weapon_rig_tools` folder into Blender's `scripts/addons` folder. Keep its name, ReSource Universal Tool looks for it.
2. Turn on ReSource Animation Tools in Preferences > Add-ons.
3. The Export section asks once for `resource_universal.exe`. It uses your own installed game files; none come with the add-on.

## License

GPL 3.0 or later, see `resource_weapon_rig_tools/LICENSE`. FK/IK snapping is based on FK/IK Snapping Tools by Henry Jiang (GPL 3.0 or later).
