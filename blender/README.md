# ReSource Animation Tools

Blender add-on for animating with Titanfall 2 and Apex Season 3 rigs, from setting up the rig to playing the animation in Season 3.

**The full pipeline requires [ReSource Universal Tool](../README.md) (RUT).** The add-on uses it to build, pack and install the game files. Without RUT you can still rig and animate, but not export.

| | Without RUT | With RUT |
|---|---|---|
| Control Rig Setup, Weapon, Parent Switch, FK/IK Snapping | Yes | Yes |
| Bone Orientation | No | Yes |
| Export models, animations and rigs (RMDL, RSEQ, RRIG) | No | Yes |
| Pack them into a mod, install it and start the game | No | Yes |
| Receive a weapon from RUT with its bones already merged | No | Yes |

## Requirements

- Blender 5.0 or later
- For the full pipeline: ReSource Universal Tool on Windows, set up with your own installation of Apex Season 3

No game files come with the add-on. It reads what it needs from your installed game.

## Install

1. Copy the `resource_weapon_rig_tools` folder into Blender's `scripts/addons` folder. Keep its name, RUT looks for it.
2. Turn on ReSource Animation Tools in Edit > Preferences > Add-ons.
3. In the 3D View, press N and open the ReSource tab.
4. If the Export section asks for it, choose `resource_universal.exe`. It only asks once.

The add-on is plain Python: the folder you install is also the source code.

## From Blender to the game

1. Save your .blend file. The mod and the animation are named after it unless you choose other names.
2. Set the scene's start frame, end frame and frame rate. The whole range is exported.
3. Close the game. A mod cannot be replaced while the game has its files open.
4. Select the armature, its control rig or 1 of its meshes. The Export section says which armature is exported and why.
5. In Export, tick Model, Animation or both, then press Export and Launch Game.

You don't have to bake. The final pose of every bone is written on every frame, so constraints, IK, drivers and parent switches are all included. Your scene is not changed.

The mod adds the files to the game, but does not make the game use them: a script, or a weapon or character that refers to them, still has to play the animation or spawn the model. The result box shows their paths.

## Export

| Setting | What it does |
|---|---|
| Selected or List | Exports what is selected in the 3D View, or every ticked asset of a list |
| Model | Exports the visible, ticked meshes of the armature |
| Collision | Players and bullets hit the model, see Collision below |
| Animation | Exports the motion of the armature |
| Camera perspective | First person or Third person, see below |
| Animations | Scene makes 1 animation of the scene's frame range. Actions makes 1 of every ticked action of the armature |
| Leave out bones | Takes bones out of the animation, see below |
| Props | Exports held objects on their own, see Props below |
| Name | Name of the animation in the game. Empty uses the name of the .blend file |
| Loop | The animation starts again when it ends, for idle and walk. Leave it off for animations that play once or that a script plays in a sequence. With Actions, every animation has its own switch |
| Format | Game files, or QC and SMD: the text files that ReMDL and StudioMDL build game files from |
| Export to | Where the files go, see below |

**Export to**

- Automatic mod: a mod named after the .blend file, installed and switched on.
- Mod with a name: the same, with a name you choose. Exports with the same name are added to the same mod, so 1 mod can hold many animations.
- Folder: the separate game files in a folder you choose. Nothing is packed or installed.

**Buttons**

- Export: builds the files and puts them where you chose.
- Export and Launch Game: also starts the game, with the launch options set in RUT.
- Save Rig Only: saves the selected armature as an `.rrig` file.

Select a mesh without an armature to export it as a model that doesn't move.

### Several assets at once

Choose List, select objects in the 3D View and press +. Tick what you want to export. Give assets the same group to tick them together and to save them in 1 folder of that name. Every asset keeps its own meshes, animations and camera perspective.

### Collision

Tick Collision for vehicles, doors and machines. The collision is made from the visible meshes, and every part moves with the bone it is weighted to most. Leave it off for characters and weapons.

The game only makes the model solid when the script that spawns it asks for it:

```
CreatePropDynamic( MODEL, origin, angles, SOLID_VPHYSICS )
```

The game moves at most 32 collision parts per model. With more bones than that, the smallest parts join the bone they are parented to. If more than 32 bones have a mesh but no parent, the export stops and says so.

### Remove bone from animation

Type the name of a bone, or click it with the eyedropper. Separate several names with commas. If the animation has the bone, it is taken out of the hierarchy and out of every frame. The bones below it get the closest remaining bone above it as their parent and are calculated again, so they move exactly as before. If the animation doesn't have the bone, nothing changes and the result says so.

The exported rig and model lose the bone too, because an animation needs exactly the bones of its rig. Parts of the mesh that followed it follow the closest remaining bone above it. An animation without one of Respawn's bones only plays on the exported rig, not on Respawn's models. Props keep the bones you chose for them.

For animation SMDs you already have, use Fix SMD files.

### Props

Tick Props to export weapons, knives and other held objects, each as a model, a rig and an animation that belong together. A prop only has its own bones: nothing of the hand, the arm or the rest of the armature comes along. The scene can have several props. All of them use the frame range, frame rate and animation name of the scene, so they stay in time with each other.

1. Select the mesh of the prop and press +. Select several meshes to make 1 prop of them. The bones that move the mesh are filled in.
2. Choose the bones that belong to the prop. With the eyedropper you click bones in the 3D View, or the part of a mesh that they move. Click a bone again to take it out. Enter or right click finishes, Esc cancels.
3. Held by is the armature that holds the prop, Attach to is the attachment you use in your script. The list shows the attachments of that model in your game. Model is only needed when the armature is not named after its model. Leave Held by empty for a prop that nobody holds.
4. Choose the rig:

| Rig | What the prop gets |
| --- | --- |
| My rig | Exactly the bones you chose |
| Respawn's rig | Exactly the bones of a rig in the game, the closest one or the one you choose. The result lists the bones that have another place or orientation than Respawn's |
| Root motion only | 1 bone that moves the whole prop |

If a bone is not chosen, its part of the mesh follows the nearest chosen bone above it. The result says which.

After the export the finished animation is played back and compared with the scene on every frame. The result shows the biggest difference in units. Parts that you left out of the rig count as a difference too.

In a script, create the prop, parent it to the attachment and play the animation. This is for the first person hands:

```squirrel
entity knife = CreatePropDynamic( $"mdl/blender/my_scene/knife.rmdl", <0,0,0>, <0,0,0> )
knife.SetParent( player.GetFirstPersonProxy(), "KNIFE", false, 0.0 )
knife.Anim_Play( "animseq/blender/my_scene/knife/my_animation.rseq" )
```

### Camera perspective

First person is the default: the animation is placed around the camera, like the game's own first person animations. The rig needs a bone called `jx_c_camera`, or the scene camera attached to one of its bones. Choose Third person for everything that is seen from outside.

### Arms cut open near the camera

The game does not draw what is closer to the camera than near Z, normally 7 units, so hands and weapons close to the camera are cut open. A script can change it with `player.SetAnimNearZ( value )`, from above 0 up to 16. Lower shows more, and Respawn uses 1 for close work. `player.ClearAnimNearZ()` goes back to normal.

It only counts while the player itself plays an animation, so give the sequence a third person animation as well as the first person one. The button in this part of the Export section copies a script that does all of it.

### Rigs

The model and its animations use 1 rig, which is exported with them. If the skeleton is built on one of Respawn's, their bones keep the game's own rest pose and hierarchy, also when you stood the rig up, put it in a T-pose or removed parents in Blender. Your own skeletons keep the rest pose and hierarchy they have in Blender.

An animation without a model can also be made for a rig that is already in the game. Untick Model, open Leave out bones and tick **Only Respawn's bones**. The animation then has exactly the bones of that rig, in the same order and with the same parents: your extra bones are left out, and missing ones are added in the rig's rest pose. The pose stays the same, because every line is calculated from the final position of the bone. This matters because an animation with 1 bone more or less than its rig crashes the game. The closest rig is used unless you choose one, and rigs from your installed mods are included.

If you change the rig later, older animations in the same mod no longer fit. They are taken out, and the result box lists which ones to export again.

- At most 256 bones, a limit of the game.
- Bone names use plain letters and numbers. 2 names that differ only in capital letters count as the same name.
- Bone scale is not exported.
- Vertices without weights follow the first bone.

### Fix SMD files

For animation SMDs you already have, also from other add-ons. An animation only plays on a rig with exactly the same bones, so this gives the file the bones and hierarchy of a rig in the game. Open Fix SMD files, choose the rig or leave the field empty for the closest one, then choose 1 or more files. The result says which rig was used. The fixed file is saved beside the original with `_respawn` at the end of its name. The original file is not changed.

Remove bone from animation is there too. To only remove bones and leave the rest of the file as it is, turn off Match a rig in the game. That file is saved with `_removed` at the end of its name.

### Materials

- A Blender material with the name of a game material for characters or weapons (skinned, `_sknp`) uses the game's own. If several share a short name, use the whole path as the name.
- The game's materials for props and level geometry only work on those. Give the Blender material the images to get a new one.
- Any other material is made new from its Principled BSDF node: Base Color, Roughness, Metallic, Normal and Emission, as images or plain values.
- Only 1 image is used per input. If several nodes are mixed, bake them to 1 image first.
- Normal maps are read as OpenGL unless the Normal Map node is set to DirectX.
- Materials whose name starts with `tools` are left out, because they are invisible in the game.

The result box says which materials are new, which images are missing on disk, and which materials only show in certain levels or need another mod to stay on.

## Control Rig Setup

An imported character only has the bones of the game. A control rig gives it handles that are easy to animate. Select the character's armature, then choose 1 of 2 ways.

**I need a control rig**: choose Auto Detect, Pilot or Northstar, then press Generate Control Rig. The imported skeleton is kept. The switches between FK and IK are in the FK/IK Snapping section.

**I have my own control rig**, in the same scene, in a T-pose and called `ArmatureCustom`:

1. Convert A-Pose to T-Pose. This changes the skeleton's rest pose together with its meshes and removes the bone parents.
2. Connect to ArmatureCustom. The skeleton now follows your control rig.

## Weapon

Merges a weapon's bones into your character's rig, so 1 rig animates both.

1. Choose the 3 armatures. Weapon is the imported weapon, In-engine skeleton is the one that deforms the arms, and Custom Armature is your control rig.
2. Bake rest pose stands the weapon upright and removes its reference animation.
3. Remove Humanoid Bones is optional. It removes the arm and body bones that came with the weapon.
4. Merge and bind copies the bones the weapon uses into both rigs and links each one to its controller.

Under Options, Upright method sets how the weapon is stood up, and Keep backups keeps hidden copies of the original armature and meshes.

When RUT sends a weapon to Blender, it can do this merge for you.

## Parent Switch

Changes what a bone or object follows without moving it, for example a magazine that goes from the weapon to the hand. It works with Child Of constraints: add 1 for every parent you want to switch between.

1. Select the bone in Pose Mode and go to the frame of the switch.
2. Click the new parent in the list, or World (no parent).

The motion stays the same and the keys are set for you.

| Options | What it does |
|---|---|
| Lasts: Until Next Switch | The switch lasts until the next one |
| Lasts: Frame Range | The switch lasts from Start to End. Restore After Range then returns to the old parent |
| Correct: Existing Keys | Corrects only the frames that have keys, so the curves stay easy to edit |
| Correct: Every Frame | Keys every frame. Use it when the motion between keys must match exactly |
| Hold Frame Before | Keys the old parent 1 frame before the switch, so earlier motion doesn't drift |
| Stay in Place When I Edit a Parent | The bone doesn't move when you change a Child Of constraint by hand. Poses you have not keyed yet are kept |
| Key It Too | Also keys that correction when the bone is animated or Auto Keying is on |

Remember Motion: Remember stores how the selection moves from Start to End. Change the parents or constraints, then press Bring Back to get the same motion back.

## FK/IK Snapping

FK: you turn each bone of the limb. Good for swinging. IK: you move the hand or foot and the limb follows. Good for holding and standing. The pictures in the panel show both.

- On a rig made with Generate Control Rig, click the switch of a limb. The pose stays the same.
- On your own rig, press Move FK controls to IK pose or Move IK controls to FK pose before you switch, so the limb doesn't jump. Key the controls afterwards.

For your own rig, enter the bone names of each arm and leg under Bone Settings: 3 FK bones, 3 deformation bones, the IK target and the IK pole.

## Bone Orientation

Checks that every bone of a deformation armature is turned like the real one in the game. It needs RUT and the installed game.

1. Select the deformation armature, not the control rig.
2. Press **Test Bone Orientation**. It changes nothing. Leave the rig field empty to use the closest rig, or choose the rig that the armature is for.
3. Every wrong bone is listed with how far it is turned. Select one to see what to do: Rotate, Roll and Tail are the values to enter in Edit Mode. **Select in Edit Mode** selects it and sets the right pivot and axes.
4. Or press **Fix This Bone** or **Fix All**.

- Only orientation counts. Bones can be anywhere, and a fix never moves the head of a bone.
- Which way the whole armature faces, its size and Blender's own bone axes don't matter. The export handles them.
- The T-pose from Convert A-Pose to T-Pose doesn't count as wrong.
- When you rotate a bone by hand, set its Roll afterwards: Blender's Edit Mode doesn't turn the roll along correctly.
- Fix bones before you animate. A new rest pose changes the animations already made on that armature.
- Differences up to 0.5° are ignored, because Blender can't store every orientation more exactly than that.

## When something goes wrong

| Message | What to do |
|---|---|
| Choose resource_universal.exe first | Choose it at the top of the Export section |
| ... is the control rig | Select the armature named in the message |
| A file of ... is in use | Close the game, then export again |
| The game already has a mod called ... | That mod was not made by this add-on. Choose another name |
| First person needs a bone called jx_c_camera | Add the bone, attach the scene camera to the rig, or choose Third person |
| No animation of ... is ticked | Tick 1 in the list of animations, or choose Scene |
| Images missing on disk | File > External Data > Find Missing Files, then export again |
| No rig in the game matches ... | Choose the rig yourself. The skeleton may have been changed too much to recognize |
| No rig in the game has bones with these names | A skeleton of your own has nothing to match. Otherwise give the bones the names of the game |
| This armature doesn't have the bones of ... | Choose another rig in Bone Orientation, or leave the field empty |
| The rig changed, export these animations again | Export the listed animations again to the same mod |

## License

GPL 3.0 or later, see `resource_weapon_rig_tools/LICENSE`. FK/IK snapping is based on FK/IK Snapping Tools by Henry Jiang (GPL 3.0 or later).
