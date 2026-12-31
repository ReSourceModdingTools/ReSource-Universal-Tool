# Materials, shaders and colours

ReDesign makes materials, ReShader makes shaders, RePaint recolours models and Buffers edits the values a material sends to its shader.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md).

## Jobs on this page

- [ReDesign: start from a reference](#redesign-start-from-a-reference)
- [ReDesign: fill texture slots](#redesign-fill-texture-slots)
- [ReDesign: inspect a texture](#redesign-inspect-a-texture)
- [ReDesign: use the preview](#redesign-use-the-preview)
- [ReDesign: name the material and choose its shader](#redesign-name-the-material-and-choose-its-shader)
- [ReDesign: change the uber buffer](#redesign-change-the-uber-buffer)
- [ReDesign: render state](#redesign-render-state)
- [ReDesign: the Textures tab](#redesign-the-textures-tab)
- [ReDesign: make a particle material from start to finish](#redesign-make-a-particle-material-from-start-to-finish)
- [ReDesign: opaque materials](#redesign-opaque-materials)
- [ReDesign: validate, save and pack](#redesign-validate-save-and-pack)
- [ReDesign: keep work as a design](#redesign-keep-work-as-a-design)
- [ReShader: your first shader](#reshader-your-first-shader)
- [ReShader: find features](#reshader-find-features)
- [ReShader: work with layers](#reshader-work-with-layers)
- [ReShader: change values exactly](#reshader-change-values-exactly)
- [ReShader: connect layers](#reshader-connect-layers)
- [ReShader: use a texture](#reshader-use-a-texture)
- [ReShader: make it move](#reshader-make-it-move)
- [ReShader: use the preview](#reshader-use-the-preview)
- [ReShader: build and check a shader](#reshader-build-and-check-a-shader)
- [ReShader: export and use the shader](#reshader-export-and-use-the-shader)
- [ReShader: the light of TF|2 for Season 3](#reshader-the-light-of-tf2-for-season-3)
- [RePaint: create a palette](#repaint-create-a-palette)
- [RePaint: the preview](#repaint-the-preview)
- [RePaint: apply to a model](#repaint-apply-to-a-model)
- [RePaint: build a material](#repaint-build-a-material)
- [RePaint: advanced options](#repaint-advanced-options)
- [Buffers: edit every kind of field](#buffers-edit-every-kind-of-field)
- [Buffers: start from an existing buffer](#buffers-start-from-an-existing-buffer)
- [Buffers: export a buffer](#buffers-export-a-buffer)
- [Buffers: use the preview](#buffers-use-the-preview)

## ReDesign: start from a reference

Find, load and reset a reference material.

1. **Why start from a reference.** A material holds many technical values. A reference gives you a working set to copy, so you only change what you need.
2. **Find a material.** Type "ptcu" in "Filter". "Filter" keeps only the rows whose name or type contains your text. "ptcu" is one of the particle types.
3. **Read the types.** Every material has a 4 letter type. The first 3 letters say what it is drawn on: "rgd" for rigid models, "skn" for skinned models that bend, "wld" for the world and "ptc" for particles. The type must suit the shader and the object you use it on.
4. **Clear the filter.** Delete the text in "Filter". An active filter hides rows, so a material can seem to be missing. Clear the text to see the whole list again.
5. **Load from the list.** Click a row to load it. ReDesign copies its name, type, drawing settings and slot layout. Pictures you already chose for a slot stay there. The small row pictures come from the game packages, so they can be missing without a game install.
6. **Load from a file.** The folder icon, "Load material JSON", loads a reference from a JSON file. JSON is plain text that stores named values.
7. **Load from the settings.** The "Render state" tab also has a "Load material JSON" button. It opens the same file window, which helps when the reference list is hidden or says "No references: load a material JSON".
8. **Load from the menu.** "Load material JSON..." in the "Material" menu does the same. It works even when both side panels are hidden.
9. **See what changed.** Click the "Render state" tab. The settings now hold the values from the reference. You can edit them freely, because the reference file itself never changes.
10. **Go back to the reference.** Click "Reset to reference". "Reset to reference" returns the drawing settings to the loaded values. It does not touch names or textures.

## ReDesign: fill texture slots

Learn the roles and put your pictures in the right slots.

1. **What a slot is.** The material's shader is the program that runs on the graphics card and draws this surface. It finds its pictures by slot number: slot 0, slot 1 and so on. Each picture must therefore be in the right slot.
2. **What the roles mean.** "albedo" is the plain colour. "normal" stores surface directions, so small bumps catch the light. "gloss" says how smooth the surface is, and "specular" how strongly it reflects. "ao" darkens creases where little light arrives.
3. **Use DDS pictures.** DDS is a picture format made for graphics cards. It can hold mips, smaller copies that are used when the surface is far away. A saved material needs DDS files, so convert a PNG first.
4. **Fill a slot.** Drop a DDS file on an empty slot, or click the slot to choose a file. This first slot is for the colour picture.
5. **Fill many at once.** You can drop several files together. ReDesign uses the end of each file name to find the slot: "`_col`" goes to albedo, "`_nml`" to normal, "`_gls`" to gloss, "`_spc`" to specular and "`_ao`" to ao.
6. **Slot menu.** Right-click a filled slot. "Replace texture..." picks another file. "Clear slot" empties the slot but keeps your picture file. Close the menu when you are ready.
7. **Add a slot.** Click "Add slot". "Add slot" makes 1 more numbered slot. Add one only when the shader really has it, because "Validate" reports an extra filled slot as a mistake.
8. **Ask the shader.** Click "Reflect slots from shader" and wait a moment. "Reflect slots from shader" lists the slots the shader uses. To reflect a shader means to read from its compiled file what it expects.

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
6. **The name chip.** Click the material name. This small label shows the material name, or "Unnamed material" when it has none. Click it to jump to the "Render state" tab. The label beside it counts the textures.

## ReDesign: name the material and choose its shader

Fill in the names, the folder and the shader files.

1. **Type.** "Type" tells the game what the material is drawn on. Choose the type your shader was made for. Fields marked with * are required.
2. **Material name.** "Material" is the name the game uses. Use lowercase letters, numbers and underscores, and start with a letter. You may use / to make groups.
3. **Package name.** "Package" is the name of the RPAK that will hold the material. Use at most 48 lowercase letters, numbers or underscores, and no /. This length limit comes from the material writer.
4. **Output location.** "Output location" is the new folder for the project. It must not exist yet, because ReDesign never overwrites an existing folder. Filling in this text does not create anything.
5. **Where the shader comes from.** Click "File". "Game" keeps the shader of the reference, which is named on the line below. "File" uses a shader file of your own. "Designed" uses one made in ReShader, the shader module.
6. **Shaderset.** A shaderset is a file ending in .msw. It holds the vertex shader, which places the surface on screen, and the pixel shader, which works out its colour. The file name is a GUID, a long number that identifies 1 asset. Do not rename the file.
7. **Uber file.** "Uber" is the file with the shader's settings, such as tint and brightness, known as the uber buffer. It must match the shaderset, because the shader reads each setting from a fixed place.
8. **Make your own shader.** "Designed" shows this button. It opens ReShader, where you can build a shader. Once you have made one, the button says "Edit in shader designer".

## ReDesign: change the uber buffer

Load a shader's settings and try new values.

1. **Settings of the shader.** A shader has named values you can change without rewriting it. The uber buffer stores them. A small change here can alter the colour, glow or strength.
2. **Load the fields.** Click the refresh icon, "Load reflected fields", beside "Uber buffer" and wait a moment. ReDesign reads the names and values from your "Shaderset" and "Uber" files. Loading them again discards any changes you made to the fields.
3. **Change a value.** Click the colour box beside "`c_albedoTint`" and pick a colour. Drag a number, tick a box or pick a colour. Longer lists of numbers are typed as text. Press Enter to keep them. The names depend on the shader.
4. **Watch the preview.** Changes to the albedo tint and gloss values also show in the preview. Other values may show no change there.
5. **Keep your values.** The values you change here are only a trial. Saving the material still uses the "Uber" file as it is. To keep new values, open the Buffers module, use "Export .uber" to write a new file, and choose that file in "Uber".
6. **Show more fields.** Click "More fields 2" under the list. Only the first 6 fields are shown at first.
7. **The full buffer editor.** "Edit in Uber buffer" opens the Buffers module, which has more tools for working on the whole file. It leaves this page, so stay here for now.

## ReDesign: render state

Understand the drawing rules and change them safely.

1. **What render state is.** Render state is a set of rules for drawing. It decides whether a surface is solid or see-through, and whether objects in front hide it. Wrong values can make a material invisible, so start from a reference.
2. **Choose a reference here.** "Native library" lists references of the current type, which is a quick way to try another working set. "Choose a reference" means none is picked yet. "No local library: load a game material" means there are none to list.
3. **The advanced text.** This box shows every rule as JSON. "blendStates" has 8 values that control how colours mix with what is behind. "depthStencilFlags" controls what hides what. "rasterizerFlags" controls which sides are drawn.
4. **The simple list.** Clear "Show advanced JSON". The same values can be shown as a list, where you cannot break the text by missing a comma.
5. **Change 1 value.** Change the text beside "surfaceProp" to metal. "surfaceProp" names the kind of surface. If you edit a number in this list, press Enter to keep it.
6. **A larger window.** Click the pop-out icon. The pop-out icon opens the same settings in a larger window named "Advanced render state". Close that window when you are done.
7. **The same window from the menu.** Click "Material", then click "Open pop-out editor window". "Open pop-out editor window" in the "Material" menu opens the same larger window. Use it when the settings are hidden.
8. **A third place for the text.** Click "Render state JSON". The "Advanced and log" tab holds the same text under "Render state JSON". Click the heading to fold or unfold it. All 3 places edit the same rules, so a change in one shows in the others.
9. **Undo your changes.** Click "Reset to reference". 1 click returns all the rules to the loaded reference values. This is the safest fix when a material looks wrong.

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
8. **Save and pack.** This button makes the project folder, then asks RePackage, the tool that builds game packages, to make the RPAK.
9. **Your result.** The project folder has "assets" with the source files, "build.json" with the build list and "output" with the RPAK. If something failed, the log here says why.

## ReDesign: opaque materials

Make a solid surface for rigid models.

1. **When to use Opaque.** Click "Opaque". Opaque means solid, not see-through. This workflow makes a material for rigid models, which do not bend. It needs a shaderset and an uber file that match.
2. **Its own slot list.** Opaque keeps its own texture list, separate from the "Material" workflow. Switching between them does not mix your slots.
3. **Before there are slots.** A new opaque material has no slots. The strip then shows 1 box named "Drop", and the space beside the preview says "No texture slots yet". The slots appear after you choose a shaderset.
4. **Add the shader files.** Fill in "Shaderset" and "Uber". When you choose a shaderset, ReDesign reads its slots for you. A real opaque material needs a shaderset made for rigid models. That comes from the game, so we do not include one.
5. **Extra passes.** A pass is 1 round of drawing. The game can draw a model again, for example for shadows or depth. These optional fields name the materials for those passes. Leave them empty if you do not have any.
6. **What each pass is for.** "Depth shadow", "Variance shadow map" and "Tight shadow" are used for shadows. "Depth prepass" stores how far away things are before colour is drawn. "Color pass" draws the normal view. Click "External pass GUIDs (optional)" to fold or unfold this list.
7. **How to fill a pass.** Each field takes a GUID with 16 digits, such as 0x0123456789ABCDEF. It identifies the material to use for that pass.
8. **Finish.** Fill in the names and the folder as in the other workflows, then use "Save and pack". ReDesign refuses a texture list that does not match the shader.

## ReDesign: validate, save and pack

Check a material, save its project and build the package.

1. **Check first.** Click "Validate" and wait a moment. "Validate" checks names, files, slots and render state without making the project. Use it before every save in the "Material" workflow.
2. **Read the answer.** The log shows what the check found. A material that passes shows "valid": true. If not, the message names the problem, such as an empty required slot.
3. **The last result.** "Last result / selected asset inventory" under the log shows the full answer from the last job. Click the heading to fold or unfold it.
4. **Open the Material menu.** Click "Material". "Save project..." in this menu makes the project without an RPAK. Use it when you want to check or edit the files first.
5. **If the folder exists.** Each save needs a new folder, which protects your earlier project. To save again, you first change "Output location".
6. **Save and pack.** "Save and pack" makes the project and the RPAK. The new RPAK goes in the project's "output" folder. It is not installed in the game for you.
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

## ReShader: your first shader

Build a coloured, glowing surface from an empty design.

1. **Start empty.** You will build a shader from an empty design.
2. **Pick a family.** Open Shader family and pick Unlit (skinned). The family sets the kind of game material. Unlit means that lights in the game do not affect the surface, so it always shows its own colour. Skinned means that it is for models that move with bones.
3. **Name it.** Type a name and press Enter. RUT uses this name for the files it writes later. It can contain small letters, digits and _, and it must start with a letter. Capital letters are changed to small ones automatically.
4. **Add a colour.** Click Color. Color gives 1 fixed colour. It is in the Color group of the library. Click it to add it as the first layer.
5. **Send the colour to the surface.** Open albedo and pick color.rgb. The layer exists, but nothing uses it yet. Albedo is the base colour of a surface. Pick color.rgb, the red, green and blue values of the Color layer.
6. **Choose your colour.** Click the square and pick any colour. Click the square to open a colour picker. The numbers next to it are red, green, blue and alpha, where 0 is none and 1 is full.
7. **Add a glow.** Click Emission. Emission makes the surface look as if it gives off light. Its result has the same name as the emissive output, so ReShader connects the 2 for you.
8. **Connected for you.** The color input of the new layer was connected to color.rgb automatically, because that is the nearest earlier colour. The glow therefore has your colour. It is added on top of the base colour, which makes the ball brighter.
9. **Make the glow softer.** Drag Intensity to about 0.2. Intensity multiplies the colour of the glow. A low number keeps the base colour visible.
10. **Save your design.** Open File and click Save design, or press Ctrl and S. Saving stores the design so that you can open it again later. It does not make a file for the game yet.
11. **You made a shader.** You picked a family, added layers and connected them to the surface. Everything else in ReShader builds on these 3 steps.

## ReShader: find features

Search the library and learn what each group is for.

1. **The groups.** Features are sorted into groups such as Color, Mask, Texture, UV and Animation. The number next to a group shows how many features it holds. Click the group name to close or open it.
2. **Grey entries.** Open Shader family and pick any entry. Without a family the entries are grey, because ReShader does not know yet what kind of shader you are making. Point at any entry to read what it does.
3. **Search.** Type part of a name. Filter searches the name, the group and the description. You can type what you want to do, even if you do not know the name.
4. **What a mask is.** A mask is 1 number for each point of the surface: 0 means none, 1 means full, and values between give a soft edge. Masks decide where something appears, for example where a glow is visible.
5. **Clear the search.** Empty the Filter field. Empty the field to see every feature again. If a feature seems to be missing, check this field first.
6. **Colour features.** Color gives 1 colour. Tint multiplies a colour by another one. Color adjust changes brightness, contrast and saturation, which is how colourful it is.
7. **Texture and UV features.** A texture is an image that the shader reads. UV is a pair of numbers that says which part of the image each point of the surface shows. UV transform scales, rotates and moves the image, and UV scroll keeps it moving.
8. **Effects and animation.** Fresnel is weak where the surface faces you and strong at the edges, where it turns away. Wave is a number that rises and falls over time. Both are mostly used to control other layers.
9. **Where a new layer goes.** Click Color. A new layer is placed directly after the selected one. Its inputs are connected to the nearest earlier layer that gives the same kind of value.
10. **Reload the library.** File, Reload feature library reads the features from disk again. You only need it after adding or editing feature files yourself in `engine/res/designer/shader_features`.

## ReShader: work with layers

Select, switch off, blend, reorder and remove layers.

1. **A chain of layers.** This design has 4 layers. Color gives an orange, Tint and then Color adjust change it, and Surface values holds a few fixed numbers.
2. **Select a layer.** Click Tint. The selected layer is highlighted, and its settings are shown below. New features are placed after it.
3. **Switch a layer off.** Clear the checkbox in front of Tint. The checkbox switches a layer off without losing its settings. A layer that is off passes on the value it received. Use this to see what a layer contributes.
4. **Switch it on again.** Tick the checkbox again. You can compare the ball with and without the layer as often as you like.
5. **Blend modes.** Open the list next to Tint and pick multiply. A blend mode is the rule for combining the result of a layer with the value it received. Normal replaces the value, multiply darkens it and screen brightens it.
6. **Blend opacity.** Drag Blend opacity to about 0.5. A layer with a blend mode gets 1 more setting. Blend opacity sets how much of the blend you see: 0 is none, 1 is all of it.
7. **The order matters.** A layer can only use results from layers above it. If you move a layer above one it depends on, that connection no longer works.
8. **Move a layer.** Click the up arrow on Surface values. Surface values does not depend on another layer, so it can go anywhere. The arrows move a layer 1 place at a time.
9. **Ambient occlusion.** Drag Ambient occlusion to about 0.4. Ambient occlusion is the soft darkening in corners and folds, where less light arrives. Surface values gives 1 number for the whole surface, and it is connected to the ao output. 1 does not darken, 0 darkens fully.
10. **Remove a layer.** Click the bin on Surface values. The bin removes a layer and every connection to it. ReShader has no undo, so if you are not sure, switch the layer off instead.
11. **The output is free again.** The ao output now says Not bound, because its layer is gone. Not bound means that the output uses its default value.

## ReShader: change values exactly

Use sliders, type numbers, pick colours and return to the default.

1. **Sliders.** Drag Saturation all the way to the left. Values with a useful smallest and largest number are shown as a slider. Saturation is how colourful something is: 0 is grey, 1 is unchanged.
2. **Type a number.** Hold Ctrl, click Contrast, type 1.5 and press Enter. Hold Ctrl and click a number to type it. Use this when you need an exact value such as 1.5.
3. **Back to the default.** Right click Saturation and pick Reset to default. Every value has a default, the number it had when you added the layer. Right click a value to restore it.
4. **Colours.** Change the tint to a green. Click the square to open a colour picker, or drag the numbers. This tint is a light blue that is multiplied with the orange.
5. **Strength.** Drag Strength to 1. Many features have a Strength. 0 leaves the value as it was, and 1 applies the full effect.

## ReShader: connect layers

Use the result of 1 layer to control another.

1. **What an input is.** An input is a value that a layer receives. Without a connection it uses its default value. You will make only its edge glow.
2. **Look at Fresnel.** Click the Fresnel layer. Fresnel compares the direction the surface faces with the direction you look from. The result is near 0 in the middle of the ball and near 1 at its edge.
3. **Connect it to the glow.** Open mask and pick fresnel.value. The mask input of Emission decides where it glows. Pick fresnel.value, the result called value of the Fresnel layer.
4. **A rim light.** The glow now appears only at the edge of the ball. This is called a rim light and is often used for shields and highlighted items.
5. **Make the rim thinner.** Drag Power to about 8. Power sets how fast the effect fades towards the middle. A higher number gives a thinner rim.
6. **Bright and dim entries.** In these lists, bright entries give exactly the type of value the input expects. Dim entries are of another type. A float is 1 number, and a float3 is 3 numbers, such as a colour.
7. **A fixed number instead.** Open mask and pick Constant. Constant gives the input a number that you set yourself. A field called Value then appears under the input. It starts at 0, so the glow disappears.
8. **Set the number.** Drag Value to about 0.3. 0 is no glow and 1 is the full glow everywhere.
9. **Remove the connection.** Open mask and pick Not bound. Not bound removes the connection. The input returns to its default value, which is 1 for this mask, so the whole ball glows again.

## ReShader: use a texture

Put an image on the surface and repeat it.

1. **Texture and UV.** This design has 2 layers. Texture reads an image. UV transform changes which part of the image each point shows. No image is chosen yet.
2. **Choose the image.** A Texture layer has a field called map for the image file. You can type a path, use the folder button, or drop a file on ReShader while the layer is selected.
3. **Repeat it.** Set both numbers of Scale to 4. Scale multiplies the UV numbers. A scale of 4 repeats the image 4 times in that direction, so each copy is smaller. The first number is across, the second is down.
4. **Rotate it.** Drag Rotation to about 45. Rotation turns the image around its middle. The number is in degrees, so 45 is half of a right angle.
5. **The connection.** The Texture layer takes its uv input from `uv_transform.uv`. Without that connection, the scale and the rotation would have no effect.
6. **Look at a flat side.** Click Cube. A cube has flat sides, so it is easier to judge an image on it than on a ball.

## ReShader: make it move

Make a glow pulse and an image slide.

1. **What Wave does.** Wave gives a number that rises and falls repeatedly. It draws nothing by itself. It becomes useful when it controls another layer.
2. **Make the glow pulse.** Open mask and pick `time_wave.value`. Connect the wave to the mask input of Emission. The glow then follows the wave.
3. **Speed.** Drag Speed to about 2. Speed sets how fast the wave repeats. A higher number makes the glow pulse faster.
4. **Minimum and maximum.** Drag Minimum to about 0.3. The wave moves between these 2 numbers. With a minimum above 0, the glow never goes out completely.
5. **The shape of the wave.** Open Wave and pick Square. Sine is smooth, Triangle rises and falls at an even rate, Square jumps between low and high, and Sawtooth rises steadily and drops at once. Square looks like a warning light.
6. **Moving images.** UV scroll moves an image over time. Add it before a Texture layer to make the image slide. Its Speed has 2 numbers, across and down.
7. **Which families can move.** Families with animated in their name can read the game clock. Pick 1 of those when your shader uses Wave or UV scroll.

## ReShader: use the preview

Turn, zoom, light and enlarge the preview.

1. **Look around.** Turn the ball. Hold the left mouse button on the ball and move the mouse to turn the view. Use the mouse wheel to move closer or further away.
2. **Ball or cube.** Click Cube. A ball shows how a shader looks on round shapes, and a cube shows it on flat sides and corners.
3. **Turn in steps.** This button turns the view by 30 degrees each time. The O key does the same.
4. **Move the sun.** This button turns the light of the preview by 30 degrees. The L key does the same, and so does dragging with the right mouse button.
5. **Studio or flat light.** Studio light shows the shape. Flat light shows only the base colour, without light, shadow or glow. In the game, unlit families are not affected by lights.
6. **The floor grid.** The grid shows where the ground is. Turn it off for a clean picture.
7. **Reset the view.** If you lose sight of the ball or turn it too far, this button resets the view and the light. The Home key does the same. Double-click the preview to reset only the view.
8. **Make it large.** This button hides everything except the preview. Click it again, or press Ctrl and Space, to bring the rest back.
9. **And small again.** Click the button again. Nothing was closed. The other parts were only hidden.
10. **When something is wrong.** If the layers do not fit together, a red label with the number of errors appears at the bottom left of the preview. Point at it to read the errors, or click it to open Compile output.

## ReShader: build and check a shader

Load a reference, compile, and read the result.

1. **From preview to game file.** The preview only needs your design. A file for the game also needs a reference: an existing shader for the same kind of material. RUT follows its input layout, so that your shader receives its textures and values where it expects them.
2. **Load a reference.** A shaderset pairs the vertex shader and the pixel shader that a material uses. It is stored in a .msw file. Reading it can take a few seconds.
3. **The same from the File menu.** Open reference shaderset... in the File menu asks for a .msw file and loads it as the reference. Your layers stay as they are. There is no need to click it now.
4. **The other entries.** The list can also show shaders of the game by name. They need the game files on your computer. For real work, pick one whose material is close to what you want to make.
5. **Reference ABI loaded.** The label is now green. RUT knows which inputs the game supplies, and it has rewritten your code to match them.
6. **Compile.** Open Build and click Compile, then wait for the result. This is only a test and does not touch the game. Ctrl and Enter does the same.
7. **Read the result.** These are the files that were made. Shaderset is the finished shader file, and pixel is the pixel shader made from your design. Click a name to open its folder.
8. **Red lines.** Red text is an error. Start with the first line, because later ones often follow from it. A line that says a material needs a reference material JSON is about packing: the shader file above it was still made.
9. **Check the ABI.** Open Build and click Check ABI. Check ABI builds in the same way and then shows the ABI report, which compares your shader with the reference.
10. **The ABI report.** When the build is finished, the plan shows how each input of your shader is matched with the reference. If something does not match, the build stops, because the game could show wrong colours or crash.

## ReShader: export and use the shader

Write the shader file and learn where it goes next.

1. **When you can export.** Export shaderset stays grey until 3 things are true: the design has no errors, the name is valid, and a reference is loaded. All 3 are done here.
2. **Export the shader.** Click Export shaderset, pick your folder, and wait until it is done. RUT asks for a folder and writes the shader there. RUT never replaces an older export. It adds a new number instead.
3. **Your files.** Click the name next to shaderset to see the file in Windows Explorer. This export is only for learning.
4. **A shader needs a material.** A shader has no effect in the game until a material uses it. A material combines a shaderset with textures and settings, and models use materials for their surfaces. Materials are made in ReDesign.
5. **Send to ReDesign.** After a build without errors, Send to ReDesign opens ReDesign with your shader already filled in. There is no need to click it now, because it would change what is open there.
6. **Pack into RPAK.** An RPAK is a package file that the game loads. There is no need to click it now.
7. **Uber buffer.** The switch at the left opens Buffers, where you can change the numbers a finished shader uses without building it again.

## ReShader: the light of TF|2 for Season 3

Make the shaders that give a Season 3 mod the bloom and exposure of TF|2. Both games must be installed.

1. **Bloom.** Bloom is the soft glow around bright areas. Open "File", then "TF|2 light for Season 3", click "Bloom..." and choose where to save. In a mod, it blooms as TF|2 does once mat_bloom_streak_cutoff_exposure_adapt is -1.
2. **Exposure.** Exposure sets the overall brightness of the image to suit the scene. Click "Exposure..." in the same menu and choose where to save. In a mod, the 2 shaders change every scene of the game.
3. **If the items are off.** Set the folder of the Season 3 game in Settings first.

## RePaint: create a palette

Order the camo textures, fix a file that does not match and build.

1. **Load 5 textures.** The 5th does not, so you can see what happens.
2. **Add your own textures.** Add DDS files opens a file window where you can pick several files at once. They are added to the end of the list. You do not need it now.
3. **Which files work.** Each file must be a single 2D texture saved as DDS with a DX10 header. RePaint does not convert or resize textures.
4. **Find the problem.** Check texture profiles says Needs input. It is 128 x 128, while the others are 256 x 256.
5. **Remove the file.** The cross takes a file off the list. The file itself stays on your disk. Scroll the list down to see the last file.
6. **Replace a file.** Click a file name to choose a different file for that place in the list. The order stays the same.
7. **Change the order.** The arrow moves a file up. The place in the list is the layer number, counted from 0. Keep the default look first.
8. **Texture profile.** The right side shows what the files have in common: the number of layers, the size, the format and the mip levels. Recompression is Off, so no quality is lost.
9. **Choose the output file.** Type a path or click the folder to choose a place. If the file already exists, RePaint replaces it without asking. Use a new name to keep an old palette.
10. **Build the palette.** Click Build palette and wait for Built. The button is grey until every step on the left is ready.
11. **Open the folder.** Open folder shows the results in Windows Explorer. The JSON file next to the palette lists each layer and the file it came from.

## RePaint: the preview

View a camo on different shapes and in different light.

1. **Pick a layer.** The tiles show every layer with its number. The selected tile has a coloured edge.
2. **Change the shape.** Pick Cube. The first box above the preview sets the shape. A cube shows the camo on flat sides.
3. **Change the light.** Pick Daylight. The second box sets the light. Studio is even, Daylight resembles outdoor light, and Rim light shines from behind.
4. **Turn it.** Drag in the preview. Hold the left mouse button in the preview and move left or right.
5. **Zoom.** Turn the mouse wheel over the preview. Turn the mouse wheel to make the picture larger or smaller.
6. **Reset the view.** Click the round arrow. Reset view restores the original angle, zoom and light.
7. **See it on the model.** In Apply to model the shape box also has Model. It shows your model with its game materials. For that, RePaint needs an RPAK that holds those materials.
8. **See the game material.** In Build material the shape box has Source. It shows the original material with the game shaders. It needs an RPAK and a Source GUID, so it also stays empty here.

## RePaint: apply to a model

Give a model 1 new skin for each camo.

1. **What this tab does.** A skin is a set of materials that a model can switch to. This tab adds a skin for every layer after layer 0. The shape of the model and its existing skins stay the same.
2. **The model.** The model must be an RMDL for Apex Season 3, version 54. It must already have a 2nd skin that uses camo materials.
3. **The material list.** The model identifies its materials only by numbers, called GUIDs. This JSON file says which material each GUID belongs to. If a file named `materials_by_guid.json` is next to the model, RePaint finds it by itself.
4. **Layer count.** This is the number of layers in the palette. RePaint reads it from the palette report, or counts your textures if there is no report yet.
5. **Palette report.** If you built your palette earlier, choose its JSON report here. The layer count then comes from that file. You can leave this empty.
6. **Namespace.** This name becomes part of the path of the new materials. Use the same name here and in Build material, or the model will not find them.
7. **Where the new model goes.** The new model gets its own name ending in .camo.rmdl, and your original is not changed. An older file with the same name is replaced without asking.
8. **Apply the palette.** Click Apply to model at the bottom left and wait for Built. Click the button yourself to start.
9. **Read the skin mapping.** Skin mapping shows which skin each layer became. Layer 0 keeps skin 0.
10. **Now the materials.** Each new skin points to a material that does not exist yet. You make these in Build material, 1 for each layer after layer 0.

## RePaint: build a material

Make the material that shows a camo on the model.

1. **What this tab does.** This tab copies a camo material and ties the copy to 1 layer of the palette. Repeat it for each layer your model uses.
2. **The material file.** This is the JSON file of an exported material. The material must have its camo override turned on.
3. **Pick the layer.** Click a tile to choose the camo. The box on the left changes with it.
4. **Or use the box.** The box lists the same layers. If the Create palette tab has no textures, you type the layer number here instead, from 0 to 254.
5. **Uber data.** This file holds the settings of the material, such as its colours. RePaint looks for a .uber file with the same name as the material.
6. **Shader profile.** This JSON file describes the modified shader that can read a palette. RePaint looks for `camo_patched.json` next to the material.
7. **The 2 GUIDs.** Palette GUID identifies your palette texture in the game. Source GUID identifies the original material. Both are filled in when the material file contains them.
8. **Namespace.** Use the same name as in Apply to model. It is part of the path where the model looks for the material.
9. **Build the material.** Click Build material at the bottom left and wait for Built. The file names include the layer number, so each layer gets its own files. If they already exist, they are replaced without asking.
10. **What was written.** There are 3 files: the material, its uber data and a report. The report has a route, the path the material must have when you pack it into an RPAK.
11. **The last step.** RePaint makes the files but does not install them. To see the camos in the game, pack the palette, the model and the materials into an RPAK, for example with RePackage.

## RePaint: advanced options

Find every field in 1 place, the preview package and more.

1. **Open Advanced.** Click Advanced. Most work never needs this window. It has every field of the open tab and a few extras.
2. **Switch the tab here.** The 3 buttons at the top switch to another tab of RePaint. They also close this window.
3. **All fields.** These are the same values as on the page, and changing one here changes it there too. Hover over a long value to read all of it.
4. **A field found only here.** Some materials have a second material linked to them, called the colpass material. This optional JSON file lists those by GUID, so that they are copied for the layer too.
5. **Additional arguments.** Text here is added to the end of the command. It is meant for people who know the command line. Leave it empty if you are not sure.
6. **Preview package.** Choose an RPAK from your game here to use its materials in the Model and Source previews. The package is only read.
7. **Copy buttons.** Copy command puts the full command on the clipboard. Copy log does the same with the messages of recent jobs. Both are useful when you ask someone for help.
8. **Job queue.** This row shows whether RUT is working, how many jobs are waiting and how many are finished. The buttons cancel the job, clear the log and save the log. Cancel stops every waiting job, not only those from RePaint.
9. **Close it.** Click Done. Done closes the window. Your values are kept.

## Buffers: edit every kind of field

Colours, numbers, switches and groups.

1. **Colours.** Click the square of `albedo_tint` and pick a colour. A field with a colour in its name has a coloured square. Click the square to open a colour picker. The numbers beside it are red, green and blue, where 0 is none and 1 is full.
2. **Single numbers.** Drag gloss to about 0.9. Drag left or right to change a number, or hold Ctrl and click it to type an exact value. Gloss is how polished a surface is: 0 is dull and 1 is close to a mirror.
3. **Switches.** Click the checkbox of `use_stripes`. A field that is only on or off has a checkbox. This one makes the shader draw stripes. They do not show in this rough preview.
4. **Groups of numbers.** Click the text of `uv_tiling`, type 4, 4 and press Enter. Some fields hold 2 or more numbers separated by commas. `uv_tiling` sets how often a texture repeats across and down. Your text is applied only when you press Enter.
5. **Keep the same number of values.** Type 1, 1, 0 in `stripe_weights` and press Enter. A field with 3 numbers must keep 3 numbers. If you type too few or too many, the export stops and tells you which field is wrong.
6. **Grey fields.** Some shaders have fields shown as grey text. RUT cannot edit those safely, so it leaves them as they are.
7. **Count your changes.** The label that ends in edited counts the fields you have changed. The same count is at the end of the row under the menus.
8. **Undo every change.** Click Reset edits. Reset edits discards all your changes and shows the loaded values again. There is no undo for a single field, so note a value before you change it if you may need it again.

## Buffers: start from an existing buffer

Open values that were saved earlier.

1. **Shader and Buffer.** The Shader field defines what the numbers mean, and the Buffer field supplies the starting values. Without a Buffer, every field starts at the shader's own default.
2. **Choose the saved values.** It has a blue tint, high gloss and stripes.
3. **Load again.** Click Load reflected fields and wait until the numbers change. A new file takes effect only after you load it. Loading discards any changes you have not exported.
4. **The saved values.** The fields now show the values from the file. You can change some of them and export a new version. The file you started from is never changed.
5. **The buffer must fit.** A buffer only fits the shader it was made for. If its size is different, loading stops with a message in the status bar and nothing is changed.
6. **Drop files instead.** You can also drag files from Windows onto Buffers. A .msw file goes into Shader and a buffer file goes into Buffer. Then load the fields.

## Buffers: export a buffer

Write your values to a file that a material can use.

1. **Change something first.** Drag gloss to about 0.8. Give the export a value of your own, so that you can recognise it later.
2. **Where the file goes.** Output is the name and location of the new file. RUT never replaces an existing file, so each export needs a new name.
3. **Export.** Click Export .uber and wait until it is done. RUT writes all fields in the exact layout the shader expects. The coloured button at the top right of Buffers does the same.
4. **Find your file.** The new file is at the path in Output. The Log tab holds the messages of the run, and the status bar shows the last one.
5. **Use the file.** A material uses 1 shader and 1 Uber buffer. In ReDesign, choose this file for a material that uses the same shader.

## Buffers: use the preview

Turn the preview, move its light and change its shape.

1. **Turn the preview.** Turn the ball. Hold the left mouse button and drag to turn the ball. Use the mouse wheel to move closer or further away.
2. **Sphere or Cube.** A cube shows flat sides and corners, and a sphere shows round surfaces. The button names the shape in use.
3. **Studio or Flat.** Studio light shows shape and gloss. Flat shows the plain colours without light or shadow, which is best for checking a tint.
4. **The floor grid.** The grid shows where the ground is, so you can tell up from down. Turn it off for a clean picture.
5. **Turn in steps.** The eye button turns the view by 30 degrees each time. The O key does the same.
6. **Move the light.** The sun button turns the light by 30 degrees and switches to studio light. The L key does the same.
7. **Reset the view.** This button resets the view and the light if you have turned them too far. The Home key does the same.
8. **Material preview.** This button gathers the same choices in 1 list: Sphere, Cube, Flat lighting and Floor grid. It is shown only when the preview is wide enough.
9. **View.** View, next to Material preview, hides or shows the right side, like the N key. In a narrow window it is replaced by a small button that opens the Uber buffer fields.
10. **Cube preview.** Open View and click Cube preview. Cube preview in the View menu also switches the shape. A check mark means that the cube is shown.
