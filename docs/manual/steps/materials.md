# Materials, shaders and colours

ReDesign makes materials, ReShader makes shaders, and RePaint puts camos on models. The Parameters tab of ReShader, Buffers on this page, edits the values a material sends to its shader.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md).

## Jobs on this page

- [ReDesign: around the window](#redesign-around-the-window)
- [ReDesign: start from a reference](#redesign-start-from-a-reference)
- [ReDesign: fill texture slots](#redesign-fill-texture-slots)
- [ReDesign: inspect a texture](#redesign-inspect-a-texture)
- [ReDesign: use the preview](#redesign-use-the-preview)
- [ReDesign: name the material and choose its shader](#redesign-name-the-material-and-choose-its-shader)
- [ReDesign: change the parameters](#redesign-change-the-parameters)
- [ReDesign: render states](#redesign-render-states)
- [ReDesign: the Textures tab](#redesign-the-textures-tab)
- [ReDesign: make a particle material from start to finish](#redesign-make-a-particle-material-from-start-to-finish)
- [ReDesign: opaque materials](#redesign-opaque-materials)
- [ReDesign: validate, save and pack into RPAKs](#redesign-validate-save-and-pack-into-rpaks)
- [ReDesign: keep work as a design](#redesign-keep-work-as-a-design)
- [ReDesign: menus, keys and log](#redesign-menus-keys-and-log)
- [ReShader: around the window](#reshader-around-the-window)
- [ReShader: your first shader](#reshader-your-first-shader)
- [ReShader: find effects](#reshader-find-effects)
- [ReShader: work with effects](#reshader-work-with-effects)
- [ReShader: change values exactly](#reshader-change-values-exactly)
- [ReShader: connect effects](#reshader-connect-effects)
- [ReShader: use a texture](#reshader-use-a-texture)
- [ReShader: make it move](#reshader-make-it-move)
- [ReShader: use the preview](#reshader-use-the-preview)
- [ReShader: compile and check a shader](#reshader-compile-and-check-a-shader)
- [ReShader: export and use the shader](#reshader-export-and-use-the-shader)
- [ReShader: the light of TF|2 for Season 3](#reshader-the-light-of-tf2-for-season-3)
- [ReShader: arrange the window](#reshader-arrange-the-window)
- [ReShader: read the code](#reshader-read-the-code)
- [ReShader: shader files](#reshader-shader-files)
- [ReShader: messages and what to do](#reshader-messages-and-what-to-do)
- [ReShader: shortcuts](#reshader-shortcuts)
- [RePaint: put a camo on a model](#repaint-put-a-camo-on-a-model)
- [Buffers: change the parameters of a material](#buffers-change-the-parameters-of-a-material)
- [Buffers: find parameters and make room](#buffers-find-parameters-and-make-room)
- [Buffers: edit every kind of parameter](#buffers-edit-every-kind-of-parameter)
- [Buffers: start from a saved .uber file](#buffers-start-from-a-saved-uber-file)
- [Buffers: save parameters](#buffers-save-parameters)
- [Buffers: preview the parameters](#buffers-preview-the-parameters)

## ReDesign: around the window

The parts of the page and the 3 kinds of material.

1. **What ReDesign does.** ReDesign makes materials. A material tells the game how to draw a surface: which pictures to use, how shiny it is and which shader draws it.
2. **The 4 parts of the screen.** Your reference materials are on the left and the preview is in the middle. The texture slots are along the bottom and the settings are on the right.
3. **Reference materials.** This list is called "Materials". Each row is a reference, a finished material you can start from. ReDesign copies its settings, so you do not have to know every value yourself.
4. **The preview.** Hold the left mouse button on the ball and drag to turn it. This ball shows your material, so you can judge its colour, bumps and shine.
5. **Texture slots.** A texture is a picture that is applied to a surface. A slot is a numbered place where the shader looks for a texture. The small label shows how many slots are filled.
6. **Look at 1 texture.** Click the slot named "Normal". A filled slot shows a small copy of its picture. Click it to open the picture in the inspector and check it closely.
7. **Settings.** The settings have 4 tabs: "Material and parameters", "Render states", "Textures" and "Advanced and log". Hover over an icon to read its name.
8. **3 kinds of material.** "Material" is the full editor for every type. "Particle" makes a simple glowing effect material from 1 picture. "Opaque" makes a solid surface for rigid models from a shader you already have.
9. **Check and save.** "Validate" looks for mistakes without making a project. "Pack into RPAKs" makes the project and then an RPAK, the package file the game loads.

## ReDesign: start from a reference

Find, load and reset a reference material.

1. **Why start from a reference.** A material holds many technical values. A reference gives you a working set to copy, so you only change what you need.
2. **Find a material.** Type "ptcu" in "Filter". "Filter" keeps only the rows whose name or type contains your text. "ptcu" is one of the particle types.
3. **Read the types.** Every material has a 4 letter type. The first 3 letters say what it is drawn on: "rgd" for rigid models, "skn" for skinned models that bend, "wld" for the world and "ptc" for particles. The type must suit the shader and the object you use it on.
4. **Clear the filter.** Delete the text in "Filter". An active filter hides rows, so a material can seem to be missing. Clear the text to see the whole list again.
5. **Load from the list.** Click a row to load it. ReDesign copies its name, type, drawing settings and slot layout. Pictures you already chose for a slot stay there. The small row pictures come from the game packages, so they can be missing without a game install.
6. **Load from a file.** The folder icon, "Open material file", loads a reference from a JSON file. JSON is plain text that stores named values.
7. **Load from the settings.** The "Render states" tab also has a "Open material file" button. It opens the same file window, which helps when the reference list is hidden or says "No material has this name".
8. **Load from the menu.** "Open material file..." in the "Material" menu does the same. It works even when both side panels are hidden.
9. **See what changed.** Click the "Render states" tab. The settings now hold the values from the reference. You can edit them freely, because the reference file itself never changes.
10. **Go back to the reference.** Click "Reset to the game material". "Reset to the game material" returns the render states to the loaded values. It does not touch names or textures.

## ReDesign: fill texture slots

Learn the roles and put your pictures in the right slots.

1. **What a slot is.** The material's shader is the program that runs on the graphics card and draws this surface. It finds its pictures by slot number: slot 0, slot 1 and so on. Each picture must therefore be in the right slot.
2. **What the roles mean.** "albedo" is the plain colour. "normal" stores surface directions, so small bumps catch the light. "gloss" says how smooth the surface is, and "specular" how strongly it reflects. "ao" darkens creases where little light arrives.
3. **Use DDS pictures.** DDS is a picture format made for graphics cards. It can hold mips, smaller copies that are used when the surface is far away. A saved material needs DDS files, so convert a PNG first.
4. **Fill a slot.** Drop a DDS file on an empty slot, or click the slot to choose a file. This first slot is for the colour picture.
5. **Fill many at once.** You can drop several files together. ReDesign uses the end of each file name to find the slot: "`_col`" goes to albedo, "`_nml`" to normal, "`_gls`" to gloss, "`_spc`" to specular and "`_ao`" to ao.
6. **Slot menu.** Right-click a filled slot. "Replace texture..." picks another file. "Clear slot" empties the slot but keeps your picture file. Close the menu when you are ready.
7. **Add a slot.** Click "Add slot". "Add slot" makes 1 more numbered slot. Add one only when the shader really has it, because "Validate" reports an extra filled slot as a mistake.
8. **Ask the shader.** Click "Read slots from shader" and wait a moment. "Read slots from shader" lists the slots the shader uses. To reflect a shader means to read from its compiled file what it expects.

## ReDesign: inspect a texture

Zoom, look at single channels and read a picture's details.

1. **Open the inspector.** Click the slot named "Albedo". The inspector shows the exact picture the material will use.
2. **Zoom and move.** Zoom in on the picture with the mouse wheel. Turn the mouse wheel over the picture to zoom, and drag with the left button to move it. Press F to fit the picture to the view, or 1 for full size.
3. **Look at 1 channel.** Click "R" to see only the red channel. A picture can have red, green, blue and alpha channels. Alpha often stores how see-through each part is. Each letter shows 1 channel alone, and "RGBA" shows them together.
4. **View options.** Click the "View options" icon, look at the list, then click "Next". This button has "Alpha", "Invert alpha", "Checkerboard" and "Pixel grid". They only change how the picture is shown here. The file stays the same.
5. **Read the details.** "Size" is the width and height in pixels. "Mips" lists the smaller copies. Click one to show it. "Pixel" shows the value under your mouse.
6. **An empty slot.** An empty slot has no picture to inspect, so you see a box instead. It says "Drop or choose a texture for" and the name of the slot, or only "Drop" when space is small. Drop a DDS file on it, or click it to choose one.
7. **Export.** The "Export" icon saves a copy as PNG or DDS in a place you choose.

## ReDesign: use the preview

Turn, light and reset the preview, and learn its limits.

1. **Turn the object.** Hold the left mouse button on the preview and drag. A surface can look right from 1 side and wrong from another, so check it from several sides.
2. **Move the light.** Hold the right mouse button on the preview and drag. A moving light reveals bumps and shine that a still view can hide.
3. **Zoom and reset.** Turn the mouse wheel over the preview. The mouse wheel zooms. Double-click to return to the starting view.
4. **Sphere or Cube.** Click "Cube". "Sphere" shows how the surface shines on a curve. "Cube" shows the picture on flat faces.
5. **What the preview can show.** With your own pictures, the preview uses the albedo, normal, gloss, specular and ao slots, found by role name. A game reference without your pictures can be drawn with its game shader, if its packages are available. Always check the finished material in the game too.
6. **The name chip.** Click the material name. This small label shows the material name, or "Unnamed material" when it has none. Click it to jump to the "Render states" tab. The label beside it counts the textures.

## ReDesign: name the material and choose its shader

Fill in the names, the folder and the shader files.

1. **Type.** "Type" tells the game what the material is drawn on. Choose the type your shader was made for. Fields marked with * are required.
2. **Material name.** "Material" is the name the game uses. Use lowercase letters, numbers and underscores, and start with a letter. You may use / to make groups.
3. **Package name.** "Package" is the name of the RPAK that will hold the material. Use at most 48 lowercase letters, numbers or underscores, and no /. This length limit comes from the material writer.
4. **Output location.** "Output location" is the new folder for the project. It must not exist yet, because ReDesign never overwrites an existing folder. Filling in this text does not create anything.
5. **Where the shader comes from.** Click "File". "Game" keeps the shader, parameters and textures of the game material, which is named on the line below. RUT reads them from the game files, so there is nothing to export first. "File" uses a shader file of your own. "Designed" uses one made in ReShader, the shader module.
6. **Shaderset.** A shaderset is a file ending in .msw. It holds the vertex shader, which places the surface on screen, and the pixel shader, which works out its colour. The file name is a GUID, a long number that identifies 1 asset. Do not rename the file.
7. **Uber file.** "Uber" is the file with the shader's settings, such as tint and brightness, known as the uber buffer. It must match the shaderset, because the shader reads each setting from a fixed place.
8. **Make your own shader.** "Designed" shows this button. It opens ReShader, where you can build a shader. Once you have made one, the button says "Edit in ReShader".

## ReDesign: change the parameters

Load a shader's settings and try new values.

1. **Settings of the shader.** A shader has named values you can change without rewriting it. They are its parameters, stored in an .uber file. A small change here can alter the colour, glow or strength.
2. **Load the fields.** Click the refresh icon, "Load parameters", beside "Parameters" and wait a moment. ReDesign reads the names and values from your "Shaderset" and "Uber" files. Loading them again discards any changes you made to the fields.
3. **Change a value.** Click the colour box beside "`c_albedoTint`" and pick a colour. Drag a number, tick a box or pick a colour. Longer lists of numbers are typed as text. Press Enter to keep them. The names depend on the shader.
4. **Watch the preview.** Changes to the albedo tint and gloss values also show in the preview. Other values may show no change there.
5. **Keep your values.** The values you change here are only a trial. Saving the material still uses the "Uber" file as it is. To keep new values, open the Parameters tab of ReShader, use "Save parameters" to write a new file, and choose that file in "Uber".
6. **Show more fields.** Click "More fields 2" under the list. Only the first 6 fields are shown at first.
7. **The full buffer editor.** "Edit parameters" opens the Parameters tab of ReShader, which has more tools for working on the whole file. It leaves this page, so stay here for now.

## ReDesign: render states

Understand the drawing rules and change them safely.

1. **What render state is.** Render state is a set of rules for drawing. It decides whether a surface is solid or see-through, and whether objects in front hide it. Wrong values can make a material invisible, so start from a reference.
2. **Choose a game material here.** "Game materials" lists the materials of the game that have the current type, which is a quick way to try another working set. "Choose a material" means none is picked yet.
3. **The advanced text.** This box shows every rule as JSON. "blendStates" has 8 values that control how colours mix with what is behind. "depthStencilFlags" controls what hides what. "rasterizerFlags" controls which sides are drawn.
4. **The simple list.** Clear "Show as text (JSON)". The same values can be shown as a list, where you cannot break the text by missing a comma.
5. **Change 1 value.** Change the text beside "surfaceProp" to metal. "surfaceProp" names the kind of surface. If you edit a number in this list, press Enter to keep it.
6. **A larger window.** Click the pop-out icon. The pop-out icon opens the same settings in a larger window named "Render states as text (JSON)". Close that window when you are done.
7. **The same window from the menu.** Click "Material", then click "Open in a larger window". "Open in a larger window" in the "Material" menu opens the same larger window. Use it when the settings are hidden.
8. **A third place for the text.** Click "Render states as text (JSON)". The "Advanced and log" tab holds the same text under "Render states as text (JSON)". Click the heading to fold or unfold it. All 3 places edit the same rules, so a change in one shows in the others.
9. **Undo your changes.** Click "Reset to the game material". 1 click returns all the rules to the loaded reference values. This is the safest fix when a material looks wrong.

## ReDesign: the Textures tab

Control every slot in detail.

1. **Every slot in detail.** Click the "Textures" tab. This tab lists the same slots as the bottom strip, with more settings. A change in one place shows in the other.
2. **Slot status.** "Required" slots must have a picture. "Optional" slots may stay empty. "Variant-dependent" slots are used only by some versions of the shader. "Unknown" means the shader gave no answer.
3. **Use this slot.** Clear the box of the spare slot. The box turns a slot on or off. Turning it off keeps the file path.
4. **Role.** "Role" says what the picture is for. The preview uses it to decide which picture is colour, bumps or shine. Make sure it matches the slot.
5. **Choose the picture.** Paste a file path in "DDS", or click the folder icon to choose a file.
6. **Warnings.** The number on the "Textures" tab counts required slots with no DDS. The same warning appears under the slot. Fill such slots before you save.
7. **File or Game.** A slot from a game reference can show "Source" here. "Game" keeps the game's picture, and "File" uses yours.
8. **Remove a slot.** Click the bin icon of the spare slot. The bin icon removes the slot from this material but does not delete the picture file. This page has no undo button, so check first. This spare slot is safe to remove.

## ReDesign: make a particle material from start to finish

Go from 1 picture to a finished package.

1. **1 picture is enough.** Click "Particle". A particle is a small flat picture used for smoke, sparks and glow. This workflow makes the shader and settings for you, so you need only 1 DDS picture.
2. **Name it.** Every material needs a name in "Material" and a package in "Package". Use lowercase letters, numbers and underscores.
3. **Choose a new folder.** "Output location" must be a folder that does not exist yet.
4. **Add the picture.** "Albedo DDS" holds the picture. This workflow accepts 1 format: DX10 BC1 sRGB. BC1 is a compressed picture format, and sRGB is the usual way to store colour.
5. **Tint.** Change a tint value and watch the preview. "Tint" multiplies the colour of the picture. Values above 1 make it brighter. The last value is alpha and must be from 0 to 1.
6. **Fog.** "Fog" chooses how fog in the map affects the particle: "height" or "vector". "height" is the default.
7. **Clip distance.** "Clip distance" makes a vertex shader that lets the game cut the particle off at a clipping plane, a flat boundary set by the game. Leave it off unless you need it.
8. **Pack into RPAKs.** This button makes the project folder, then asks RePackage, the tool that builds game packages, to make the RPAK.
9. **Your result.** The project folder has "assets" with the source files, "build.json" with the build list and "output" with the RPAK. If something failed, the log here says why.

## ReDesign: opaque materials

Make a solid surface for rigid models.

1. **When to use Opaque.** Click "Opaque". Opaque means solid, not see-through. This workflow makes a material for rigid models, which do not bend. It needs a shaderset and an uber file that match.
2. **Its own slot list.** Opaque keeps its own texture list, separate from the "Material" workflow. Switching between them does not mix your slots.
3. **Before there are slots.** A new opaque material has no slots. The strip then shows 1 box named "Drop", and the space beside the preview says "No texture slots yet". The slots appear after you choose a shaderset.
4. **Add the shader files.** Fill in "Shaderset" and "Uber". When you choose a shaderset, ReDesign reads its slots for you. A real opaque material needs a shaderset made for rigid models. That comes from the game, so we do not include one.
5. **Extra passes.** A pass is 1 round of drawing. The game can draw a model again, for example for shadows or depth. These optional fields name the materials for those passes. Leave them empty if you do not have any.
6. **What each pass is for.** "Depth shadow", "Variance shadow map" and "Tight shadow" are used for shadows. "Depth prepass" stores how far away things are before colour is drawn. "Color pass" draws the normal view. Click "External passes (optional)" to fold or unfold this list.
7. **How to fill a pass.** Each field takes a GUID with 16 digits, such as 0x0123456789ABCDEF. It identifies the material to use for that pass.
8. **Finish.** Fill in the names and the folder as in the other workflows, then use "Pack into RPAKs". ReDesign refuses a texture list that does not match the shader.

## ReDesign: validate, save and pack into RPAKs

Check a material, save its project and build the package.

1. **Check first.** Click "Validate" and wait a moment. "Validate" checks names, files, slots and render state without making the project. Use it before every save in the "Material" workflow.
2. **Read the answer.** The log shows what the check found. A material that passes shows "valid": true. If not, the message names the problem, such as an empty required slot.
3. **The last result.** "Last result" under the log shows the full answer from the last job. Click the heading to fold or unfold it.
4. **Open the Material menu.** Click "Material". "Save" in this menu makes the project without an RPAK. Use it when you want to check or edit the files first.
5. **If the folder exists.** Each save goes into a new folder, which protects your earlier project. When the folder is there already, RUT adds a number to its name. You can also change "Output location" yourself.
6. **Pack into RPAKs.** "Pack into RPAKs" makes the project and the RPAK. The new RPAK goes in the project's "output" folder. It is not installed in the game for you.
7. **RePackage.** "Found" means the packing tool is ready. "Missing" means you can save but not pack.
8. **RePackage executable.** This field holds the path of the packing tool on your computer. Other modules use the same path, so a wrong one stops packing there too. Change it only if you know where your own copy is.

## ReDesign: keep work as a design

Save a working file and open it again later.

1. **Design or project.** A project is finished output for the packer. A design is your working file. It remembers the workflow, names, shader choice, slots and render state so you can carry on later.
2. **What a design does not hold.** A design stores where your pictures are, not the pictures themselves. If you move a DDS file, choose it again. "Output location" is not stored either.
3. **Open the Material menu.** Click "Material". "Open design..." and "Save design..." are both in this menu.
4. **Save design.** "Save design..." asks where to save. If you choose an existing file, it is replaced. Click it only if you want to save a real file.
5. **Open design.** "Open design..." replaces what is on this page. You can also drop a design file on ReDesign.
6. **What you can drop.** Drop pictures to fill slots, or drop a reference or design JSON to open it. Other files go to the Materials lane in RePort, the module that converts assets.

## ReDesign: menus, keys and log

The menus, the preview keys and the messages.

1. **The Textures menu.** Click "Textures" to look. This menu can read the slots from the shader, add a slot or open the full texture list.
2. **Texture list.** Click "Textures" at the top left, then click "Texture list". "Texture list" opens the "Textures" tab in the settings. If the settings are hidden, they are shown first.
3. **The Parameters menu.** Click "Parameters" to look. "Load parameters" reads the shader's settings. "Edit parameters" opens the Parameters tab of ReShader.
4. **Make more room.** Press T to hide or show the reference list, and N to hide or show the settings. The "View" menu has the same commands.
5. **Library in the View menu.** Click "View", then click "Library". "Library" shows or hides the reference list on the left. A tick beside a name means that part is shown.
6. **Properties in the View menu.** "Properties" shows or hides the settings on the right. When they are hidden, the preview uses the space.
7. **Cube preview.** Click "View", then click "Cube preview". "Cube preview" switches the preview between a cube and a sphere. A tick means the cube is on. It does the same as "Sphere" and "Cube" in the preview.
8. **Change the size of a part.** Drag the edge between 2 parts to resize them. This works for the reference list, the preview, the slots and the settings. Double-click an edge to return to the automatic size.
9. **Preview keys.** Press O or L. Press O to turn the preview a step, L to move the light a step, and Home to reset the view.
10. **Find any command.** F3 or Ctrl F opens the command search. Type "material" to see actions such as "Validate material". Press Esc to close it.
11. **Read the log.** Click "Log" in the top bar. "Log" opens the messages from the last job. Read the last lines first. "Exit code: 0" means the job finished without an error.
12. **The bottom line.** The status bar shows mouse hints and tells you whether RePackage is ready. Look here when you forget a control.

## ReShader: around the window

The tabs, the effects and the outputs.

1. **What ReShader is.** A shader is a program that runs on the graphics card. A vertex shader calculates where each corner of a model appears, a pixel shader calculates the colour of each pixel the model covers, and a compute shader does general calculations. ReShader writes the pixel shader for you from ready made effects.
2. **The start page.** ReShader opens with 4 ways to begin: start from a game material, start empty, convert Titanfall 2 shaders, or open a saved shader.
3. **The 3 tabs.** Material is where you make a shader. Parameters changes the values of a finished material, and Convert turns Titanfall 2 shaders into Season 3 ones.
4. **The preview.** This sphere is drawn with your shader. It updates after every change.
5. **The effects.** An effect is a ready made block of shader code, for example a colour, a texture or a glow. The list on the left holds all effects in groups. Click one to add it to your shader.
6. **The effects in use.** Every effect you add becomes a card under the preview. The cards run from left to right.
7. **The settings of an effect.** Click a card to see its settings on the right. Each kind of effect has its own settings.
8. **Change something.** Every change shows in the preview at once. For example, Intensity of an Emissive effect sets how strong the glow is. 0 turns it off, and higher numbers make it brighter.
9. **The material outputs.** Effects only calculate values. A material output is where a value is applied to the surface, such as Albedo, the base colour, or Emissive, the glow.
10. **The code.** Code opens the shader that ReShader writes for you, with a list of checks under it. Reading it is a good way to learn, but it is optional.
11. **The status bar.** The bar at the bottom shows what is running, the first error, or that your shader is ready. Look here to see whether something is still working.

## ReShader: your first shader

Build a coloured, glowing surface from an empty shader.

1. **Start empty.** You will build a shader from nothing. Choose File, New if another shader is open.
2. **Name it.** Type a name and press Enter. RUT uses this name for the files it writes later. It can contain lower case letters, digits and _, and it must start with a letter.
3. **Add a colour.** Click Color. Color gives 1 fixed colour. It is in the list of effects, in the group Color.
4. **Connect the colour to the surface.** Open Albedo and pick 1 Color, rgb. The effect exists, but nothing uses it yet. Albedo is the base colour of a surface. Pick the red, green and blue values of the Color effect, 1 Color, rgb.
5. **Choose your colour.** Click the colour and pick any other one in the colour picker. Its numbers are red, green, blue and alpha, where 0 is none and 1 is full.
6. **Add a glow.** Click Emissive. Emissive makes the surface look as if it gives off light. Its result has the same name as the Emissive output of the material, so ReShader connects the 2 for you.
7. **Connected for you.** The Color input of the new effect was connected to the Color effect automatically, because that is the nearest colour to its left. The glow therefore has your colour. It is added on top of the base colour, which makes the sphere brighter.
8. **Make the glow softer.** Drag Intensity to about 0.2. Intensity multiplies the colour of the glow. A low number keeps the base colour visible.
9. **Save your shader.** Open File and click Save, or press Ctrl and S. Saving stores the shader so that you can open it again later. It does not make a file for the game yet.
10. **You made a shader.** You added effects and connected them to the material. Everything else in ReShader builds on these 2 steps.

## ReShader: find effects

Search the effects and learn what each group is for.

1. **The groups.** Effects are sorted into groups such as Color, Textures, Lighting, UV and animation, and Blending and masks. Point at an effect to read what it does.
2. **Search.** Type mask in Search effects. The search looks at the name, the group and the description. You can type what you want to do, even if you do not know the name.
3. **What a mask is.** A mask is 1 number for each point of the surface: 0 means none, 1 means full, and values between give a soft edge. Masks decide where something appears, for example where a glow is visible.
4. **Clear the search.** Empty Search effects to see every effect again. If an effect seems to be missing, check this field first.
5. **Colour effects.** Color gives 1 colour. Tint multiplies a colour by another one. Color adjust changes brightness, contrast and saturation, which is how colourful it is.
6. **Texture and UV effects.** A texture is an image that the shader reads. UV is a pair of numbers that says which part of the image each point of the surface shows. UV transform scales, rotates and moves the image, and UV scroll keeps it moving.
7. **Fresnel and Wave.** Fresnel is weak where the surface faces you and strong at the edges, where it turns away. Wave is a number that rises and falls over time. Both are mostly used to control other effects.
8. **Where a new effect goes.** Click Color. A new effect is placed directly after the selected card. Its inputs are connected to the nearest effect on its left that gives the same kind of value.
9. **Reload the effects.** File, Reload effects reads the effects from disk again. You only need it after adding or editing effect files yourself in `engine/res/designer/shader_features`.

## ReShader: work with effects

Select, switch off, blend, reorder and remove effects.

1. **A chain of effects.** Take a shader with 4 effects as an example. Color gives an orange, Tint and then Color adjust change it, and Surface values holds a few fixed numbers.
2. **Select an effect.** Click Tint. The selected card is highlighted, and its settings are on the right. New effects are placed after it.
3. **Switch an effect off.** Click the switch on the Tint card. The switch on a card turns the effect off without losing its settings. An effect that is off passes on the value it received. Use this to see what an effect contributes.
4. **Switch it on again.** Click the switch again. You can compare the sphere with and without the effect as often as you like.
5. **Blend mode.** Open Mode and pick Multiply. The blend mode is the rule for combining the result of an effect with the value it received. Normal replaces the value, Multiply darkens it and Screen brightens it.
6. **Opacity.** Drag Opacity to about 0.5. Opacity sets how much of the blend you see: 0 is none, 1 is all of it. It appears when the blend mode is not Normal.
7. **The order matters.** An effect can only use results from effects to its left. If you move an effect to the left of one it depends on, that connection no longer works.
8. **Move an effect.** Click Move left. Surface values does not depend on another effect, so it can go anywhere. Move left and Move right move the selected effect 1 place at a time.
9. **Ambient occlusion.** Drag Ambient occlusion to about 0.4. Ambient occlusion is the soft darkening in corners and folds, where less light arrives. Surface values gives 1 number for the whole surface, and it is connected to the AO output. 1 does not darken, 0 darkens fully.
10. **Remove an effect.** Click Remove. Remove deletes the selected effect and every connection to it. ReShader has no undo, so if you are not sure, switch the effect off instead.
11. **The output is free again.** The AO output now says None, because its effect is gone. The material then uses the default value.

## ReShader: change values exactly

Use sliders, type numbers, pick colours and return to the default.

1. **Sliders.** Drag Saturation all the way to the left. Values with a useful smallest and largest number are shown as a slider. Saturation is how colourful something is: 0 is grey, 1 is unchanged.
2. **Type a number.** Hold Ctrl, click Contrast, type 1.5 and press Enter. Hold Ctrl and click a number to type it. Use this when you need an exact value such as 1.5.
3. **Back to the default.** Right click Saturation and pick Reset to default. Every value has a default, the number it had when you added the effect. Right click a value to restore it.
4. **Colours.** Change the tint to a green. Click the square to open a colour picker, or drag the numbers. A tint is multiplied with the colour it receives.
5. **Strength.** Drag Strength to 1. Many effects have a Strength. 0 leaves the value as it was, and 1 applies the full effect.

## ReShader: connect effects

Use the result of 1 effect to control another.

1. **What an input is.** An input is a value that an effect receives. Without a connection it uses its default value. With Color, Fresnel and Emissive in a shader, the whole sphere glows. The next steps make only its edge glow.
2. **Look at Fresnel.** Click the Fresnel card. Fresnel compares the direction the surface faces with the direction you look from. The result is near 0 in the middle of the sphere and near 1 at its edge.
3. **Connect it to the glow.** Open Mask and pick 2 Fresnel, value. The Mask input of Emissive decides where it glows. Pick 2 Fresnel, value: the number of the card, its name, and the name of the result.
4. **A rim light.** The glow now appears only at the edge of the sphere. This is called a rim light and is often used for shields and highlighted items.
5. **Make the rim thinner.** Drag Power to about 8. Power sets how fast the effect fades towards the middle. A higher number gives a thinner rim.
6. **Bright and dim entries.** In these lists, bright entries give exactly the type of value the input expects. Dim entries are of another type. A float is 1 number, and a float3 is 3 numbers, such as a colour.
7. **A fixed number instead.** Open Mask and pick Value. Value gives the input a number that you set yourself. A slider then appears under the input. It starts at 0, so the glow disappears.
8. **Set the number.** Drag the slider to about 0.3. 0 is no glow and 1 is the full glow everywhere.
9. **Remove the connection.** Open Mask and pick None. None removes the connection. The input returns to its default value, which is 1 for this mask, so the whole sphere glows again.

## ReShader: use a texture

Put an image on the surface and repeat it.

1. **Texture and UV.** Add UV transform and Texture. Texture reads an image. UV transform changes which part of the image each point shows.
2. **Choose the image.** Click Choose a texture and pick an image file. You can also drop a file on ReShader while the Texture card is selected. A right click on the texture removes it.
3. **Repeat it.** Set both numbers of Scale to 4. Scale multiplies the UV numbers. A scale of 4 repeats the image 4 times in that direction, so each copy is smaller. The first number is across, the second is down.
4. **Rotate it.** Drag Rotation to about 45. Rotation turns the image around its middle. The number is in degrees, so 45 is half of a right angle.
5. **The connection.** The Texture effect takes its UV input from 1 UV transform, uv. Without that connection, the scale and the rotation would have no effect.
6. **Look at a flat side.** Click Cube. A cube has flat sides, so it is easier to judge an image on it than on a sphere.

## ReShader: make it move

Make a glow pulse and an image slide.

1. **What Wave does.** Add Emissive and Wave. Wave gives a number that rises and falls repeatedly. It draws nothing by itself. It becomes useful when it controls another effect.
2. **Make the glow pulse.** Open Mask and pick 2 Wave, value. Connect the wave to the Mask input of Emissive. The glow then follows the wave.
3. **Speed.** Drag Speed to about 2. Speed sets how fast the wave repeats. A higher number makes the glow pulse faster.
4. **Minimum and maximum.** Drag Minimum to about 0.3. The wave moves between these 2 numbers. With a minimum above 0, the glow never goes out completely.
5. **The shape of the wave.** Open Wave and pick Square. Sine is smooth, Triangle rises and falls at an even rate, Square jumps between low and high, and Sawtooth rises steadily and drops at once. Square looks like a warning light.
6. **Moving images.** UV scroll moves an image over time. Add it before a Texture effect to make the image slide. Its Speed has 2 numbers, across and down.
7. **Which families can move.** A shader family is the base your shader is built on. Families with animated in their name can read the game clock. Pick 1 of those when your shader uses Wave or UV scroll.

## ReShader: use the preview

Turn, zoom, light and enlarge the preview.

1. **Look around.** Hold the left mouse button on the sphere and move the mouse to turn the view. Use the mouse wheel to move closer or further away. The O key turns the view by 30 degrees.
2. **Sphere or cube.** Click Cube. A sphere shows how a shader looks on round shapes, and a cube shows it on flat sides and corners.
3. **Move the light.** Press L. The L key turns the light of the preview by 30 degrees. Dragging with the right mouse button does the same.
4. **Studio or flat.** Click the other light. Studio light shows the shape. Flat shows only the base colour, without light, shadow or glow. In the game, unlit shaders are not affected by lights.
5. **The floor grid.** Open File and click Floor grid. The grid shows where the ground is. File, Floor grid switches it.
6. **Reset the view.** Click the house button. If you lose sight of the sphere or turn it too far, it resets the view and the light. The Home key does the same.
7. **Make it large.** Click the button that enlarges the preview. It hides everything except the preview. Click it again, or press Ctrl and Space, to bring the rest back.
8. **And back again.** Click the same button again. Nothing was closed. The other parts were only hidden.
9. **When something is wrong.** If the effects do not fit together, the bar at the bottom shows the first error in red. The checks under the code list all of them.

## ReShader: compile and check a shader

Start from a game material, compile, and read the result.

1. **From preview to game file.** The preview only needs your effects. A shader for the game also needs a game material of the same kind. RUT follows the input layout of its shader, so that yours receives its textures and values where it expects them.
2. **Load a shader set.** Choose File, Start from a shader set file... and pick a `.msw` file. A shader set pairs the vertex shader and the pixel shader that a material uses. Reading it can take a few seconds.
3. **Use a material of the game.** For real work, choose File, Start from a game material... and pick one that is close to what you want to make. It needs the game files on your computer. Your effects stay as they are.
4. **Compile.** Click Compile, or wait until it is done. From now on, RUT compiles for the game after each change. Compile does it at once, and so do Ctrl and Enter. The files go to the work folder and do not touch the game.
5. **Read the result.** These are the files that were made. Shaderset is the finished shader set, and pixel is your pixel shader. Click a name to open its folder.
6. **Red lines.** Red text is an error. Start with the first line, because later ones often follow from it.
7. **The Game check.** The first line says whether the game can use your shader. Below it, the report shows how each input is matched with the shader of the game material. If something does not match, compiling stops, because the game could show wrong colours or crash.

## ReShader: export and use the shader

Write the shader file and learn where it goes next.

1. **When you can export.** Export files stays grey until 3 things are true: the effects have no errors, the name is valid, and a game material is chosen.
2. **Export the shader.** Click Export files, pick a folder, and wait until it is done. RUT never replaces an older export. It adds a new number instead.
3. **Your files.** Click the name next to shaderset to see the file in Windows Explorer. To make a shader for the game, start from a game material.
4. **Use on a material.** A shader has no effect in the game until a material uses it. A material combines a shader set with textures and settings. Use on a material compiles your shader if needed and opens ReDesign with it filled in.
5. **Pack into RPAKs.** An RPAK is a package file that the game loads. Pack into RPAKs also needs the description of a game material. A shader set file alone is not enough.
6. **Parameters.** The Parameters tab changes the numbers a finished shader uses without compiling it again. See [Buffers: edit every kind of parameter](#buffers-edit-every-kind-of-parameter).

## ReShader: the light of TF|2 for Season 3

Make the shaders that give a Season 3 mod the bloom and exposure of TF|2. Both games must be installed.

1. **Bloom.** Bloom is the soft glow around bright areas. Open "File", then "TF|2 light for Season 3", click "Bloom..." and choose where to save. In a mod, it blooms as TF|2 does once mat_bloom_streak_cutoff_exposure_adapt is -1.
2. **Exposure.** Exposure sets the overall brightness of the image to suit the scene. Click "Exposure..." in the same menu and choose where to save. In a mod, the 2 shaders change every scene of the game.
3. **If the items are off.** Set the folder of the Season 3 game in Settings first.

## ReShader: arrange the window

Show, hide and resize the parts of the page.

1. **The File menu.** Click File. File holds the shader files and also shows and hides the parts of ReShader. Hide what you do not need to give the preview more room.
2. **Hide the effects.** Click Effects in the File menu, or press T. The T key does the same, so you can switch it quickly while you work.
3. **Bring them back.** Press T, or click Effects in the File menu. Everything in the list is as you left it.
4. **The right side.** The N key hides and shows the settings on the right in the same way.
5. **Show the code.** Click Code. Code takes the place of the effects and the settings, so that both the code and the preview have room.
6. **Hide the code again.** Click Code again. The same button brings the effects and the settings back.
7. **Full view.** Open File and click Full view. This hides everything except the preview, so you can judge the look without distraction.
8. **Leave the full view.** Click the button. Click this button on the preview, or press Ctrl and Space, to bring the other parts back.
9. **Change the sizes.** Drag the thin lines beside the preview to make the parts wider or narrower.
10. **Find any command.** Press F3 or Ctrl F to open the command search. Type a few letters of what you want, such as game material or export, and press Enter.
11. **The menus of RUT.** File, Application menus and ribbon shows or hides the menus and the row of modules at the top of RUT.

## ReShader: read the code

The generated HLSL, the checks and the buffer layout.

1. **HLSL.** HLSL is the programming language these shaders are written in. ReShader writes the code from your effects after every change. You cannot edit it here, but Copy takes all of it.
2. **Pixel shader.** Click Pixel shader. Pixel shader is the short part that comes from your effects. It is the best place to start reading, because each effect has its own lines.
3. **Compiled for the game.** Click Compiled for the game. This is the complete pixel shader for the game. It runs for each pixel that the surface covers on screen and calculates its colour. It contains your part plus everything the game needs around it.
4. **Preview only.** Click Preview only. This is the version of the shader that draws the preview in ReShader. The game does not use it.
5. **The checks.** The lines under the code say whether the preview compiles, whether all textures are assigned, and whether the shader is compiled for the game. Click a line to see more about it.
6. **Shader details.** Click Shader details. Shader details holds the shader family, the game material and the vertex shader, with the results of the last compile under them.
7. **Compile output.** Compiling translates the HLSL code into the binary form that the game loads and the graphics driver accepts. Errors, the files that were made and the log appear here.
8. **Game check.** Click Game check. The game passes textures and buffers to a shader, each in its own slot. This page shows whether your shader reads them from the same slots as the one of the game material. Programmers call this the ABI, short for application binary interface.
9. **Uber layout.** Click Uber layout. The uber buffer is a constant buffer, a block of numbers that a material passes to its shader. This table has 1 row for each value in it.
10. **The columns.** Field is the name and Type is the data type, for example float3 for 3 numbers. Offset is the position in the buffer and Size is the length, both in bytes. Source says whether the value belongs to this shader or was already in the shader of the game material, where RUT keeps it in its place.

## ReShader: shader files

Save, open and drop files.

1. **What a shader file is.** A shader is saved as a small text file ending in .json. It holds the family, the effects, their values and their connections. Images are not stored in it, only the paths to them.
2. **Save.** Save writes to the file you opened. The first time you save a new shader, RUT asks where to put it. Ctrl and S does the same.
3. **Save as.** This saves the shader under a new name. Use it before a large change, so that you can go back.
4. **New.** This closes the shader and its game material and opens the start page. When there are unsaved changes, it first asks whether to save them.
5. **Open.** Open... in the File menu asks for a file, and Ctrl and O does the same. You can also drag a shader file from Windows onto ReShader.
6. **What you can drop on ReShader.** A .json file opens as a shader. A .msw file takes the place of the game material. An image goes to the selected effect if that effect uses one. A .hlsl file becomes the vertex shader, the program that calculates where each corner of a model appears.
7. **The work folder.** Open work folder opens the folder where RUT keeps the files of this shader while it compiles. Each shader name has its own folder. It opens in Windows Explorer.

## ReShader: messages and what to do

What the checks and the status bar say.

1. **The checks.** The lines under the code answer 1 question: can this shader be used in the game? Green is good, gold is something missing, and red needs your attention.
2. **The name must start with a lower case letter.** A shader name can contain lower case letters, digits and _, but it cannot begin with a digit. While this red line is shown, the shader cannot be exported.
3. **Reading the game shader.** This line appears for a few seconds after you pick a game material. RUT is reading which textures and values its shader expects. If that fails, the reason is shown in red. Your effects are safe: pick another game material.
4. **Preview errors.** A red line that starts with Preview means that the preview cannot be compiled. Click it to read the whole error. Reverse your last change, or switch effects off until the line disappears.
5. **An empty preview.** When there is nothing to draw, the preview says what to do next. Add an effect to start means that the shader has no effects. Connect an effect to a material output to see it means that nothing reaches an output such as Albedo. The outputs are on the right.
6. **No shader families found.** No shader families found in engine/res/designer means that the effect files of RUT are missing. Put the folder engine/res/designer back, then use File, Reload effects.
7. **The status bar.** The strip at the bottom says Compiling for the game while RUT works and Ready when it is done. If a texture is missing it names the effect, and after a problem it shows the first line of the error in red.

## ReShader: shortcuts

The default keys.

1. **Before you start.** Keys work when ReShader is active and you are not typing in a field. If a key does nothing, click an empty part of the preview first.
2. **The effects.** T hides and shows the list of effects.
3. **Large preview.** Ctrl and Space hides everything except the preview. The same keys bring everything back.
4. **The rest.** N hides the right side. O turns the view, L turns the light, and Home resets both. Ctrl and S saves, Ctrl and O opens, and Ctrl and Enter compiles. Press F3 or Ctrl F to search for a command.

## RePaint: put a camo on a model

Try a camo on a model, add your own and save the result as a mod.

1. **What a camo is.** A camo is a pattern in the camo list of the game. A gun, Pilot or Titan with a camo skin can show every camo of the list, so a new camo needs 1 picture and no new materials.
2. **Choose a model.** "With camos" shows the models that have a camo skin. "All" also shows the models that need a camo mask first.
3. **Try a camo on.** Click a camo to try it on and click it again to take it off. Drag to turn the model, scroll to zoom.
4. **Add your own.** The first card of the list adds pictures from your PC. You can also drop pictures or a folder on the page.
5. **The camo mask.** The ticked materials show the camo. The game has a mask for each camo skin; change the ticks to make your own. A material needs a detail texture in its shader.
6. **Set the camo.** Click "Set as this model's camo" at the bottom right. It reads "Take off camo" when the model already has this camo.
7. **Save the mod.** "Save as mod" at the top right makes the mod: your camos, the camo of each model and the script that puts it on. It goes into the mods folder of your game, or into another folder that you choose. Saving again replaces your older one, and mods of other people stay as they are. RePaint Companion has to be installed in the game.

## Buffers: change the parameters of a material

Change values without compiling the shader again.

1. **What the Parameters tab is for.** Parameters are the values a material gives to its shader, such as albedo tint, gloss and emissive strength. The game stores them in the uber buffer of the material, a .uber file. The Parameters tab changes these values without compiling the shader again.
2. **The parameters.** Each row is 1 parameter. Known parameters are grouped by what they change. Point at a name to read the name the shader gives it.
3. **The preview.** The preview shows every change at once. A shader set that does not come from the game shows its tint and gloss only, because the rest needs the game's textures.
4. **Change a colour.** Click a colour and pick another one. albedo_tint, for example, colours the whole surface.
5. **Modified parameters.** The name of a modified parameter turns gold and gets a line under it. The number of changes is at the top of the list and in the bar at the bottom.
6. **Save the result.** Save parameters writes a new .uber file for the material. Nothing is saved before that. See [save parameters](#buffers-save-parameters).

## Buffers: find parameters and make room

Search, rare parameters and the log.

1. **Search.** Search parameters looks at the names, the groups and the names in the shader. Empty it to see the list again.
2. **Rarely used parameters.** Game shaders have many parameters. The list starts with the common ones and those you changed. Show rarely used parameters, under the list, shows all of them. The number beside it says how many show. A shader without common parameters always shows them all.
3. **Hide the right side.** The N key hides and shows the right side, when you want a larger preview.
4. **The log.** Shader details shows the size of the buffer, the path of the saved file and the log. If you ask someone for help, copy the log.
5. **Back to the shader.** The Material tab holds the effects of a shader. The tabs keep what you have open, so you can switch at any time.

## Buffers: edit every kind of parameter

Colours, numbers, switches and groups.

1. **Colours.** Click a colour, such as `albedo_tint`, and pick another one. The numbers are red, green and blue, where 0 is none and 1 is full. Emissive colours can go above 1.
2. **Single numbers.** Drag gloss to about 0.9. Drag the slider, or hold Ctrl and click the number beside it to type an exact value. The number can go past the ends of the slider. Gloss is how polished a surface is: 0 is dull and 1 is close to a mirror.
3. **Switches.** Click the switch. A parameter that is only on or off has a switch. `use_stripes`, for example, makes a shader draw stripes.
4. **Groups of numbers.** Some parameters hold 2 to 4 numbers, each in its own box. `uv_tiling`, for example, sets how often a texture repeats across and down.
5. **Grey parameters.** Some shaders have parameters shown as grey text. RUT cannot edit those safely, so it leaves them as they are.
6. **Reset 1 parameter.** Right click a modified parameter and choose Reset to the value in the file. The other changes stay.
7. **Reset all.** Click Reset all. Reset all discards every change and shows the values of the file again.

## Buffers: start from a saved .uber file

Open values that were saved earlier.

1. **2 files.** Click Open parameters. The shader set defines what the values mean, and the `.uber` file supplies them. Without a `.uber` file, every parameter starts at the default of the shader.
2. **Choose the saved values.** Choose the `.uber` file as the uber buffer. The new values show as soon as it is read, and changes you have not saved are discarded.
3. **The saved values.** You can change some of them and save a new file. The file you started from is never changed.
4. **The file must fit.** A `.uber` file only fits the shader it was made for. If its size is different, the bar at the bottom says so and nothing is changed.
5. **Drop files instead.** You can also drag files from Windows onto the Parameters tab: a `.msw` file is the shader set, and a `.uber` file holds the values.

## Buffers: save parameters

Write your values to a file that a material can use.

1. **Change something first.** Drag gloss to about 0.8. Give the file a value of your own, so that you can recognise it later.
2. **Where the file goes.** Save parameters asks where to save. The file ends in `.uber`. Shader details holds the same path, together with the size of the buffer and the log.
3. **Save.** Click Save parameters and wait until it is done. RUT writes every parameter in the exact layout the shader expects. The coloured button at the top right of ReShader does the same.
4. **Use the file.** A material uses 1 shader set and 1 `.uber` file. In ReDesign, choose this file for a material that uses the same shader.

## Buffers: preview the parameters

Turn the preview, move its light and change its shape.

1. **Turn the preview.** Hold the left mouse button and drag to turn it. Use the mouse wheel to move closer or further away.
2. **Sphere or cube.** Click the other shape. A cube shows flat sides and corners, and a sphere shows round surfaces.
3. **Studio or flat.** Click the other light. Studio light shows shape and gloss. Flat shows the plain colours without light or shadow, which is best for checking a tint.
4. **Move the light.** Press L. The L key turns the light by 30 degrees, and the O key turns the view.
5. **Reset the view.** Click the house button. It resets the view and the light. The Home key does the same.
6. **The floor grid.** File, Floor grid shows where the ground is.
