# Interface, icons and text

ReInterface makes widgets, the native RUI pages edit game widgets, Atlas packs images and ReLocalize edits game text.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md).

## Jobs on this page

- [ReInterface: around the window](#reinterface-around-the-window)
- [ReInterface: build your first widget](#reinterface-build-your-first-widget)
- [ReInterface: move, resize and rotate on the canvas](#reinterface-move-resize-and-rotate-on-the-canvas)
- [ReInterface: add your own images](#reinterface-add-your-own-images)
- [ReInterface: live values with arguments](#reinterface-live-values-with-arguments)
- [ReInterface: animate a widget](#reinterface-animate-a-widget)
- [ReInterface: formulas and keyframes in detail](#reinterface-formulas-and-keyframes-in-detail)
- [ReInterface: open and check files](#reinterface-open-and-check-files)
- [Native RUI: around the window](#native-rui-around-the-window)
- [Native RUI: take a widget out of a game file](#native-rui-take-a-widget-out-of-a-game-file)
- [Native RUI: place a widget on screen or in the world](#native-rui-place-a-widget-on-screen-or-in-the-world)
- [Native RUI: add and animate image layers](#native-rui-add-and-animate-image-layers)
- [Native RUI: arguments and default values](#native-rui-arguments-and-default-values)
- [Native RUI: styles](#native-rui-styles)
- [Native RUI: render jobs](#native-rui-render-jobs)
- [Native RUI: transforms](#native-rui-transforms)
- [Native RUI: curves](#native-rui-curves)
- [Native RUI: relocations and raw data](#native-rui-relocations-and-raw-data)
- [Native RUI: fill in the preview](#native-rui-fill-in-the-preview)
- [Native RUI: build files for the game](#native-rui-build-files-for-the-game)
- [Native RUI: play a widget in Live](#native-rui-play-a-widget-in-live)
- [Native RUI: values, triggers and states in Live](#native-rui-values-triggers-and-states-in-live)
- [Native RUI: compare with a screenshot](#native-rui-compare-with-a-screenshot)
- [Native RUI: save pictures and videos from Live](#native-rui-save-pictures-and-videos-from-live)
- [Atlas: around the window](#atlas-around-the-window)
- [Atlas: add and remove images](#atlas-add-and-remove-images)
- [Your first icon atlas](#your-first-icon-atlas)
- [Move around the atlas canvas](#move-around-the-atlas-canvas)
- [Atlas: name, group and tag many images](#atlas-name-group-and-tag-many-images)
- [Atlas: put frames in the right order](#atlas-put-frames-in-the-right-order)
- [Atlas: padding, extrude and sRGB](#atlas-padding-extrude-and-srgb)
- [Atlas: sheet size and efficiency](#atlas-sheet-size-and-efficiency)
- [Atlas: make a particle flipbook](#atlas-make-a-particle-flipbook)
- [Atlas: check pixels in the Inspector](#atlas-check-pixels-in-the-inspector)
- [Atlas: the UI image limit](#atlas-the-ui-image-limit)
- [Atlas: work on several sheets](#atlas-work-on-several-sheets)
- [Atlas: when a build fails](#atlas-when-a-build-fails)
- [Save the finished sheet](#save-the-finished-sheet)
- [Atlas: menus and shortcuts](#atlas-menus-and-shortcuts)
- [ReLocalize: fill in a missing text](#relocalize-fill-in-a-missing-text)
- [ReLocalize: files and languages](#relocalize-files-and-languages)
- [ReLocalize: find the rows that need work](#relocalize-find-the-rows-that-need-work)
- [ReLocalize: change a text](#relocalize-change-a-text)
- [ReLocalize: settle a conflict](#relocalize-settle-a-conflict)
- [ReLocalize: check scripts and fonts](#relocalize-check-scripts-and-fonts)
- [ReLocalize: issues, Output and Log](#relocalize-issues-output-and-log)
- [ReLocalize: write a new file](#relocalize-write-a-new-file)
- [ReLocalize: texts from Apex packages](#relocalize-texts-from-apex-packages)

## ReInterface: around the window

The layers, the canvas, the properties and the timeline.

1. **Widget mode.** "Widget" is for building your own piece from layers. "Game RUI" is for editing a piece taken out of the game. RUI is the name of the game's interface format. "Prompts" is for [use prompts](interactions-and-scenes.md).
2. **The project name.** The name of the open widget is shown here. "(unsaved)" means you have changes that are not in a file yet.
3. **The layer list.** A layer is 1 item in the widget, such as a shape, some text or an image. This list shows every layer. Layers lower in the list are drawn on top of the ones above them.
4. **Show and hide.** The checkbox beside a layer shows or hides it, which is useful when 1 layer covers another.
5. **Arguments.** An argument is a named value that can change while the widget is on screen, such as a health number or a player name. Text and animations can read it.
6. **The canvas.** This is the preview of your widget. Click any item to select its layer. The selected layer gets a frame with small square handles.
7. **Fit the view.** Click Whole canvas. "Fit layers" zooms to the layers. "Whole canvas" shows the full area of the widget, including the empty parts, so you can check where a piece sits on the screen.
8. **The properties panel.** This panel lists everything about the selected item: its name, position, size, colour and animation. A change is applied when you leave the box you typed in.
9. **The timeline.** Click the play button. Widgets can be animated, so there is a timeline under the canvas. The play button or the Space key starts and stops it. Drag along the ruler to look at a single moment.
10. **The status line.** The line at the bottom shows what the tool is doing. Problems appear in red and say what is wrong. Look here first when something does not work.
11. **Resize the panels and text.** Drag the thin line between the list and the canvas to make the list wider. The line beside the properties works the same way. If the text is too small, open "File" and drag "Text size".

## ReInterface: build your first widget

Start with an empty widget, add a panel and text, then save.

1. **Start with an empty widget.** To start a widget of your own later, open "File" and choose "New widget". If you have unsaved work, the tool asks first. "Save" keeps that work, "Discard" throws it away and "Keep editing" returns to it.
2. **Name it.** Type My first widget in Name, then click outside the box. Click "Canvas" at the top of the list to see the settings of the whole widget. The canvas is the area your widget is drawn on. "Width" and "Height" are in pixels, the dots that make up a screen. 1920 by 1080 is a common screen size.
3. **Pick a background.** Type #18222C in Background, then click outside the box. "Background" is the colour behind your layers. It is written as # and 6 digits or letters from A to F: the first 2 are red, the next 2 are green and the last 2 are blue. You can also click the colour box to pick a colour.
4. **Add a shape.** Click + beside Layers and choose Shape. The + button beside "Layers" adds a new layer. A shape is a plain coloured box. It appears on the canvas already selected. This one will be the panel behind your text.
5. **Rectangle or ellipse.** "Shape" switches between a rectangle and an ellipse, which is an oval. Keep "rectangle" for a panel.
6. **Set the exact size.** Type 600 in Width and 200 in Height, then click outside the box. Typing a size is the best way to make 2 items match exactly. The value is applied when you leave the box.
7. **Choose the anchor.** Choose center in Anchor, then type 0 in X and in Y. The anchor is the point of the canvas that a position is measured from. With "center", an X and Y of 0 put the layer in the middle. With "`bottom_left`", the layer stays tied to the bottom left corner. Pick the corner or side your widget belongs to.
8. **Colour and opacity.** Type #263B4D in Color and 0.8 in Opacity, then click outside the box. "Color" sets the colour of the layer. "Opacity" is how solid it is: 1 is fully solid and 0 is invisible. At 0.8, a little of the background shows through.
9. **Add text.** Click + beside Layers and choose Text. Text is a layer too. It says "SAMPLE TEXT" until you change it. New layers go to the bottom of the list, so the text is drawn on top of the panel.
10. **Write your own words.** Type READY in Text, then click outside the box. "Text" holds the words and "Font size" sets the size of the letters. "Align" places the words at the left, center or right of the layer's own box.
11. **Change the order.** Right-click a layer to see the menu. Right-click a layer in the list to move it. "Move up" puts it further back and "Move down" brings it further forward. If your text ever disappears, it may be behind a panel.
12. **Undo a mistake.** Press Ctrl+Z, or open File and choose Undo. Changes to the widget can be undone. Ctrl+Z steps back and Ctrl+Y steps forward again. The same commands are in the "File" menu as "Undo" and "Redo".
13. **Save your widget.** Open File and choose Save. "Save" writes the open widget to its file and replaces what was there. "Save as..." asks for a folder and a name first, so use it to keep a copy or to save a new widget. The tool checks the widget before writing it.

## ReInterface: move, resize and rotate on the canvas

Work with the mouse, select several layers, copy and delete.

1. **Drag a layer.** Drag the panel to a new place. Point at the panel on the canvas, hold the left mouse button and drag. The layer follows the mouse, and its X and Y change with it. Release the button to drop it there.
2. **Resize with the handles.** Drag 1 of the small squares around the panel. The selected layer has 8 small squares around it. Drag a corner to change width and height together, or drag a side to change only 1 of them.
3. **Rotate.** Turn the panel, or type 15 in Rotation and click outside the box. Move the mouse just outside a corner of the selected layer, then drag to turn it. Hold Shift to turn in steps of 15 degrees. You can also type an angle in "Rotation".
4. **Snap into line.** Tick Snap if it is not ticked. "Snap" pulls a layer into line with other layers or the canvas as you drag it, so you do not have to type numbers. Hold Alt while dragging to ignore it for a moment.
5. **Select several layers.** Hold Shift and click Bar in the list. You can work on more than 1 layer at a time. Hold Shift and click another layer to add it to the selection.
6. **Copy, paste and duplicate.** Press Ctrl+D. Ctrl+C copies the selected layer and Ctrl+V pastes it. Ctrl+D duplicates it in 1 step and leaves the clipboard unchanged.
7. **Delete a layer.** Select the copy you made and press Delete. The Delete and X keys remove the selected layer at once, without asking. Ctrl+Z brings it back. You can also right-click the layer in the list and choose "Delete".
8. **Clear the selection.** Press Escape. Press Escape to select nothing. This hides the handles, so you see the widget as it will look.
9. **Add from the canvas.** Right-click the canvas. Right-click the canvas to open a small menu. It adds a "Shape", "Text", "Image..." or "Argument". "Paste" adds what you copied.
10. **See the whole picture.** Click Whole canvas. Before you finish, check where your layers sit in the full area. "Whole canvas" shows all of it, and "Fit layers" zooms back in.

## ReInterface: add your own images

Add a picture, tint it and see what the export makes.

1. **Add a picture.** Click + beside Layers, choose Image... and pick your file. A picture is a layer as well. PNG is a good choice because it can have transparent parts.
2. **Or drop it in.** You can also drag a picture from a folder and drop it on this page. This works for widget projects too. Drop 1 file at a time.
3. **The image path.** The widget does not contain the picture itself. "Image path" says where the file is. If you move or delete that file, the widget can no longer find it. "Browse..." picks another file.
4. **Tint the picture.** Type #FF8A2A in Color, then click outside the box. "Color" also works on pictures. White leaves the picture unchanged, and any other colour tints it.
5. **Open the Build menu.** Click Build. "Build" turns your work into files the game tools can use. In "Widget" mode it has 1 entry, "Export Apex images...", which is grey until the widget has a visible image layer.
6. **What the export makes.** "Export Apex images..." asks for a folder and creates a new folder inside it with an atlas recipe and a script. An atlas is 1 big picture that holds many small ones, and the recipe tells the packing tool how to build it. The script has commands that show and hide your images.
7. **What comes next.** The recipe must still be packed before the game can load it. The packing tools in this program, such as RePackage, do that.

## ReInterface: live values with arguments

Make text and shapes follow a value that changes.

1. **Why use an argument.** Imagine a health number that changes during a match. Making a new widget for each number would not be practical. An argument is a named value that the widget reads each time it draws, so 1 widget can show them all.
2. **Add an argument.** Click + beside Arguments. The + button beside "Arguments" adds a new argument. It gets a simple name, such as "arg2", which you change next.
3. **Give it a name.** Type a name in Name, then click outside the box. A short name without spaces is the easiest to use in text and formulas.
4. **Choose a type.** Choose int in Type. The type says what kind of value the argument holds. "string" is text. "int" is a whole number and "float" can have a decimal part. "bool" is yes or no, and "color" is a colour.
5. **Set the default.** Type 50 in Default, then click outside the box. "Default" is the value used until something changes it.
6. **Show it in text.** Open Insert argument and choose score. "Insert argument" adds an argument to the text of a layer. The tool writes {score} into the text, and the curly brackets mean "put the value here".
7. **Try another value.** Drag Value to the right, or double-click it and type 75. Under "Preview", the "Value" box tries a different value. The canvas shows it, but the default stays the same, so it is a safe way to test small and large values.
8. **Go back to the default.** Right-click the argument and choose Reset preview value. A test value stays until you reset it. Right-click the argument and choose "Reset preview value".
9. **Link a property.** Click the @ beside Opacity to see the list. The small "@" beside a property links it to an argument, which then controls that property. "Unlink" removes the link.
10. **Make a bar that fills.** Open Add preset and choose Fill from argument. The "Fill from argument" preset ties the width of a layer to a number argument that runs from 0 to 100. Afterwards, select that argument and change its "Value" to watch the bar move.
11. **Remove a link.** Click the button beside Width and remove what is there. A linked property shows the name of its argument, such as "@health". Click it and choose "Unlink" to use your own number again. If the property has a formula, the menu has "Remove expression" instead.
12. **Link a colour.** Click @ beside Color. A colour can follow an argument too, but only an argument of type "color". The menu says "No color arguments yet." until you add one. Use this when a script should set the colour, such as a team colour.
13. **Show or hide with an argument.** Choose false in Visible. "Visible" at the end of the properties sets whether the layer is shown when the widget starts. "true" means shown and "false" means hidden. Link it to an argument with the @, and a script can turn the layer on and off.

## ReInterface: animate a widget

Use presets, the timeline, keyframes and formulas.

1. **Set the length.** Click Canvas at the top of the list. "Duration (s)" is the length of the timeline in seconds. "Loop" makes it start again at the end. Both apply to the whole widget, so they are in the canvas settings.
2. **Add a preset.** Open Add preset and choose Fade in. A preset is a ready-made animation for the selected layer. "Fade in" makes the layer appear over half a second.
3. **Play it.** Click the play button under the canvas. The play button runs the timeline, and so does the Space key. Use either again to pause.
4. **Step through time.** Try the frame buttons. These buttons control the preview. "Reverse" plays backwards, and the stop button returns to 0 seconds. "Previous frame" and "Next frame" move 1 frame at a time. A frame is 1 still picture of the animation.
5. **Speed and frame rate.** Drag the box with the x to 0.5. The box with an x sets the playback speed. 0.5 is half speed, which helps you study a fast movement. The box with fps sets the frame rate, the number of frames in each second.
6. **Loop.** "Loop" in the playback controls repeats the preview. Turn it off when you want to see how an animation ends.
7. **Remove 1 animation.** Click the x beside Fade in. Each animation has its own row with an x. The x on "Fade in" removes that fade and leaves the others alone. "Undo" in the "File" menu brings it back.
8. **Combine animations.** Open Add preset and choose Spin. A layer can have more than 1 preset. The list also has "Fade out", "Spin", "Wobble", "Pulse", "Blink", "Bob", "Shake", "Slide in from left" and "Pop in".
9. **Icon.** Click Clear. Clear the animation
10. **Open Advanced.** Click Advanced. "Advanced" shows the values behind the presets. "Fade in (s)" and "Fade out (s)" are times in seconds.
11. **Keyframes.** Type opacity: 0=0, 1=1 in Keyframes, then click outside the box. A keyframe says "at this time, have this value", and the tool fills in the values between keyframes. Write 1 property on each line. The line below makes the layer appear over 1 second.
12. **Marks on the timeline.** Click a mark on the timeline. The keyframes of the selected layer appear as marks on the timeline. Click a mark to jump to that moment.
13. **Expressions.** Empty Keyframes, type opacity = 0.4 + 0.6 * pulse(time) in Expressions, then click outside the box. An expression is a small formula that is worked out while the widget plays. This one makes a layer pulse. The word time is the current moment on the timeline, in seconds. Keyframes override an expression for the same property, so empty the Keyframes box first.
14. **When a formula is wrong.** If a formula cannot be used, a message that starts with "Expression error" appears in this panel, or the red line at the bottom explains the problem. Correct the formula, or press "Clear" and try again.

## ReInterface: formulas and keyframes in detail

Make layers move, blink and react to values with your own formulas.

1. **Where formulas live.** Click Advanced. The "Expressions" box holds formulas. A formula is a line such as x = 40. The left side is the property, and the right side is worked out for every frame. Write 1 formula on each line.
2. **What you can change.** A formula can control "x", "y", "width", "height", "rotation", "opacity", "`font_size`", "visible" and "color". Write the names exactly like this. A property with a formula ignores the number in its own box.
3. **Rotate over time.** Type rotation = time * 90 in Expressions, then click outside the box. The word time is the number of seconds since the start. Multiply it to set a speed: "rotation = time * 90" turns the layer by 90 degrees each second.
4. **Move up and down.** Type y = -40 + 20 * sin(time * tau) in Expressions, then click outside the box. "sin" makes a smooth wave between -1 and 1. The word tau is 1 full turn, so sin(time * tau) makes 1 wave each second. Multiply it by the distance to move, then add the layer's resting position.
5. **Use an argument.** Type width = 480 * clamp(health / 100, 0, 1) in Expressions, then click outside the box. The name of an argument works as a number. Here "health" goes from 0 to 100 and the full bar is 480 wide. "clamp" keeps a number between 2 limits, so the bar never grows past its frame.
6. **Show it only at certain times.** Type visible = health < 30 in Expressions, then click outside the box. A comparison is either true or false, and "visible" can use the result. "visible = health < 30" shows the layer only when health is below 30. Join 2 comparisons with && for "and" or || for "or".
7. **Choose between 2 numbers.** Type opacity = select(health < 30, 1, 0.5) in Expressions, then click outside the box. "select" takes a condition and 2 numbers. It gives the first number when the condition is true and the second when it is false. "opacity = select(health < 30, 1, 0.5)" makes the text solid only when health is low.
8. **More functions.** "lerp(a, b, t)" goes from a to b as t goes from 0 to 1. "pulse(time)" rises and falls smoothly once each second. "frac" keeps only the part after the decimal point, so frac(time) restarts every second. "round", "floor" and "ceil" make whole numbers.
9. **The fx button.** Click fx beside Opacity. A property with a formula shows "fx" on its small button instead of "@". Point at it to read the formula. Click it to choose an argument or "Remove expression".
10. **Write keyframes.** Type rotation: 0=0, 2=360 in Keyframes, then click outside the box. In "Keyframes", each line starts with a property and a colon, followed by pairs of a time and a value. "rotation: 0=0, 2=360" turns the layer once in 2 seconds.
11. **Choose an ease.** Type rotation: 0=0, 2=360 `ease_in_out` in Keyframes, then click outside the box. An ease sets how a movement speeds up and slows down. Write it after a value. "`ease_in`" starts gently, "`ease_out`" ends gently and "`ease_in_out`" does both. "linear" keeps a constant speed, "step" jumps and "sine" is a soft curve.
12. **Formula and keyframes together.** Click the x beside rotation. A property can have both a formula and keyframes. The keyframes then take priority and the formula does nothing. If a formula seems to be ignored, look for a row with the same property that says "(keyframes)" and remove it.

## ReInterface: open and check files

Open saved widgets and read reports.

1. **Open a saved widget.** "Open..." in the "File" menu opens a widget project, which is a small text file that ends in .json. You can also drop the file on this page.
2. **Unsaved changes.** If you open or start another widget before you save, the "Unsaved project" window asks whether to save them first. If saving fails, your widget stays open.
3. **Keep your work.** Click Keep editing. "Keep editing" closes the window and nothing is lost. "Save" writes the widget and then goes on. "Discard" cannot be undone, so press it only when you are sure.
4. **The Tools menu.** Click Tools. "Tools" holds commands that work on files. "Check" reads a file and describes it. "Build" makes a file for the game. "Many at once" works on many files.
5. **Read a layout text file.** Choose Read a layout text file... "Read a layout text file..." reads a text file made by RSX, a program that looks inside game files. The file lists the arguments of 1 interface piece.
6. **Read the report.** Read the report, then click Close. The report opens in its own window and lists what the tool found. "Copy report" copies the text to the clipboard so you can paste it elsewhere. "Close" closes the window.
7. **See it again.** Choose Last report... "Last report..." at the bottom of "Tools" shows the newest report again. Most of the other entries work on game files.

## Native RUI: around the window

The "Game RUI" tab opens a widget taken from a game.

1. **Game widgets.** RUI is the format Respawn's games use for interface pieces such as health bars, prompts and counters. Each piece is called a widget. The "Game RUI" tab of ReInterface opens a widget taken from a game, shows how it is built and lets you change it. Your changes stay in RUT until you save or build.
2. **Where widgets come from.** Games store widgets in RPAK files. An RPAK is a package that holds many game files. Taking a widget out of it is called decompiling, and gives you a folder with a file named control.json, which is what you edit here.
3. **Edit and Live.** "Edit" shows the parts of the widget and lets you change them. "Live" plays the widget over time.
4. **The parts list.** Click Arguments. The widget is divided into parts, and each name in this list opens 1 of them. "Arguments" holds the values the game sends to the widget. "Show every part" adds the technical parts.
5. **The selected part.** This panel shows the selected part and the values you can change. The numbers follow the game's own format, so change 1 thing at a time and look at the result.
6. **The preview.** This area shows the widget. Without the pictures or fonts it uses, you only see a message here.
7. **Preview options.** Click Refresh preview. "Refresh preview" redraws the preview with your unsaved changes. Other options appear in this box when the widget needs them.
8. **Make more room.** Drag the lines beside the preview to change the width of the panels. A wider right panel helps with long names.
9. **The status line.** The line at the bottom shows what is happening. Red means a problem and gives the reason.

## Native RUI: take a widget out of a game file

Browse a package, open a widget and keep a copy. Needs a game file of your own.

1. **Browse the game.** Open File and choose Open a game RUI... "Open a game RUI..." in the "File" menu lists the widgets of your installed games. It changes nothing.
2. **Find and open a widget.** Type part of a name to shorten the list. Click a widget to open it. "Other package..." lists the widgets of a file you pick yourself. You can also drop a game package on the ReInterface page.
3. **Keep a copy.** Choose Save project... and pick a folder. A widget from a game is kept in a temporary folder at first. "Save project..." asks for a folder and writes the project there with your changes.
4. **Open it next time.** To continue later, choose "Open..." and pick the control.json file in the saved folder. Keep the files beside it, because the project needs them.

## Native RUI: place a widget on screen or in the world

Choose where a script shows the widget.

1. **Set the resolution.** "Resolution" is the width and height of the widget's own drawing area. Every position inside the widget is measured on this area, so change it only when you need a different shape.
2. **Choose a placement.** Choose World plane in Placement. "Placement" sets how a script shows this widget. "Screen / viewmodel" puts it on the screen. "World plane" puts it on a flat surface in the game world, like a sign, and "World sphere" wraps it around part of a sphere. "Nested widget" puts it inside another widget.
3. **Place a world plane.** Change a number and look at the preview. "Position" is where the surface starts. Its 3 numbers are a position in the world. "Right" and "Down" set the direction and length of the width and the height. "Attach to" is the name of a point to attach the widget to.
4. **Clip at the plane.** Tick Cut at the edges and look at the preview. "Cut at the edges" controls clipping for a plane in the world. When it is on, anything that goes past the edges of the plane is cut off.
5. **Things in front of the widget.** Tick Preview depth cut. In the world, a wall can stand in front of your widget. "Preview depth cut" simulates this. "Depth from surface origin" then appears and sets how far away the cut is. Both affect only the preview and do not change the widget.
6. **Compare with the game.** "Compare with the running game" asks a running game to draw the widget in the world and shows the picture here. Use it to check the preview against the real result. It needs a running game and a widget from it.
7. **Place it on a sphere.** Choose World sphere in Placement. "World sphere" bends the widget around part of a sphere. "Radius" is the size of the sphere. A larger radius gives a flatter widget.
8. **How far it wraps.** Change an arc and look at the preview. "Horizontal arc (degrees)" and "Vertical arc (degrees)" set how far the widget reaches around the sphere. 360 is all the way around. "Detail (degrees per step)" is the size of each flat piece that makes up the curve. Smaller pieces look rounder.
9. **Put it inside another widget.** Choose Nested widget in Placement. "Nested widget" shows this widget inside a larger one. "Parent argument name" is the name of the argument in the larger widget that receives it. The preview shows only the inner widget, before the larger one positions it.
10. **Put it in a sentence.** Choose Embedded text in Placement. "Embedded text" puts the widget in a line of text, like a button picture in a hint. "Preview text before" and "Preview text after" show how the widget looks between words. They affect only the preview.
11. **The name in the sentence.** "Text substitution name" is the word a script uses to mark the widget's place in the sentence. The tool starts with the name of your widget.
12. **On an object or at the cursor.** Choose Static prop in Placement. "Static prop" is for a map object that carries the widget, such as a screen on a wall. The object itself names the widget, so there is nothing to fill in. "Cursor tooltip" is for a hint beside the mouse pointer in a menu.
13. **Draw group.** Choose Screen / viewmodel in Placement. "Draw group" appears for "Screen / viewmodel". "HUD" is the information on your screen while you play. "Cockpit" and "Viewmodel" are for things close to your eyes, such as your weapon. "Post effects" is drawn with the screen effects.
14. **Draw order.** "Draw order" is a number that sets the drawing order when widgets overlap. If another widget covers yours, try a different number and test it in the game.
15. **Export the script.** Choose Placement script... to see the window. "Placement script..." in the "Build" menu writes a script file with this placement. A script is a text file with instructions for the game. You choose the file name in the next window, and nothing is written until you press "Start".

## Native RUI: add and animate image layers

Put your own picture on a widget, animate it and let a script control it.

1. **Add an image layer.** Click Image layers on the left, then Add image layer... and pick your file. An image layer is your own picture on top of the widget. It must be a PNG file.
2. **Move and resize it.** Drag the picture to a new place. Drag the picture on the preview to move it, or drag the small square at its lower right corner to resize it. For exact numbers, use the "X / Y / width / height" boxes.
3. **Order and removal.** The list shows your pictures. "Move forward" brings a picture closer to the front and "Move back" sends it further back. "Remove image" takes it off the widget.
4. **Opacity and rotation.** Drag Opacity down to about 50. "Opacity" sets how solid the picture is, and "Rotation" turns it. Turning a picture also switches on "Controlled by scripts", which lets a script move the picture while the game runs. Scripts are written in Squirrel, the script language of these games.
5. **Your first keyframe.** Type a number in Time and click Add keyframe, for example 0. A keyframe stores how the picture looks at 1 moment. With "Time" at 0, "Add keyframe" stores how it looks at the start.
6. **Change the pose.** Type 1 in Time, then drag the picture somewhere else. A pose is the position, size, rotation and opacity of the picture. Go to another moment and give the picture a new pose. If "Edit pose at time" is shown, press it before you move the picture.
7. **The second keyframe.** Click Add keyframe again. The picture can now move between 2 poses. "Easing to next key" sets how it speeds up and slows down on the way. If a keyframe already exists at this time, the button says "Update keyframe". "Delete keyframe" removes it.
8. **Play it.** Click Play. "Play" runs the animation. Drag the slider to look at a single moment. Tick "Loop" to repeat.
9. **The keyframe list.** Click Keyframes to open the list. "Keyframes" lists each stored moment with its time. The number beside the name is the number of keyframes.
10. **Values a script can change.** Type `show_bar` = 1 in Widget arguments. "Widget arguments" lists named values, 1 per line, that a script can change while the game runs. The number after = is the starting value.
11. **Use the value.** Type opacity = `show_bar` * pulse(time) in Expressions. "Expressions" connects a property to a formula, 1 per line. With the line below, the picture fades in and out, and is visible only while `show_bar` is 1. An expression replaces the keyframes of that property.
12. **Use an input the widget already has.** Click Set an image input... Some widgets have an image input, a place the game fills with a picture. For these, the "Set an image input..." button appears. It gives the input a starting picture of your own.
13. **Choose the input.** A widget can have several inputs. "Image input" lists them by name.
14. **Use your own picture.** Click the button and choose a picture. The game reads pictures from an atlas, which is 1 big picture that holds many small ones. "Use my own picture..." asks for your picture and fills in its name for you. When you save or build the RUI, the picture is packed for the game and put beside it.
15. **Type the name.** If the picture is already in the game, type its name in "Picture name in the game". It is not a file on your disk. "Apply image" stays grey while the box is empty.
16. **Apply or cancel.** Click Apply image. "Apply image" stores the picture in your project. It does not write a game file, so build the widget to see it in the game. "Cancel" closes the window without a change.
17. **Build a widget with image layers.** Build a widget that has image layers with "Build for the game..." in the "Build" menu. "Build the package only..." is grey while there are image layers.

## Native RUI: arguments and default values

Read the values a game sends to a widget and change their starting values.

1. **Arguments of the widget.** Click Arguments on the left, then open the row health. Arguments are the values the game sends to the widget, such as a name or an amount. Each row shows the name and the type.
2. **Read a row.** The type comes after the name. A "float" is a number that can have a decimal part, and an "image" is a picture. "Details" at the bottom lists the data offset of each value. The parts "Styles" and "Render jobs" use the same number to point to it.
3. **Change a default.** Open the row health and change Default to 80. "Default" is the value the widget starts with. After you change it, "Restore the original" appears and brings the first value back.
4. **Put the original back.** Click Restore the original. "Restore the original" is shown only after you change a value. Use it when a change did not help.
5. **Rows without a default.** Some rows say "The game always sets this value." There is nothing to change in those rows.

## Native RUI: styles

Find the colours, tint and text settings of a widget and learn what a data offset is.

1. **What a style is.** Click Styles on the left, then Style 0. A style is a look that jobs can share: colour, tint, blending and, for text, the font. The line at the top says how many numbers each style has. Open "Style 0" to see them.
2. **What a data offset is.** Most boxes hold a data offset. The number is not the colour itself but the address in the widget's data where the colour is read. This lets a script change the value while the game runs. Never type a colour here.
3. **The main colour.** "Red", "Green" and "Blue" point to the 3 parts of the colour. "Alpha" points to its opacity. If 2 styles hold the same offsets, they always have the same colour.
4. **Change an offset.** Type a number in Red, for example 8. Changing an offset makes the style read another value of the widget. Here you make red read the value stored at byte 8. When the value is an argument, its name is shown after the box. In your own work, look under "Details" in "Arguments" for the offset of the value you want.
5. **Tint, hue and brightness.** The 4 tint boxes, such as "Tint red", point to a second colour that is multiplied in. "Hue" shifts the colour around the colour wheel. "Saturation" makes it stronger or greyer, and "Brightness" makes it lighter or darker. Styles for TF|2 do not have these.
6. **Blending.** "Blend" chooses between normal drawing and adding light, which makes a picture glow. "Premultiply" says whether the picture's colours are already multiplied by its alpha. If soft edges have a dark or bright rim, compare this value with a widget that looks right.
7. **Text styles.** Open Style 1 and compare it with Style 0. "Type" at the top of a style says what it is for. Type 0 is for text. Only text styles have "Font face" and "Text height". In TF|2 the first of them is "Font face ID", which is the number of the font itself.
8. **See the result.** Each job says which style it uses, so 1 change here can show in several places. "Refresh preview" redraws the preview with your change.

## Native RUI: render jobs

Read the drawing steps of a widget and learn what each value does.

1. **What a job is.** Click Render jobs. A widget is drawn in steps, and each step is a job. A job can draw text, a picture or another widget inside this one. They are listed in order, and later jobs are drawn on top.
2. **Read the table.** "Details" at the bottom holds a table. "Index" is the job's place in the order, starting at 0. "Family" says what the job draws, and "Type code" is the same as a number. "Byte offset" and "Bytes" say where the job is stored and how long it is.
3. **Open a text job.** Click Job 0. Open "Job 0", which draws text. Its values work like those in "Styles": most boxes hold a data offset, which is an address and not the value itself. Point at a box to see which ones do.
4. **Where a job is drawn.** "Transform frame" is the number of the box the job is drawn in. These boxes are worked out in "Transforms". "Clip frame" is a second box, and anything outside it is cut off.
5. **The text values.** "Text" points to the words. "Fit width" points to the width that long text shrinks to fit, and "Fit height" to how much its height shrinks too. "Wrap width" sets where a new line starts. "Alignment" and "Line gap" place the lines.
6. **Styles of a text job.** "Styles 1 and 2" and "Styles 3 and 4" hold the numbers of up to 4 styles, 2 in each box. Text can switch between them, for example to show a name in another colour.
7. **Open a picture job.** Click Job 1. "Job 1" draws a picture. "Image" points to the picture and "Mask" to a mask. A mask is a picture that hides parts of another one.
8. **Which part is shown.** "Left", "Top", "Right" and "Bottom" point to the edges of the drawn area. A health bar often moves only the right edge. The 4 boxes that start with "Image", such as "Image left", choose which part of the picture is used.
9. **Move, rotate and scale.** "Rotation" turns the picture around its pivot, the point that stays still. "Pivot x" and "Pivot y" place that point. "Move x" shifts the picture sideways and "Scale x" stretches it. Both have a box for y as well.
10. **Style, flags and mask space.** "Style" is the number of a style in "Styles". "Flags" holds several yes or no switches in 1 number. "Mask space" says how the mask is laid over the picture. Leave the last 2 as they are unless you copy them from a widget that works.
11. **Jobs that show a camera or movie.** Choose 3 in Live picture. Some jobs show a picture the game makes while it runs, such as a camera view or a movie. The game keeps these pictures in numbered places. "Live picture" picks the one the widget starts with. "The game decides" leaves the choice to the game.
12. **Undo the live picture.** Click Restore the original picture. "Restore the original picture" appears after you change the live picture. Some jobs say "Set by the game" here, which means there is nothing to choose.
13. **Jobs for nested widgets.** A job can also show a whole widget inside this one. Its "Nested widget" points to the inner widget.
14. **Look at 1 job.** With a widget from a game, an open job has the "Show only this" button, which draws only that job. The list in the preview options does the same, and "All layers" shows everything again.

## Native RUI: transforms

Change the list of rules that position and size the parts of a widget.

1. **What a transform is.** Turn on Show every part, then click Transforms. A transform is a rule that makes a box. It starts from another box and moves, resizes or turns it. Jobs are then drawn in these boxes. The rules run from top to bottom, and each rule can use the boxes made before it.
2. **The original rules.** Open a rule to change its numbers. "This rule has no numbers." means the rule has no numbers.
3. **Edit the list itself.** Click Edit transform program structure. To add, remove or reorder rules, press "Edit transform program structure". The tool makes a copy of the list for you to work on. Numbers you changed before are kept in the copy.
4. **Choose a rule.** Open New rule and look at the names. "New rule" lists every kind of rule. For example, "Resize" changes the size of a box, "Rotate" turns it and "Fit width" fits it to a width. "Reset" starts again from the whole canvas and needs no numbers.
5. **Add the rule.** Click Add rule. "Add rule" puts the chosen rule at the end of the list. It appears as a group, 1 kind of rule with 1 or more sets of numbers, which all start at 0.
6. **Open a group.** Click the second group. Each group is a row with the name of its rule. Open a group to see its numbers and buttons.
7. **The operands.** Click Operands 1. Operands are the numbers a rule works with, such as the box it starts from. "Operands 1" is the first set and makes the first box. What each number means depends on the rule, so compare it with the same rule in a widget that works.
8. **Make another box.** Click Add operands. "Add operands" adds another set of numbers, so the same rule makes 1 more box. "Reset" does not have this button, because that rule has no numbers.
9. **Remove a set.** Click Remove operands. Open a set of numbers to find "Remove operands". A group keeps at least 1 set, so the button is shown only when there are 2 or more. Jobs refer to boxes by number, so check "Transform frame" in your jobs after you remove one.
10. **Change the order.** Click Move up in the second group. "Move up" makes a rule run earlier and "Move down" makes it run later. The first group has no "Move up" and the last has no "Move down". Order matters, because a rule can only use boxes that already exist.
11. **Remove a rule.** Click Remove rule. "Remove rule" deletes the whole rule with all its numbers. The list keeps at least 1 group.
12. **Go back to the original.** Click Restore the original rules. "Restore the original rules" discards your copy and shows the rules the widget came with. It does not ask first, so save the project before you use it on real work.

## Native RUI: curves

Turn 1 number into another with a curve, and shape it key by key.

1. **What a curve is.** Click Curves. A curve turns 1 number into another. For example, time goes in and a size comes out. Widgets use curves for smooth movements and colour changes. The game calls them mappings.
2. **The table.** "Details" at the bottom holds a table of the mappings. "Byte offset" says where a curve is stored and "Data count" how much data it has. "Word A", "Word B", "Target page" and "Target offset" are the raw numbers the game reads. You edit the curves themselves above the table.
3. **Open a curve.** Click Linear curve 0. This curve came with the widget. Its name says what type it is and which number it has. "Linear" means straight lines between the points.
4. **Read the graph.** The input runs from left to right and the result from bottom to top. The line below the graph shows the lowest and highest result. "Channel 1" is the first number the curve gives.
5. **Change a key.** Open Key 1 and type 0.5 in Value 1. A key is 1 point of the curve. "Time" is the number that goes in and "Value 1" is the number that comes out. Open "Key 1" and change its value. The graph changes at once.
6. **Keep the times in order.** Each key needs a higher "Time" than the key before it. If 2 keys are in the wrong order, the graph is replaced by "Curve times must be finite and strictly ordered. Correct the time to bring the graph back.
7. **Add your own curve.** Click Add linear curve. "Add linear curve" adds a new curve with 2 keys, from 0 to 1. It gets the next free number.
8. **Add a key.** Click Append key. "Append key" adds a point at the end. It copies the last key and places it 1 later. More points let the curve change direction more often.
9. **Remove a key.** Open Key 1 and click Remove key. "Remove key" is inside an open key. A curve needs at least 2 keys, so the button is shown only when it has 3 or more.
10. **More than 1 result.** Type a number in Channels, for example 3. "Channels" is how many numbers the curve gives at once. A colour needs 3 or 4 of them. Each key then has a value for every channel. The graph always shows the first channel.
11. **Add a smooth curve.** Click Add Hermite curve. "Add Hermite curve" adds a curve that bends smoothly through its keys. Use it when a movement should start and stop gently.
12. **Tangents.** Open Key 1 and type 2 in Tangent 1. In a smooth curve, each key also has "Tangent 1", which sets how steep the curve is at that key. 0 is flat, a number above 0 rises and a number below 0 falls.
13. **Remove a curve.** Click Remove curve. "Remove curve" deletes a curve you added. Curves that came with the widget cannot be deleted, because other parts of the file point to them.

## Native RUI: relocations and raw data

Look at the bytes of a widget and compare 2 widgets.

1. **What a relocation is.** Turn on Show every part, then click Relocations. A game file is divided into blocks called pages. A relocation is a link that says "the data for this place is over there". You cannot edit relocations here. The tool writes them again when it builds the widget.
2. **Read a link.** "Source page" and "Source offset" say where the link is stored. "Target page" and "Target offset" say where it points. "This RUI has none." means the widget has no links.
3. **Open a data block.** "Raw sections" lists the data blocks of the widget with their sizes. All files are made of bytes, and each byte is a number from 0 to 255. Click a block to see its bytes.
4. **Raw sections.** Read the bytes
5. **What raw data is useful for.** If 2 versions of a widget behave differently, open the same block in both and look for bytes that changed. An offset from "Styles" or "Render jobs" tells you which byte to look at.

## Native RUI: fill in the preview

Replace what the game would supply, so you can see the widget. Most options need a widget from a game.

1. **What the box tells you.** "Some layers need values from the game" means the game would normally supply something here. The next steps show how to fill it in.
2. **Missing parts.** When the preview cannot find something, the message "Missing dependencies or runtime inputs" names it. A dependency is a file the widget needs, such as a picture or a font.
3. **Add missing files.** Pictures are often stored in another package. With a widget from a game, "Add a game file" lets you choose that package, and the preview can then use the files inside. This needs game files of your own.
4. **Sample values.** The game normally supplies the numbers and the text. "Use sample numbers" and "Fill missing text with samples" add stand-ins so you can see the layout. You can change them under "Sample numbers" and "Preview text". These options appear when the widget has such values.
5. **Counters that belong together.** Some widgets show the same number in more than 1 place, such as the ammo left and its bar. "Same counters in every RUI" uses the same test number for all of them. "Reset sample numbers" returns to the numbers the tool chose.
6. **Your own words.** "Preview text" has a box for each text job that has no words yet. Type a long name and a short name to check that both fit. These words are only for the preview.
7. **Values the game works out.** The game works out some values with its own code, which the preview does not have. "Values from the game" lets you type them. In a text box, press Enter to apply.
8. **Layers that cannot be drawn.** If the position of a layer depends on the game, the layer is left out. "Outline layers that cannot be drawn" shows where such a layer is, so you know that it exists.
9. **Pick 1 layer.** The list named "All layers" selects 1 layer. The preview then shows only that layer, and more options for it appear below. "Missing" names what the layer still needs.
10. **Your own files for 1 layer.** When you select 1 layer in the list, more options can appear. Depending on the layer, you can use a local image, use a local mask or open the inner RUI. A mask is a picture that hides parts of another picture. An inner RUI is another widget shown inside this one.
11. **Name the picture yourself.** Layers that show a camera, a movie or a scene have a box for the "Name of a game picture". Type the name of a picture from an added game file. Then press "Use this picture".
12. **Fill a camera picture.** For a layer with a live picture, "Use a picture file..." shows a file of yours. "Use the captured scene" uses the scene from a capture you opened. A screenshot is enough when you only need to judge the layout.
13. **Take a picture from the game.** "Take it from the game" copies the live picture from a running game. There can be several versions of it, and "Version" picks one. The game must be running and showing a widget of yours.
14. **Preview appearance.** "Fit to what is drawn" fits the view to what the widget draws. "Glow on dark" adds the picture's light to the background, as glowing surfaces do. "Without colour" shows the widget in grey. These options change only the preview, not the widget.
15. **Values from a running game.** "Use values of the running game" reads the widget's values from a game that is already running. "Open saved values" loads them from a file. "Back to test values" returns to the normal preview. Use these with a widget from your own game.

## Native RUI: build files for the game

What each entry of the Build menu makes and how to test the result.

1. **The Build menu.** Click Build. "Build" turns the open project into files. In this mode it has 4 entries. Each one opens a window where you choose the output. Nothing is written until you press "Start".
2. **Everything or only the package.** "Build for the game..." makes a folder with the widget's package and the extra files it needs. Use it for widgets with image layers. "Build the package only..." makes only the package from the project, and works only without image layers.
3. **Fill in the window.** "RUI project or package" is your project. "Output location" is where the new files go. A box without a * can stay empty.
4. **Read the whole window.** The settings you need are at the top. "Advanced" holds the ones most people can leave alone. If your project has image layers, a line tells you how many pictures are added.
5. **Run the build.** Click Cancel. "Start" starts the build once the boxes are filled in correctly. Use a widget of your own for a real build.
6. **The code template.** "C++ code template..." writes a starting code file for people who can write C++. Otherwise you can ignore it.
7. **Test in game.** "Test in game" is grey until you have built for the game. It does not start the game. It opens a list of console commands for the widget you built. The console is the window in the game where you type commands.
8. **Copy the commands.** Click a command's button in this window to copy it, then paste it into the game console. "Copy commands" copies them all. Under "Try values" you can try values first, and "Reset to defaults" puts the defaults back.
9. **Find the files.** "Open the folder" in the same window opens the folder with everything the build made. Copy the files from there to your mod.
10. **Check layer data.** "Check layer data..." in the "Tools" menu checks a file with the layers of a widget. It only reads, so nothing on your disk changes.
11. **Many widgets at once.** Click Tools to see the entries. The "Tools" menu can also work on whole sets. "Take out every RUI of a package..." saves all widgets of a game file and "Build every project in a folder..." builds many projects. "Check every RUI of a package..." only checks and writes no files.

## Native RUI: play a widget in Live

Look at the stage, play the widget and show several together. Needs a widget from a game.

1. **The stage.** Click Live. "Live" plays the widget on a stage, which stands in for the game screen. The widget you have open is placed on it for you.
2. **3 ways to view it.** Click Layers. "Screen" shows the finished picture. "Layers" pulls the drawing steps apart so you can see what is in front. "World" shows the widget on its surface in the game world. In "Layers" and "World", drag to turn the view.
3. **Zoom and move.** Zoom with the wheel, then click Fit RUI. Turn the mouse wheel to zoom. Hold the middle mouse button and drag to move the view. "Fit RUI" fills the view with the widget and "Whole stage" shows the full stage. In "Layers" and "World", "Front" returns to a straight view.
4. **See real pixels.** Click 100%. "100%" shows the stage so that 1 pixel of the game is 1 pixel of your screen. Use it to judge sharp edges and small text.
5. **Spread the layers.** Drag Layer gap to the right. In "Layers", "RUI gap" sets the space between widgets and "Layer gap" sets the space between the drawing steps of 1 widget. A larger gap makes it easier to see what covers what.
6. **Play and scrub.** Click the play button. The play button and the Space key start and stop the widget. Drag along the ruler to go to any moment. The boxes beside the play button set the speed, the frame rate and the length of the timeline.
7. **Several widgets together.** "Keep on stage" keeps this widget here when you open another one, so you can see both. "Add open RUI" adds another copy. Each widget in the list has buttons to hide it or take it off the stage.
8. **Add a copy.** After you press "Keep on stage", the button becomes "Add open RUI". It puts another copy of the open widget on the stage, including your unsaved changes. Use it to see the same widget with 2 sets of values.
9. **The list of widgets.** Click a name to choose the widget you work on. The tabs on the right then show its values. The eye hides or shows it, and the x takes it off the stage. Your project stays open.
10. **Messages under a name.** "Simulating" means the tool is still working out the frames, so wait a moment. "The RUI hides itself at this time." is not an error: the widget is meant to be invisible at that moment. Other lines say what the game would supply, and you can add that in "Edit".
11. **When a widget fails.** An error is shown under the name of the widget, with a "Try again" button. Fix what the message names, such as a missing file, and then press the button.
12. **Stage size.** "Pixels" is the size of the stage. "Use RUI size" matches it to the widget. "Game time at 0 s" is the game clock at the start of the timeline, which matters for widgets that count time.
13. **Place it on the stage.** The "Place" tab has the same "Placement" as "Edit". In "Screen" you can also drag the widget on the stage. "Reset position" puts it back.
14. **Exact position and scale.** Under "On the stage", "Position" moves the widget sideways and up or down. "Scale" makes it larger or smaller, and 1 is the normal size. These settings apply only to the stage and do not change the widget.

## Native RUI: values, triggers and states in Live

Change what a widget shows and make it react at a chosen moment. Needs a widget from a game.

1. **Change values.** Change a value and watch the stage. Each row in the "Values" tab is an argument the game can set. Change one and watch the stage. The name of a changed value turns orange. Click the name and choose "Reset to default" to undo the change.
2. **Start with useful values.** Click Use sample values. A widget often starts empty, because the game has not sent anything. "Use sample values" fills the numbers you have not changed with the test numbers from "Edit". The button is shown when the widget has such numbers.
3. **Names in another colour.** Without the game, some widgets would stay hidden. The tool then picks values that make them show, and a line says "Names in this color hold preview values. Point at a name to see where its value came from. After you change one, click its name and choose "Use the preview value" to get the picked value back.
4. **Time values.** Some values are a moment in game time, such as the start of a countdown. Their "Now" button sets them to the current moment on the timeline. Drag along the ruler to a moment first, then press it.
5. **Change a value at a moment.** Click From playhead. The playhead marks the current moment on the timeline. With "From playhead", a change takes effect at that moment and not before it. The tool stores the change as a trigger.
6. **Triggers.** Change a value to make a trigger. Every trigger is listed in the "Values" tab with a name and a time. "Go" jumps to it and "Remove" deletes it.
7. **Add a trigger from the name.** Click a name and choose Add trigger at playhead. You can also click the name of a value and choose "Add trigger at playhead". The trigger keeps the value of that moment. A yes or no value is switched to its opposite, because that is usually what you want.
8. **Change a trigger.** The first box of a trigger is its name, and you can type a better one. Point at it to see the values it sets. The second box is its time. Drag it to make the change happen earlier or later.
9. **States.** Type a name, then click Save state. A state is a named set of values, such as "low health". Type a name and press "Save state" to keep the current values. Click the state's name later to use it, or right-click it to delete it.
10. **Use a state.** Click the name of a state to use its values. With "Whole timeline" they apply from the start. With "From playhead" the tool makes a trigger with the name of the state, so the widget switches at that moment.
11. **Delete a state.** Right-click the state and choose Delete state. Right-click a state and choose "Delete state". Triggers you made from it are kept.

## Native RUI: compare with a screenshot

Lay a picture over the stage and find the differences. Needs a widget from a game.

1. **Change the background.** Click Colour. "Background" can be "None", "Colour" or "Image". Pick the one that makes the widget easiest to see.
2. **Compare with a picture.** Choose your picture as the reference, then tick Show reference. Use a screenshot as a reference picture to check your work. "Overlay" lays it over the stage, "Wipe" splits the view, "Blink" switches back and forth and "Difference" shows where they differ. "Match stage size" gives both the same size.
3. **Overlay.** Click Overlay and drag Opacity. "Overlay" lays the screenshot over the stage. "Opacity" sets how strongly you see it. At 0.5 you see both equally, so a line that is out of place shows up twice.
4. **Wipe.** Click Wipe. "Wipe" shows the screenshot on 1 side and the stage on the other. "Split" moves the line between them. Slide it across an edge to see whether the edge jumps.
5. **Blink.** Click Blink. "Blink" switches between the 2 pictures automatically. Your eye catches anything that jumps.
6. **Difference.** Click Difference. "Difference" shows only what is not the same. Black means both are equal. "Gain" makes small differences brighter, so raise it when the picture looks completely black.
7. **Line the pictures up.** "Position" moves the screenshot and "Scale" resizes it, for example when it shows only part of the screen. "Fit to stage" resets both.
8. **Use the same size.** Click Match stage size. "Match stage size" makes the stage the same size as the screenshot. Do this first when you compare, because a different size changes every edge.

## Native RUI: save pictures and videos from Live

Keep a still, a video or single frames of a widget. Needs a widget from a game.

1. **Save a picture.** Click Save still... to keep a picture. "Save still..." saves the current moment as a PNG picture at the size of the stage. With "Background" set to "None", the empty parts are transparent. It asks for a file name first.
2. **Choose a format.** Click PNG sequence. "MP4 video" makes 1 video file that plays almost anywhere. "PNG sequence" makes 1 picture for each frame. Choose it when you want to edit the result or need transparent parts.
3. **Video quality.** Click MP4 video, then look at Quality. "Quality" goes from 1 to 100 and is shown only for a video. A higher number looks better and makes a larger file.
4. **Save only a part.** Tick Part of the timeline. Normally the whole timeline is saved. Tick "Part of the timeline" to choose a start and an end and keep the file short.
5. **Set the start and the end.** Click Set start, then Set end at a later moment. Move the timeline to the first moment and press "Set start". Then move it to the last moment and press "Set end". You can also type the times in the boxes beside the buttons.
6. **Start the capture.** Click Capture... to make a file. "Capture..." asks where to save and then draws every frame. A bar shows the progress. "Cancel capture" stops it early. A slow computer only takes longer, because no frame is left out.

## Atlas: around the window

Atlas is on the "Sheets" tab of ReDesign. More settings on that tab opens the controls described here.

1. **What an atlas is.** A texture is an image the game draws on surfaces, menus or effects. An atlas is 1 large texture that holds many smaller images. The game finds each image by its rectangle: its position and size inside the atlas. RUT builds the texture and the list of rectangles for you.
2. **2 kinds of atlas.** UI images are icons and menu pictures. A flipbook is a set of animation frames played one after another. Particles such as sparks, smoke and flashes use flipbooks. This button shows which kind the current sheet is.
3. **The empty page.** With no images loaded, the middle shows "Put images on 1 sheet". "Add images" lets you pick files. "Add folder" takes every supported image in a folder and its subfolders. You can also drop images or folders anywhere on this page.
4. **The frames list.** Every image you add appears here under "FRAMES". The module calls every image a frame, even an icon. Click a frame to select it.
5. **The Frame tab.** The right side has 3 tabs, 1 for each icon in this strip. "Frame" describes the selected image: its picture, name, folder, tag and place in the order.
6. **The Sheet tab.** Click the second icon in the strip. Its tooltip says Sheet. A sheet is the atlas you are working on. The "Sheet" tab holds its name, texture profile, size and other settings.
7. **The Save tab.** Click the third icon in the strip. Its tooltip says Save. This is the last step. It writes the finished atlas to a folder. Nothing is written until you click Save sheet.
8. **Build a preview.** Click "Build preview". "Build preview" packs your images into 1 sheet in memory. It only reads your images and writes no files, so you can use it as often as you like.
9. **The atlas canvas.** The area labelled "Sheet" shows the packed sheet, with a separate place for each icon. Move the mouse over an icon to read its name, size and position.
10. **The preview pane.** This pane has 2 views. "Flipbook" plays the frames in order. "Inspector" shows 1 image close up, down to single pixels.
11. **The status.** Click the status label. This small label shows the state of the sheet, for example "Not built", "Packing", "Ready", "Changed" or "Failed". Click it to open the "Log" with the full message.
12. **Command panels.** Click the close button of the panel. The log and the lists behind "Images", "Pack" and "View" open here, at the top of the right side, so they never cover your work. Close them with the close button or the Escape key.
13. **The usual order.** Add images, choose the texture profile, build the preview, check it, then save the sheet.

## Atlas: add and remove images

Which files work, how to add them and how to remove them.

1. **Which files work.** Atlas reads PNG, TGA, BMP, JPG, TIF, DDS and VTF files. PNG is the easiest choice, because it keeps transparency and loses no quality. DDS and VTF are texture formats used by games.
2. **1 picture per file.** A file that holds several pictures, such as a TIF with many pages, is refused. Save each picture as its own file first.
3. **The Add images button.** "Add images" opens a file window where you can select many files at once. Your files are only read, never moved or changed.
4. **Drag and drop.** You can also drag files or whole folders from Windows onto any part of this page. The page then shows "Drop images or folders to add frames". Subfolders are included. A file that is already in the sheet is not added twice.
5. **The Images commands.** Click "Images". The "Images" button lists every command for your frames.
6. **What the list contains.** "Add images..." and "Add folder..." load more images. The other commands rename, group, remove and sort. "Clear..." empties the sheet after asking you to confirm. Grey commands need a selected frame first.
7. **Select a frame to remove.** Click `icon_key` in the frames list. Commands work on the selected frame, which has a bright border.
8. **Remove it.** Click "Remove selected". "Remove selected" takes the frame out of the sheet. The Delete key does the same. The image file stays on your disk.
9. **Put it back.** There is no undo here, but you can add the file again. Files that are still in the sheet are skipped, so you can also add the whole folder.

## Your first icon atlas

Turn 6 separate pictures into a checked atlas, ready to save.

1. **Add the icons.** Every atlas starts with images.
2. **Name the sheet.** Type a name such as `my_icons`. "Name", under "SHEET", becomes the name of the files that are saved. It can have up to 64 letters, numbers, underscores and hyphens. A space becomes an underscore.
3. **Choose the texture profile.** "Texture profile" decides which game files are written when you save. "UI images" is right for icons and menu pictures, and a new sheet starts with it.
4. **Leave the size on Automatic.** With "Automatic", the sheet starts at 64 x 64 pixels and doubles until everything fits. This is the right choice for most sheets.
5. **Build.** Click "Build preview". The build reads your images, packs them and shows them on the canvas. No file is written.
6. **Check the result.** Every icon should be here, whole and sharp. The packer never turns, trims or resizes your images.
7. **Check the numbers.** Below the canvas you see the number of frames and the "UV" size of the selected icon. UV gives a position or size as a fraction of the sheet, from 0 to 1. Games use UV instead of pixels.
8. **Check the names.** "Image name" is the name the game uses to find this image, so choose it with care. It starts as the file name without its extension.
9. **Change a name.** Type a new name, for example `menu_arrow`. Only the name inside the atlas changes. Your file keeps its name.
10. **Changed means build again.** Click "Build preview". After a change, the status says "Changed" and the canvas is marked "Settings changed". The canvas still shows the last build, and saving stays locked until you build again.
11. **Ready to save.** The status says "Ready" and this button now says "Save sheet". It asks for a folder and then writes files, so leave it for now. "Save the finished sheet" below shows what it writes.

## Move around the atlas canvas

Select, zoom, pan and switch the helper lines.

1. **Select on the canvas.** Click an icon on the canvas. Click any icon on the canvas. It gets a bright outline and is also selected in the frames list.
2. **Select several.** Hold Ctrl and click a second icon. Hold Ctrl and click to add or remove icons. Hold Shift and click to select every frame between 2 clicks, in list order.
3. **Clear the selection.** Click the label that says how many are selected. While more than 1 frame is selected, this label shows how many. Click it to clear the selection.
4. **Zoom.** Hold Ctrl and turn the mouse wheel over the canvas. Zoom in to see the sheet more closely. Small ruler marks appear around it.
5. **Pan.** Hold the middle mouse button and drag. Panning moves the sheet without changing the zoom.
6. **Fit again.** Click the zoom label. This label shows the zoom level. Click it to centre the sheet and return to 100%.
7. **Checkerboard.** Click the grid button to turn the pattern off. "Checkerboard" draws a dark pattern behind the sheet, so you can see which parts are transparent. It only affects the view and is never saved.
8. **Image bounds.** Click the button to turn the lines off. "Image bounds" draws a thin line around every image. This helps when images have large transparent areas.
9. **Padding and extrude overlay.** Click the button to turn the overlay off. This shows the space reserved around each image. Zoom in if you cannot see the lines.
10. **The same switches in a list.** Click "View". "View" lists these switches by name, plus "Flipbook", "Texture inspector" and "Zoom to fit".
11. **Look closer.** Double-click an icon on the canvas. Double-click an icon to open it in the texture inspector, where you can see single pixels.
12. **More room.** Press Ctrl+Space. Ctrl+Space hides the side panes and gives the canvas the full width.
13. **Bring the panes back.** Press Ctrl+Space again. The same keys show the side panes again.
14. **Resize the panes.** Thin bars separate the frames list, the canvas, the preview and the right side. Drag a bar to give 1 side more room.

## Atlas: name, group and tag many images

Use folders, tags, search and renaming on many images at once.

1. **Automatic folders.** Files with a number at the end, such as `spark_00` and `spark_01`, are put together in a folder marked "auto grouped". Everything else goes to "unsorted".
2. **Open and close a folder.** Click the spark row to close or open it. The number on the right of the row shows how many frames the folder holds.
3. **The coloured dot.** Amber means that some frames in the folder are not in the current preview. Green means that all of them are.
4. **Find by name.** Type part of a name. The search box limits the list to frames whose name contains your text.
5. **Show everything again.** Clear the text in the box. When the box is empty, all frames are shown.
6. **Select 2 icons.** Click `icon_heart`, then hold Ctrl and click `icon_shield`. You can put several frames into a folder at once. Select them first.
7. **Group them.** Click "Group selected". "Group selected" asks for a folder name.
8. **Name the folder.** Type a name, then click "Group". The panel "GROUP INTO FOLDER" asks for a name. Folders only organise your list. They do not change the packed sheet or the names in the game.
9. **Drag into a folder.** Drag an image onto the row of your new folder. You can also drag a frame and drop it on a folder row.
10. **The Folder field.** Click the button beside "Folder". "Folder" does the same from a list. "Auto" returns to automatic grouping and "New folder..." makes a new one.
11. **Tags.** Click the label beside "Tag". A tag is a coloured mark for your own use, for example red for frames that need work. It is not saved.
12. **Pick a colour.** Click the red dot. If several frames are selected, all of them get the colour. The mark appears in the corner of each frame.
13. **Filter by tag.** Click the filter button beside "FRAMES". The filter shows only frames with the colours you tick.
14. **Show 1 colour.** Tick "Red". Tick more colours to combine them. "Untagged" shows frames without a tag.
15. **End the filter.** Click "Show all tags". A hidden frame is still part of the sheet, so the filter never changes what is built.
16. **Select a range of frames.** Click `spark_00`, then hold Shift and click `spark_07`. You can rename many frames at once. Shift selects everything between 2 clicks.
17. **Open Rename.** Press F2, or click "Rename selected". F2 opens the rename box on the right. With 1 frame selected, it renames only that one.
18. **Give a new base name.** Type part of a name. Every frame gets this name followed by a number. "Start at" sets the first number, and the line below shows the result.
19. **Confirm.** Click "Rename". Your files on disk keep their names. The preview needs a new build, because the names are part of the atlas.

## Atlas: put frames in the right order

Drag frames, type a position or sort by name.

1. **Why order matters.** A flipbook plays its frames in list order. If the order is wrong, the animation jumps.
2. **Drag a frame.** Drag a frame onto the row where it belongs. A dragged frame is placed in front of the frame you drop it on. If several frames are selected, they move together.
3. **Drag on the canvas.** The label "Drag frames to reorder" is a reminder that you can also drag on the canvas. The packed picture changes only after the next build.
4. **Type the position.** Type 8 to send this frame to the end. "Order" shows the position of the selected frame. The first position is 1.
5. **Sort by name.** Click the sort button beside the filter button. This button sorts all frames by name. Give the numbers in your file names leading zeros, such as 02 and 10. Without them, 10 comes before 2.
6. **Build again.** Click "Build preview". Build again to apply the new order.

## Atlas: padding, extrude and sRGB

Keep neighbouring images from leaking into each other.

1. **Why images need space.** The graphics card blends neighbouring pixels when it draws a texture larger or smaller. If 2 images touch, the colour of one can leak into the edge of the other. This is called bleeding.
2. **Padding.** Drag left or right on the number, or double-click it and type 8. "Padding" is the space, in pixels, kept free on every side of each image.
3. **Extrude.** Set this number to 8 as well. "Extrude" fills part of that space with copies of the outermost pixels of the image, so blending at the edge finds the same colour. It can never be larger than the padding.
4. **Build with the new values.** Click "Build preview". The next build applies the new padding and extrude.
5. **Read the overlay.** When you zoom in, a grey line marks the edge of the padding and a coloured line shows how far the extrude reaches. Where an icon touches its own border, its edge colour is repeated outside it.
6. **Which values to use.** A new sheet starts with 4 for both. More padding is safer for images that are shown much smaller, but it takes up space on the sheet.
7. **sRGB.** "Uncompressed (sRGB)" marks the texture as colours stored for a screen, which are converted to linear values when the texture is read. Keep it on for pictures and icons. Turn it off, which means linear, for textures that hold data instead of colours, such as masks.

## Atlas: sheet size and efficiency

Use automatic, fixed and custom sizes, and waste less space.

1. **Efficiency.** "Efficiency" is the share of the sheet filled by your images. The rest is empty but still uses memory in the game.
2. **The size button.** Click the size button. This button shows the current size. "Auto" means that the module chose it.
3. **Fixed sizes.** You can set a fixed square size here. If the images do not fit, the build stops and tells you. "Custom and maximum..." opens the full settings.
4. **Sheet size.** Click the button beside "Sheet size". The "Sheet" tab has the same choice. Click the button to see all sizes.
5. **Maximum.** "Maximum" is the largest size "Automatic" may grow to. The upper limit is 16384, the largest texture the graphics system accepts. Lower it if you want the build to stop instead of making a very large sheet.
6. **Use a rectangle.** Tick "Custom width and height". A sheet does not have to be square.
7. **Type width and height.** Enter 2 numbers, for example 256 and 128. "Width, height" takes 2 numbers in pixels. 256 x 128 is half the area of the previous sheet.
8. **Build and compare.** Click "Build preview". Watch "Efficiency" while you build.
9. **Better use of space.** The same icons now fill about 57% of the sheet. A custom size never grows by itself. If you add images later, you may have to enter a larger one.
10. **Back to automatic.** Untick "Custom width and height". Without the tick, the module chooses the size again.

## Atlas: make a particle flipbook

Turn 8 pictures into an animation and set its speed and looping.

1. **What a flipbook is.** Like the corner of a paper flipbook, it shows frames in quick succession so that they look like movement. Particles in the game use this for sparks, fire and smoke.
2. **Open the texture profile.** Click the texture profile button. The texture profile tells the module what kind of atlas to make.
3. **Choose Flipbook.** Click "Flipbook". This choice adds settings for time and looping.
4. **The rules.** All frames of a flipbook must have the same width and height, and 1 flipbook holds at most 256 frames. If your frames differ in size, place them on canvases of equal size in an image editor first.
5. **Build.** Click "Build preview". This packs the frames. You can play them afterwards.
6. **Play.** Click the play button. Click this button or press Shift+Space to play the flipbook.
7. **Speed.** Click "24 fps". The letters fps mean frames per second. A higher number makes the animation look smoother and end sooner.
8. **Exact time.** "Duration" under "SEQUENCE" on the "Sheet" tab sets the length of the whole sequence in seconds. "Duration" on the "Frame" tab shows the time for 1 frame. Changing one changes the other.
9. **Loop.** Click "Loop" to switch it. "Loop" starts again after the last frame. Turn it off for something that happens once, such as an explosion. The preview then stops on the last frame.
10. **No build needed.** Changes to time and looping do not need a new build. They are used the next time you save.
11. **Scrub.** Drag along the strip. Scrubbing means moving through the frames by hand.
12. **Onion skin.** Click "Onion skin". "Onion skin" shows the previous frame faintly behind the current one, so you can judge how far things move.
13. **What the game gets.** For a flipbook, the game texture stores every frame as its own layer. A small animation file holds the order, time and looping. The packed sheet you see here is also saved as a PNG picture for your own use.

## Atlas: check pixels in the Inspector

Zoom to single pixels, check transparency and compare frames.

1. **Open the Inspector.** Click "Inspector". The inspector shows 1 frame close up. You can also open it by double-clicking a frame in the list or on the canvas.
2. **Zoom and move.** Turn the wheel to zoom at the mouse position, without holding Ctrl. Drag to move. With the mouse over the image, press F to fit it or 1 for its real size.
3. **Pixel grid.** From 400% zoom, lines appear between the pixels and the pixel under the mouse is framed. Try zooming in that far.
4. **Channels.** Click "A" to see only the transparency. An image is made of red, green and blue channels, plus alpha, which stores transparency. "RGBA" shows all of them. "R", "G", "B" and "A" show 1 at a time.
5. **Compare.** Click "Side by side". "Side by side" puts the previous frame next to this one. "Onion" lays it on top, half transparent. "Single" turns comparing off.
6. **Details.** "Size" is the size of this image. "Atlas UV" is its rectangle in the sheet, as fractions from 0 to 1. "Pixel" shows the colour values under the mouse, from 0 to 255.
7. **The view menu.** Click the view options button. This button lists "Fit to view", "Alpha", "Invert alpha", "Checkerboard" and "Pixel grid". "Mips" lists the smaller copies of the texture, which games use when it is seen from a distance.
8. **Save 1 image.** The same menu has "Export". "PNG of mip 0" asks for a file name and saves the full size image. The other choices need a DDS file as source. You do not have to save anything now.
9. **Back to the flipbook.** Click "Flipbook". The same 2 buttons bring the player back.

## Atlas: the UI image limit

How many UI images the game can hold, and how to stay below the limit.

1. **A shared limit.** The game keeps a list of every UI image that is loaded. In Season 3 it has room for 8192 entries, shared by all atlases loaded at the same time.
2. **Open UI image limit.** Click "UI image limit". Most small projects never need to change these settings.
3. **Used by other sheets.** Enter 100. Enter how many UI images other atlases already use. The build then stops if yours would not fit.
4. **A higher limit.** "Limit raised by a plugin" allows 32768 UI images. The plugin is part of the mod Asset Limit Expansion. RUT ticks this by itself when a sheet does not fit without it and your game has the plugin. You can still change it. Everyone who uses your mod then needs that plugin too.
5. **Development mode.** The line "Works in development mode only" is a reminder, not a switch. The atlas only works while the game runs in development mode.

## Atlas: work on several sheets

Keep icons and flipbooks separate, switch between them and delete one.

1. **Start with 1 sheet.** The list under "SHEETS" shows all your sheets. Each one is a separate atlas with its own images, settings, preview and name. The first one gets the icons.
2. **Give it a clear name.** A clear name helps you find the sheet again.
3. **Make a new sheet.** Click "New sheet". A new sheet starts empty. The first one is kept.
4. **Fill it.** The second sheet gets the spark frames.
5. **The list of sheets.** Click the button with the sheet name. Click the button with the sheet name to open the list of all sheets.
6. **Go back to the icons.** Your icons are still there. Nothing is lost when you switch.
7. **Delete a sheet.** Click "Delete sheet". It only opens the question. "Delete sheet" removes the current sheet after asking you to confirm. When only 1 sheet is left, the button says "Clear sheet" and empties it.
8. **Confirm or cancel.** Click "Cancel" to keep the sheet. Check the name before you confirm. Your source images on disk are never touched, but the sheet and its settings would be gone.
9. **Sheets are not saved.** Sheets exist only while the program is open. Save every sheet you want to keep.

## Atlas: when a build fails

Make a build fail on purpose 3 times and repair it.

1. **Learn from safe mistakes.** Nothing can be damaged, because a build only reads your images.
2. **2 images with the same name.** Another folder has a second file called `icon_star.png`. Add it to the sheet.
3. **Build it.** Click "Build preview". This build will fail.
4. **Read the log.** Click the status label. The status says "Failed". The log explains why.
5. **The reason.** The message says "2 images have the name" and names the image. The game finds images by name, so 2 images cannot share 1 name.
6. **Dismiss the message.** Click "Clear the message". "Clear the message" removes the message and the "Failed" status. It does not repair anything, so the next build fails again until you fix the cause.
7. **Repair it.** Type another name, for example `icon_star_b`. The second star is selected. It needs its own name.
8. **Build again.** Click "Build preview". Every name is now used only once.
9. **A sheet that is too small.** Click "128 x 128". Next, choose a size that is too small for these icons.
10. **Build the small sheet.** Click "Build preview". The build stops, because a fixed size never grows.
11. **Give it room.** Click "Automatic". The log says "the images do not fit". The automatic size solves this.
12. **Build the automatic sheet.** Click "Build preview". The sheet grows until everything fits.
13. **Frames of different sizes.** The last problem is in a flipbook. A new sheet gets the spark frames plus 1 frame that is larger.
14. **Build the mixed frames.** Click "Build preview". The message will say that the frames "must have the same size".
15. **Take the odd frame out.** Click `spark_big` in the frames list and press the Delete key. Remove the larger frame here. In your own work, you could also resize the picture in an image editor.
16. **Build the repaired flipbook.** Click "Build preview". All frames have the same size again.
17. **Files that change.** The module checks your image files when you build and again when you save. If you edit an image in between, saving stops and asks for a new build, so an outdated picture never ends up in your sheet.

## Save the finished sheet

Choose a folder, understand every file and save the sheet.

1. **Before you save.** The preview is what is saved, so it must be up to date. If you see "The sheet changed. Build the preview, then save", click the "Build preview" button below it.
2. **Pick a folder.** "Folder", under "SAVE", sets where the files go. Type a path, or use the button beside it to choose a parent folder.
3. **Each sheet has its own folder.** When you save the same sheet again, the files in its folder are brought up to date. A folder of anything else is never changed: the sheet then goes into a new folder with a number at the end.
4. **Files for you.** The list under "FILES" shows what will be written. The PNG file is the sheet as a normal picture. The file ending in .atlas.json lists every rectangle in readable text.
5. **Files for the game.** The DDS file is the texture. The file in `ui_image/atlases` tells the game where each image is. A flipbook gets a file ending in .txan instead, with order, time and looping. The file build.json contains the packing instructions.
6. **The evidence file.** The last file, .atlas-source-evidence.json, lists the full path of every source image and its SHA-256, a fingerprint of the file contents. It records which images the atlas was made from. The paths show folder names from your PC, so check the file before you share the folder.
7. **Save.** Check the folder, then click "Save sheet". This button writes the files.
8. **The result.** The card at the top of this tab shows how the last job went. "The sheet is saved" means that the files were written and your source images were checked once more.
9. **Find the last saved sheet.** "LAST SAVED" at the bottom of this tab shows the folder of the last save. Use it to find the files again.
10. **The quick way.** "Save sheet" at the top does the same in 1 step. A new sheet asks where to save and gets a folder with its name. A sheet that has a folder is saved there.
11. **What comes next.** The game loads its content from RPAK files, which are packages of many assets. Open the saved build.json in RePackage to turn your atlas into an RPAK. To see it in the game, you also need the game itself.

## Atlas: menus and shortcuts

Pack, placement, sources and keys.

1. **Pack.** Click "Pack". "Pack" groups the packing commands: "Build preview", the texture profile, "Uncompressed (sRGB)" and "Sheet settings...". For a flipbook it also has "Loop".
2. **Jump to the settings.** Click "Sheet settings...". "Sheet settings..." opens the "Sheet" tab directly.
3. **More options.** Click "More options". "More options" contains details and commands that you need less often. Click it again to close it.
4. **Placement.** "Placement" shows the size of the image and its position in the packed sheet, in pixels from the top left corner. It appears once the image is part of a build.
5. **The 4 small buttons.** These work on the selected frame. The eye opens it in the inspector and the bin removes it. The pencil renames it and the folder puts it into a folder. If several frames are selected, the last 3 work on all of them.
6. **Source.** "Source" shows the full path of the picture on your disk. Use it to find the file you want to edit.
7. **UI image limit.** "UI image limit" shows which limit this sheet is made for: "Limit of the game", or "Raised by a plugin". You change it on the "Sheet" tab.
8. **Shortcuts.** F2 renames and Delete removes the selected frames. Shift+Space plays the flipbook. Ctrl+Space gives the canvas the full width. The bar at the bottom shows the most useful shortcuts.
9. **Other modules.** This button lists all modules, so you can go from Atlas to another one.
10. **Command search.** Press F3 or Ctrl F to open command search. Type part of a command, for example sheet, to find what you need without the mouse.

## ReLocalize: fill in a missing text

Find a text that has no translation, write it and save a new file.

1. **What ReLocalize is for.** Games keep the text you read on screen in language files, 1 file per language. Each text has a name, called a token. ReLocalize shows the languages side by side, finds what is missing and helps you fill it in.
2. **The table.** Each row is a token. It shows the token name, the English text, the text of the other language and a status. OK means that nothing needs to be done.
3. **Show what is missing.** Click Missing. Each button above the table shows 1 kind of row, with a count. Missing shows texts that exist in English but not in the other language.
4. **Pick the token.** Click a row. The right side shows its texts. The top box holds the English text, which is only for reading.
5. **Write the text.** Type your translation in the box under the name of the language.
6. **Nothing is saved yet.** The bar at the bottom counts your unsaved edits. ReLocalize never changes the files you opened. Your edits go to a new file.
7. **The new file.** New file shows the file that will be written. ReLocalize suggests a folder named relocalized beside the original.
8. **Write it.** Click Write file. Write file combines the existing texts and your edits in the new file. The button is grey until you have changed something.
9. **Check the result.** Output lists each file you have written, with its path. If something went wrong, the Log tab explains why.

## ReLocalize: files and languages

Add and remove language files, and choose which languages to compare.

1. **Add works the same way.** Add beside SOURCES offers the same 2 choices. The files that are already open stay open.
2. **A file in the list.** Each row shows the file name, how the file is stored and how many texts it has. Click a row to work on its language.
3. **Remove a file from the list.** Right click a file and choose Remove. The file only leaves this list. It is not deleted from your disk.
4. **Add a mod's file.** Mods often change a few texts of a game. It appears below the game's file.
5. **How complete each language is.** Each bar shows how much of the reference language is translated. Green is complete, and yellow has gaps. The number shows how many texts there are.
6. **Switch language.** Click german. Click german to work on German. Edits you made in another language are kept.
7. **The Language box.** Choose french in Language. Language in the top bar does the same. Pick french to go back.
8. **The Reference box.** Choose german in Reference. Reference is the language that the others are compared with. It starts as English. Try german, and the table and the bars compare with German instead.
9. **Check again.** Click Check. Check reads every file again and looks for problems. Use it after changing a file in another program.
10. **The totals.** The bar at the bottom counts tokens, languages and sources. It says Working while files are being read. A red dot means that the last run had an error.

## ReLocalize: find the rows that need work

Filter by status, search, and learn what each status means.

1. **Read a row.** TOKEN is the name the game uses. The next 2 columns are the reference text and the text you are working on. Drag the line between 2 column titles to make a column wider.
2. **Conflicts.** Click Conflicts. 2 files give the same token different texts. You choose which text to keep.
3. **Extra.** Click Extra. These tokens exist in French but not in English. They are often left over from an older version.
4. **Untranslated.** Click Untranslated. The French text is the same as the English text. It may still need translating, or it may be correct, like Options, which is the same word in both languages.
5. **Unresolved.** Click Unresolved. A script or menu asks for this token, but no file has a text for it. Players would see the raw name.
6. **Missing glyphs.** Click Missing glyphs. The text uses a character that the font cannot draw. A glyph is the shape a font draws for a character.
7. **Edited.** These are rows that you changed and have not written yet. There may be none right now.
8. **Show everything again.** Click All. All shows every row. Clicking a filter button that is already on does the same.
9. **Search.** Type part of what you are looking for. Search covers the token names and both texts. Type a word to find every row that has it.
10. **Clear the search.** The search and the buttons work together. If a row seems to be missing, clear the search and click All.

## ReLocalize: change a text

Edit, remove and keep tokens, and compare languages.

1. **Pick a token.** The right side shows everything about it.
2. **Change the text.** Change the French text. Type in the french box. The table updates as you type, and the row gets the status Edited. To undo the change, type the old text again.
3. **Leave the codes alone.** The game replaces it with the key the player uses. Keep such codes exactly as they are in the English text.
4. **See the other languages.** OTHER LANGUAGES shows the same token in every other language that is open. This helps when the English text is unclear.
5. **Remove a token.** Click Remove from french. Remove from french leaves it out of the new file. The file you opened keeps it.
6. **Keep it after all.** Click Keep in french. The button now says Keep in french. Click it to restore the token.
7. **Find your changes.** Click Edited. Edited shows only the rows you changed. Review them before you write the file.
8. **Edits are not saved yet.** Your edits are not on disk until you click Write file. If you close RUT before that, they are lost.

## ReLocalize: settle a conflict

Choose which text is used when 2 files disagree.

1. **Find it.** Click Conflicts. Conflicts shows only the tokens where files disagree.
2. **Or set a rule: Last wins.** The rule applies to every conflict you did not settle by hand. Last wins uses the file that is lowest in the SOURCES list. This is common for mods, which are added after the game.
3. **First wins.** Click First wins. First wins uses the file that is highest in the list. Changing the rule also clears your own pick for this token.
4. **Or write a new text.** You can also type your own text in the french box. It is used instead of both.

## ReLocalize: check scripts and fonts

Find tokens that have no text, and characters that a font cannot draw.

1. **Give it scripts to read.** Add beside SCAN FOR REFERENCES takes a script, a menu file or a folder of them. ReLocalize looks for token names in quotes that start with #.
2. **What it found.** The row shows the folder and how many references were found. Right click it and choose Remove to stop using it.
3. **A token without a text.** Add it to your files, or correct the name in the script.
4. **Give it a font.** Add beside FONTS takes a .ttf or .otf file, or a font that RUT exported from a game. ReLocalize then checks whether the font has every character.
5. **What the font contains.** The number shows how many characters the font can draw. A real font is checked in the same way.
6. **A character the font lacks.** GLYPHS shows the characters of this token that the font lacks. Hover over one to see its name. Players would see a gap or an empty box there.
7. **When nothing is missing.** This token uses only characters the font has, so GLYPHS says that every character is in the font.

## ReLocalize: issues, Output and Log

Use the list of problems, and find out what went wrong.

1. **The Issues tab.** Click Issues. Issues lists every problem in every language, not only in the language you are working on.
2. **Read a line.** The first word is the kind of problem. Next comes the language, or all when every language has it. The rest names the token, file and line.
3. **Jump to it.** Click Show on the conflict line. Show takes you to the problem. It switches the language, filters the table and selects the token.
4. **A duplicate.** Click Show on the duplicate line. The later line is used. Duplicates have no button above the table, so look for them here.
5. **The Output tab.** Click Output. Output lists the files you wrote since RUT started. It also says whether a file is game ready, which means that the game can use it as it is.
6. **The Log tab.** Click Log. Log shows everything ReLocalize did, with warnings and errors. Look here first when a file does not load or a new file is not written.

## ReLocalize: write a new file

Choose the name, then use Merge or Write file.

1. **Name the new file.** You can type another name here. ReLocalize never overwrites a file: a name that is in use gets a number.
2. **Or choose it in a file window.** This button opens a window where you pick a folder and type a name.
3. **Merge.** You decide when to use it. Merge combines all French files into 1 new file. It uses your conflict picks, but not the texts you typed. Use it to combine a game file and a mod.
4. **Make an edit first.** Change the French text. Write file needs an edit or a conflict pick. Make a small change to this text.
5. **Write file.** Click Write file. Write file does the same as Merge and includes your edits.
6. **Look at the result.** The new file keeps the layout of the original, so the game reads it in the same way. The path is shown here.
7. **Writing a second time.** Your edits stay in the table after writing, so you can continue. When you write again, the next file gets a number behind its name, and the first file stays.
8. **Each language has its own file.** Only the language in the Language box is written. To write another one, switch the language and write again.

## ReLocalize: texts from Apex packages

Work with LOCL exports, where tokens have codes instead of names.

1. **What LOCL is.** Apex keeps its texts inside .rpak packages, in a type of asset called LOCL. ReLocalize can load such a package, or a LOCL file that RUT exported.
2. **Restore the names.** If you also load a language .txt file that has the names, ReLocalize matches them with the codes and shows the names.
3. **The rest is the same.** Click 3333cccc4444dddd. Compare, search and edit as with any other file.
4. **What you can do with the result.** RUT can write the result as LOCL text, but it cannot yet pack that text back into a package. Output says not packable for such a file. Files made from .txt sources do not have this limit.
