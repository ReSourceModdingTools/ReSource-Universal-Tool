// ReBuild tutorials, part 1: the editor itself (ids rebuild.editor.*). Part 2, tut_rebuild_create.cpp, covers creating
// content and building. Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/rebuild.
// Requests, states and events used here are served by modules/ReBuild/map_editor_tutorial.inl.
#include "foundation/ui_tutorial.hpp"

#define ROOM "rebuild/tutorial_room.map"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

// Every ReBuild tutorial works on the shared example folder and never touches a map with unsaved work.
void room_tutorial(Tutorial &t)
{
    t.examples("rebuild");
    t.unsaved("rebuild.unsaved");
}
// A step that needs the tutorial room to be the open map.
Step room_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("rebuild.has_map", "This step uses the tutorial room.");
}
// First step of most tutorials: a fresh copy of the room, so every step finds the objects it talks about.
void load_room(Tutorial &t)
{
    t.step("Open the tutorial room",
           "The room is a small practice map made for these tutorials. Loading it here gives you a fresh copy, so you "
           "can move or delete anything in it.")
        .target("rebuild.editor.menu.file")
        .action("Click Do it for me, or click File, then Open map..., and pick the file below.")
        .missing("File is the first menu in the menu bar at the top of ReBuild.")
        .path(ROOM)
        .on_state("rebuild.editor.example_loaded")
        .request("rebuild.load_example", ROOM);
}

RSR_TUTORIAL_LESSON("rebuild.has_map", "Open the tutorial room")
{
    t.step("Open the tutorial room",
           "The next step works on a small practice map. Loading it closes the map that is open now, so save that map "
           "first if it has unsaved changes.")
        .target("rebuild.editor.menu.file")
        .action("Click Do it for me, or click File, then Open map..., and pick the file below.")
        .missing("File is the first menu in the menu bar at the top of ReBuild.")
        .path(ROOM)
        .on_state("rebuild.has_map")
        .request("rebuild.load_example", ROOM);
}

// =========================================================================================================== first look
RSR_TUTORIAL("rebuild.editor.start", "rebuild", "First look at ReBuild", "What a map is, how to open one and what each part "
                                                                         "of the window does.")
{
    room_tutorial(t);

    t.step("What ReBuild is",
           "ReBuild is a map editor. A map is a place in the game: its floors and walls, the objects in it, the lights "
           "and the points where players appear. You put the map together here, and ReBuild turns it into a file the "
           "game can load.")
        .sharp();

    t.step("Words you will see",
           "A brush is a simple solid shape, such as a wall or a floor. A prop is a finished 3D model, such as a crate "
           "or a tree. An entity is an object with a job, such as a light, a door or a player start. Together they are "
           "called objects.")
        .sharp();

    t.step("The File menu",
           "Making, opening and saving maps all start in this menu.")
        .target("rebuild.editor.menu.file")
        .action("Click File.")
        .missing("File is the first menu in the menu bar at the top of ReBuild.")
        .on_click()
        .press("rebuild.editor.menu.file");

    t.step("3 ways to start",
           "New map gives you the empty map: a floor, a player spawn and a skybox. Open map... opens a map file from your "
           "disk. Open retail Apex map... reads a map that came with the game, so it needs the game's files on this PC. "
           "To open the reference map, a sample that holds 1 of everything, use Start on in the bar above the view.")
        .target("rebuild.editor.menu.file.list")
        .focus("rebuild.editor.menu.file")
        .missing("Click File in the menu bar to see the list again.");

    t.step("If you have unsaved changes",
           "New map and Open map... replace the map you have open. If it has unsaved changes, a window named Unsaved "
           "map appears first. It offers Save and continue, Discard, which throws the changes away, and Cancel.");

    load_room(t);

    room_step(t, "The 3D view",
              "The viewport is your window into the map. It shows the tutorial room with a crate, 2 steps, a pillar, a "
              "light and a player start. This is where you select, move and build things.")
        .target("rebuild.editor.viewport")
        .missing("The viewport is the large area in the middle of ReBuild.");

    room_step(t, "The Outliner",
              "The Outliner lists everything in the map. Use it to find an object that is hidden behind another one, "
              "or one that you only know by name.")
        .open("rebuild.editor.show_panel", "Outliner")
        .target("rebuild.editor.panel.outliner")
        .missing("Open the Outliner with View, then Layout, then Panels.");

    room_step(t, "The Properties panel",
              "Properties shows the settings of the selected object, such as its position, size and material. The "
              "icons at its edge switch between pages of settings.")
        .open("rebuild.editor.show_panel", "Properties")
        .target("rebuild.editor.panel.properties")
        .missing("Open Properties with View, then Layout, then Panels.");

    room_step(t, "The Place panel",
              "Place is the catalogue of things you can add to a map. The tutorials from Your first brush onwards show "
              "how to use it.")
        .open("rebuild.editor.show_panel", "Place")
        .target("rebuild.editor.panel.place")
        .missing("Open Place with View, then Layout, then Panels.");

    room_step(t, "The Content panel",
              "Content is where you browse assets. An asset is a finished piece of game content, such as a model or a "
              "material. A material defines how a surface looks: its image, its shine and its bumps.")
        .open("rebuild.editor.show_panel", "Content")
        .target("rebuild.editor.panel.content")
        .missing("Open Content with View, then Layout, then Panels.");

    room_step(t, "The bar above the view",
              "This bar holds New map, Open map, Save map, Undo and Redo, Start on, a search button and the layout "
              "buttons. Start on picks the map ReBuild opens when it starts. Rest the mouse on an icon to read its "
              "name.")
        .target("rebuild.editor.bar")
        .missing("The bar is directly under the menu bar of ReBuild.");

    room_step(t, "The status text",
              "Here ReBuild tells you what it just did, or why something did not work. When a click seems to do "
              "nothing, read this line first. Rest the mouse on it to see the full text.")
        .target("rebuild.editor.status")
        .missing("The status text is at the right end of the menu bar.");

    room_step(t, "What to learn next",
              "You now know the parts of the window. The next tutorial, Moving around the 3D view, teaches you to fly "
              "through the map. You cannot spoil the practice map, because every tutorial starts with a fresh copy.")
        .sharp();
}

// ================================================================================================================ view
RSR_TUTORIAL("rebuild.editor.view", "rebuild", "Moving around the 3D view", "Fly, focus on an object and choose how the map is "
                                                                            "drawn.")
{
    room_tutorial(t);
    load_room(t);

    room_step(t, "Fly like in a game",
              "Hold the right mouse button in the view and move the mouse to look around. While you hold it, W and S "
              "move forward and back, A and D move left and right, Q moves up and E moves down.")
        .open("rebuild.editor.camera", "start")
        .target("rebuild.editor.viewport")
        .action("Hold the right mouse button and press W, A, S or D.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.flew")
        .request("rebuild.editor.camera", "step");

    room_step(t, "Fly faster or slower",
              "Turn the mouse wheel while you hold the right mouse button to change the flying speed. Hold Shift for a "
              "boost. To set an exact speed, use the 3D view and lighting page of Properties.")
        .open("rebuild.editor.show_tab", "View")
        .target("rebuild.editor.camera.speed")
        .focus("rebuild.editor.viewport")
        .action("Change Fly speed.")
        .missing("Fly speed is in the Camera part of the 3D view and lighting page of Properties.")
        .on_edit()
        .set_float("rebuild.editor.camera.speed", 480.f);

    room_step(t, "Jump to an object",
              "Focus moves the camera until the selected object fills the view. It is the fastest way back when you "
              "are lost. The crate is already selected for you.")
        .open("rebuild.editor.select", "Crate")
        .target("rebuild.editor.viewport")
        .action("Put the mouse over the view and press F.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.framed")
        .request("rebuild.editor.camera", "frame");

    room_step(t, "See the whole map",
              "Frame whole map moves the camera back until everything fits in the view. The default key is Home, and "
              "the same command is in the View menu.")
        .target("rebuild.editor.viewport")
        .action("Put the mouse over the view and press Home.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.framed_all")
        .request("rebuild.editor.camera", "all");

    room_step(t, "The axis widget",
              "The small widget in the upper right of the view shows directions. X and Y run along the ground and Z "
              "points up. Click an axis to look straight along it, or drag the widget to orbit the map.")
        .open("rebuild.editor.camera", "start")
        .target("rebuild.editor.viewport")
        .missing("The viewport is the large area in the middle of ReBuild.");

    room_step(t, "The bar inside the view",
              "The buttons on this bar change how the view looks and how the tools behave. They never change the "
              "contents of your map. Rest the mouse on a button to read its name.")
        .target("rebuild.editor.header")
        .missing("The bar is at the top edge of the viewport.");

    room_step(t, "Wireframe",
              "Shading is the way surfaces are drawn. Wireframe draws only their edges, so you can see through walls "
              "and check where shapes meet.")
        .open("rebuild.editor.shading", "textured")
        .target("rebuild.editor.header.shading.wireframe")
        .focus("rebuild.editor.viewport")
        .action("Click the Wireframe shading button.")
        .missing("The 4 shading buttons are on the bar at the top of the viewport.")
        .on_click()
        .press("rebuild.editor.header.shading.wireframe");

    room_step(t, "Solid shading",
              "Solid shows plain surfaces with light and shadow but no images. Use it to judge shapes and lighting.")
        .target("rebuild.editor.header.shading.solid")
        .focus("rebuild.editor.viewport")
        .action("Click the Solid shading button.")
        .missing("The 4 shading buttons are on the bar at the top of the viewport.")
        .on_click()
        .press("rebuild.editor.header.shading.solid");

    room_step(t, "Textured shading",
              "Textured shows every surface with the image from its material and is the normal way to work. The 4th "
              "button uses the game's own shaders, the programs on the graphics card that calculate how surfaces look.")
        .target("rebuild.editor.header.shading.textured")
        .focus("rebuild.editor.viewport")
        .action("Click the Textured shading button.")
        .missing("The 4 shading buttons are on the bar at the top of the viewport.")
        .on_click()
        .press("rebuild.editor.header.shading.textured");

    room_step(t, "The ground grid",
              "The grid is a pattern of evenly spaced lines that helps you judge sizes and line things up. This button "
              "shows or hides it. Background grid in the View menu does the same.")
        .target("rebuild.editor.header.ground_grid")
        .focus("rebuild.editor.viewport")
        .action("Click the ground grid button.")
        .missing("The ground grid button is on the bar at the top of the viewport.")
        .open("rebuild.editor.begin")
        .on_click()
        .press("rebuild.editor.header.ground_grid");

    room_step(t, "Hide the overlays",
              "Overlays are the helper drawings on top of the map: the grid, guides, labels, handles and notes. This "
              "button hides them all, so you see the map as a player will. Your objects stay visible.")
        .open("rebuild.editor.edit", "overlays_on")
        .target("rebuild.editor.header.overlays")
        .focus("rebuild.editor.viewport")
        .action("Click Overlays.")
        .missing("Overlays is on the bar at the top of the viewport.")
        .on_state("rebuild.editor.overlays_hidden")
        .press("rebuild.editor.header.overlays");

    room_step(t, "Show the overlays again",
              "The same button shows them again. The default shortcut is Shift+Alt+Z. If the handles or the grid ever "
              "go missing, check this button first.")
        .target("rebuild.editor.viewport")
        .focus("rebuild.editor.header.overlays")
        .action("Put the mouse over the view and press Shift+Alt+Z.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.overlays_shown")
        .request("rebuild.editor.edit", "overlays_on");

    room_step(t, "Straight views from above and the side",
              "Orthographic views show the map flat, like a floor plan, with no perspective. They are useful for "
              "lining up walls exactly. This panel shows one next to the 3D view.")
        .open("rebuild.editor.show_panel", "Orthographic")
        .target("rebuild.editor.panel.orthographic")
        .missing("Open Orthographic with View, then Layout, then Panels.");

    room_step(t, "More view settings",
              "This page of Properties holds the remaining view and light settings, such as Rotate snap step and New "
              "brush size. Open it at any time with 3D View Settings in the View menu. Next, learn Selecting objects.")
        .open("rebuild.editor.show_tab", "View")
        .target("rebuild.editor.panel.properties")
        .missing("Open Properties with View, then Layout, then Panels.");
}

// ============================================================================================================== select
RSR_TUTORIAL("rebuild.editor.select", "rebuild", "Selecting objects", "Pick 1 object, several objects or a whole group.")
{
    room_tutorial(t);
    load_room(t);

    room_step(t, "Why you select",
              "Tools work on the selection, which is the set of objects you picked. Selected objects are highlighted "
              "in the view and in the Outliner.")
        .open("rebuild.editor.camera", "start")
        .target("rebuild.editor.viewport")
        .missing("The viewport is the large area in the middle of ReBuild.");

    room_step(t, "The Select tool",
              "Select picks objects and shows no handles, so you cannot move something by accident. The default key is W.")
        .open("rebuild.editor.tool", "Move")
        .target("rebuild.editor.tool.tool.select")
        .focus("rebuild.editor.rail")
        .action("Click Select.")
        .missing("Select is the first tool on the tool strip at the edge of the view.")
        .on_state("rebuild.editor.tool_select")
        .press("rebuild.editor.tool.tool.select");

    room_step(t, "Pick 1 object",
              "Clicking an object selects it and deselects everything else.")
        .open("rebuild.editor.select", "")
        .target("rebuild.editor.viewport")
        .action("Click the crate in the middle of the room.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.selected")
        .request("rebuild.editor.select", "Crate");

    room_step(t, "Pick more objects",
              "Hold Ctrl while you click to add an object to the selection. Clicking a selected object this way removes "
              "it. Hold Shift instead to select the objects in between too. The crate is already selected for you.")
        .open("rebuild.editor.select", "Crate")
        .target("rebuild.editor.viewport")
        .action("Hold Ctrl and click the pillar.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.selected_many")
        .request("rebuild.editor.select", "Crate,Pillar");

    room_step(t, "Pick what is behind",
              "Click the same spot again to select the object behind the one you picked. This helps when objects overlap.")
        .target("rebuild.editor.viewport")
        .missing("The viewport is the large area in the middle of ReBuild.");

    room_step(t, "Draw a box around objects",
              "Drag from empty space to draw a rectangle. Everything it touches is selected. The camera is now outside "
              "the room, so there is empty space around it.")
        .open("rebuild.editor.camera", "outside")
        .target("rebuild.editor.viewport")
        .action("Drag a box from empty space across the map.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.selected_many")
        .request("rebuild.editor.select", "Crate,Pillar,Steps");

    room_step(t, "Clear the selection",
              "Escape clears the selection. If a tool is active, the first press leaves the tool and the next one "
              "clears the selection.")
        .open("rebuild.editor.select", "Crate")
        .target("rebuild.editor.viewport")
        .action("Put the mouse over the view and press Escape.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.nothing_selected")
        .request("rebuild.editor.select", "");

    room_step(t, "Groups",
              "The steps are 2 brushes in a brush group. A group acts as 1 object, so clicking any part selects all of "
              "it. Hold Alt while you click to pick a single brush inside the group.")
        .open("rebuild.editor.select", "Steps")
        .target("rebuild.editor.viewport")
        .missing("The viewport is the large area in the middle of ReBuild.");

    room_step(t, "Make 1 group out of several",
              "The crate and the pillar are already selected for you. Grouping keeps them together when you move them. "
              "The same command is Group brushes in the Edit menu.")
        .open("rebuild.editor.select", "Crate,Pillar")
        .target("rebuild.editor.viewport")
        .action("Put the mouse over the view and press Ctrl+G.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.grouped")
        .request("rebuild.editor.edit", "group");

    room_step(t, "Take the group apart",
              "Ungrouping leaves every brush where it is and only removes the link between them.")
        .target("rebuild.editor.viewport")
        .action("Put the mouse over the view and press Ctrl+U.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.ungrouped")
        .request("rebuild.editor.edit", "ungroup");

    room_step(t, "Hide the selection",
              "Hiding removes an object from the view so you can work behind it. The object stays in the map and in "
              "the file.")
        .open("rebuild.editor.select", "Steps")
        .target("rebuild.editor.viewport")
        .action("Put the mouse over the view and press H.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.has_hidden")
        .request("rebuild.editor.edit", "hide");

    room_step(t, "Bring hidden objects back",
              "Alt+H shows everything you hid. The next tutorial, The Outliner, shows how to find objects by name.")
        .target("rebuild.editor.viewport")
        .action("Put the mouse over the view and press Alt+H.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.revealed")
        .request("rebuild.editor.edit", "reveal");
}

// ============================================================================================================ outliner
RSR_TUTORIAL("rebuild.editor.outliner", "rebuild", "The Outliner", "Find, filter and select objects from a list.")
{
    room_tutorial(t);
    load_room(t);

    room_step(t, "A list of the whole map",
              "Objects are listed by class. The class of an entity is its type and decides what it does. For example, "
              "light is a light source and info_player_start is a place where a player appears.")
        .open("rebuild.editor.show_panel", "Outliner")
        .target("rebuild.editor.panel.outliner")
        .missing("Open the Outliner with View, then Layout, then Panels.");

    room_step(t, "Open a class",
              "Each heading shows a class name and the number of objects in it. Click a heading to open or close it. "
              "func_group is the class of brush groups.")
        .open("rebuild.editor.show_panel", "Outliner")
        .target("rebuild.editor.outliner.class.func_group")
        .focus("rebuild.editor.panel.outliner")
        .action("Click func_group.")
        .missing("The class headings are the bold rows in the Outliner. Clear its filter if the list is short.")
        .on_click()
        .press("rebuild.editor.outliner.class.func_group");

    room_step(t, "Select from the list",
              "Click a row to select that object in the map. Hold Ctrl to add it to the selection.")
        .open("rebuild.editor.show_object", "Crate")
        .target("rebuild.editor.outliner.row.Crate")
        .focus("rebuild.editor.viewport")
        .action("Click Crate.")
        .missing("Crate is a row under func_group in the Outliner.")
        .on_click()
        .request("rebuild.editor.select", "Crate");

    room_step(t, "Find by name",
              "Type part of a name, a class or a target name to shorten the list. A target name is a label you give an "
              "entity so that other entities can refer to it. The light in this room is named tutorial_light.")
        .open("rebuild.editor.show_panel", "Outliner")
        .target("kit.search.##scene-filter")
        .focus("rebuild.editor.panel.outliner")
        .action("Type light in the filter field.")
        .missing("The filter field is near the top of the Outliner.")
        .on_edit()
        .type("kit.search.##scene-filter", "light");

    room_step(t, "Clear the filter",
              "While there is text in the field, only matching objects are listed. If an object seems to be missing, "
              "clear the field.")
        .target("kit.search.##scene-filter")
        .focus("rebuild.editor.panel.outliner")
        .action("Delete the text in the filter field.")
        .missing("The filter field is near the top of the Outliner.")
        .on_state("rebuild.editor.filter_empty")
        .request("rebuild.editor.filter", "");

    room_step(t, "Show only 1 type",
              "These buttons limit the list to brushes, props or gameplay entities.")
        .open("rebuild.editor.show_panel", "Outliner")
        .target("rebuild.editor.outliner.type.Brushes")
        .focus("rebuild.editor.panel.outliner")
        .action("Click Brushes.")
        .missing("The type buttons are under the filter field of the Outliner.")
        .on_click()
        .press("rebuild.editor.outliner.type.Brushes");

    room_step(t, "Show everything again",
              "All removes the limit and lists every object.")
        .target("rebuild.editor.outliner.type.All")
        .focus("rebuild.editor.panel.outliner")
        .action("Click All.")
        .missing("The type buttons are under the filter field of the Outliner.")
        .on_click()
        .press("rebuild.editor.outliner.type.All");

    room_step(t, "Layers",
              "The switches in Layers hide whole kinds of objects in the 3D view: Static props, Point entities and "
              "Decals. A decal is an image laid on a surface, such as a poster. Hidden objects stay in the map.")
        .open("rebuild.editor.outliner_page", "Outliner")
        .target("rebuild.editor.outliner.page.layers")
        .focus("rebuild.editor.panel.outliner")
        .action("Click Layers.")
        .missing("Layers is at the top of the Outliner. Some layouts show both pages together, without this button.")
        .on_state("rebuild.editor.layers_page")
        .press("rebuild.editor.outliner.page.layers");

    room_step(t, "Hide the markers",
              "Point entities have no shape of their own, so ReBuild draws a marker for each. This switch hides the "
              "markers. Click it again to show them.")
        .open("rebuild.editor.outliner_page", "Layers")
        .target("rebuild.editor.outliner.show.entities")
        .focus("rebuild.editor.viewport")
        .action("Click Point entities.")
        .missing("Point entities is on the Layers page of the Outliner.")
        .on_click()
        .press("rebuild.editor.outliner.show.entities");

    room_step(t, "List options",
              "This button holds Expand and Collapse for the whole list, and Auto focus. With Auto focus on, the "
              "camera moves to each object you click in the list. Next, learn Move, rotate and scale.")
        .open("rebuild.editor.show_panel", "Outliner")
        .target("rebuild.editor.outliner.options")
        .focus("rebuild.editor.panel.outliner")
        .action("Click the Filter options button.")
        .missing("The Filter options button is at the top right of the Outliner.")
        .on_click()
        .press("rebuild.editor.outliner.options");
}

// =========================================================================================================== transform
RSR_TUTORIAL("rebuild.editor.transform", "rebuild", "Move, rotate and scale", "Change where an object is, which way it faces and "
                                                                              "how large it is.")
{
    room_tutorial(t);
    load_room(t);

    room_step(t, "The Move tool",
              "Move shows 3 coloured arrows on the selection, 1 for each axis. The default key is Q.")
        .open("rebuild.editor.prepare", "Select:Crate")
        .target("rebuild.editor.tool.tool.move")
        .focus("rebuild.editor.viewport")
        .action("Click Move.")
        .missing("Move is on the tool strip at the edge of the view.")
        .on_state("rebuild.editor.tool_move")
        .press("rebuild.editor.tool.tool.move");

    room_step(t, "Move the crate",
              "Drag an arrow to move the crate along that axis only. You can also drag the crate itself.")
        .open("rebuild.editor.prepare", "Move:Crate")
        .target("rebuild.editor.viewport")
        .action("Drag 1 of the arrows on the crate.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.moved")
        .request("rebuild.editor.move", "64 0 0");

    room_step(t, "The last action bar",
              "After a move, a small bar in the lower left of the view names the action and lists its numbers. Change "
              "a number there to correct the move without starting over.")
        .target("rebuild.editor.viewport")
        .missing("The viewport is the large area in the middle of ReBuild.");

    room_step(t, "Undo",
              "Undo takes back your last change. Use it freely, because it makes experimenting safe.")
        .target("rebuild.editor.bar.undo")
        .action("Click Undo, or press Ctrl+Z with the mouse over the view.")
        .missing("Undo is on the bar directly under the menu bar.")
        .on_state("rebuild.editor.undone")
        .request("rebuild.editor.edit", "undo");

    room_step(t, "Grid snapping",
              "With snapping on, objects move from grid line to grid line, so walls meet without gaps. Grid sets the "
              "size of 1 step in units. A unit is the game's measure of length, close to 1 inch.")
        .target("rebuild.editor.header.grid")
        .focus("rebuild.editor.viewport")
        .action("Drag the Grid number, or set it to 32.")
        .missing("Grid is on the bar at the top of the viewport.")
        .on_edit()
        .set_float("rebuild.editor.header.grid", 32.f);

    room_step(t, "Turn snapping off and on",
              "This button switches grid snapping on or off. Leave it on for walls and floors. To skip snapping just "
              "once, hold Alt while you drag.")
        .target("rebuild.editor.header.snap")
        .action("Click the grid snapping button.")
        .missing("The grid snapping button is beside Grid on the bar at the top of the viewport.")
        .open("rebuild.editor.begin")
        .on_click()
        .press("rebuild.editor.header.snap");

    room_step(t, "Snap to objects",
              "With this on, a moved object also snaps to the edges of nearby objects, so you do not have to line them "
              "up by eye.")
        .open("rebuild.editor.prepare", "Move:Crate")
        .target("rebuild.editor.header.snap_objects")
        .action("Click Snap to objects.")
        .missing("Snap to objects is on the 2nd row of the bar at the top of the viewport.")
        .on_click()
        .press("rebuild.editor.header.snap_objects");

    room_step(t, "Collide",
              "Collide stops a moved object at surfaces it would otherwise pass through. It only helps with placement "
              "in the editor and does not change how the object behaves in the game.")
        .open("rebuild.editor.prepare", "Move:Crate")
        .target("rebuild.editor.header.collide")
        .action("Click Collide.")
        .missing("Collide is on the 2nd row of the bar at the top of the viewport.")
        .on_click()
        .press("rebuild.editor.header.collide");

    room_step(t, "Rotate",
              "Rotate shows rings around the selection. Drag a ring to turn the object around that axis. Hold Ctrl to "
              "turn in steps. Rotate snap step on the 3D view and lighting page sets their size. For an exact angle, "
              "click a ring, type the degrees and press Enter.")
        .open("rebuild.editor.prepare", "Rotate:Crate")
        .target("rebuild.editor.viewport")
        .focus("rebuild.editor.tool.tool.rotate")
        .action("Drag 1 of the rings on the crate.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.rotated")
        .request("rebuild.editor.rotate", "0 0 45");

    room_step(t, "Scale",
              "Scale makes the selection larger or smaller. Drag an arrow to stretch it along 1 axis, or the handle in "
              "the centre to scale all of them. Hold Ctrl for steps of 0.1 and Shift to keep the proportions.")
        .open("rebuild.editor.prepare", "Scale:Crate")
        .target("rebuild.editor.viewport")
        .focus("rebuild.editor.tool.tool.scale")
        .action("Drag a scale handle on the crate.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.scaled")
        .request("rebuild.editor.scale", "1.5");

    room_step(t, "Move with the keyboard",
              "Press G and the selection follows the mouse. Press X, Y or Z to keep it on 1 axis. Click to accept, or "
              "press Escape to cancel. R does the same for rotating.")
        .open("rebuild.editor.prepare", "Move:Crate")
        .target("rebuild.editor.viewport")
        .action("Put the mouse over the view, press G, move the mouse, then click.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.moved")
        .request("rebuild.editor.move", "0 64 0");

    room_step(t, "Return to the grid",
              "Snap selection in the Edit menu puts the selected objects back on the grid lines. Use it after moving "
              "something with snapping off.")
        .open("rebuild.editor.select", "Crate")
        .target("rebuild.editor.menu.edit")
        .missing("Edit is the 2nd menu in the menu bar.");

    room_step(t, "Exact numbers",
              "When an object must sit at an exact position, type the numbers. The next tutorials, Undo, copy and "
              "delete and The Properties panel, show where.")
        .sharp();
}

// ================================================================================================================ edit
RSR_TUTORIAL("rebuild.editor.edit", "rebuild", "Undo, copy and delete", "The everyday commands of the Edit menu.")
{
    room_tutorial(t);
    load_room(t);

    room_step(t, "Copy",
              "Copy remembers the selected objects and changes nothing in the map. The copy is kept even when you open "
              "another map. The crate is already selected for you.")
        .open("rebuild.editor.select", "Crate")
        .target("rebuild.editor.viewport")
        .focus("rebuild.editor.menu.edit")
        .action("Press Ctrl+C, or click Copy in the Edit menu.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.copied")
        .request("rebuild.editor.edit", "copy");

    room_step(t, "Paste",
              "Paste adds the copied objects to the map. The new crate appears 1 grid step beside the old one and is "
              "selected, ready to move.")
        .target("rebuild.editor.viewport")
        .focus("rebuild.editor.menu.edit")
        .action("Press Ctrl+V, or click Paste in the Edit menu.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.pasted")
        .request("rebuild.editor.edit", "paste");

    room_step(t, "Undo and redo",
              "Undo steps back through your changes, 1 at a time. Redo restores what you just undid. A new change made "
              "after an undo replaces the undone ones.")
        .target("rebuild.editor.bar.undo")
        .focus("rebuild.editor.bar.redo")
        .action("Click Undo.")
        .missing("Undo is on the bar directly under the menu bar.")
        .on_state("rebuild.editor.undone")
        .request("rebuild.editor.edit", "undo");

    room_step(t, "Redo",
              "Redo brings the pasted crate back. The default shortcut is Ctrl+Y, with the mouse over the view.")
        .target("rebuild.editor.bar.redo")
        .focus("rebuild.editor.viewport")
        .action("Click Redo.")
        .missing("Redo is on the bar directly under the menu bar.")
        .on_state("rebuild.editor.redone")
        .request("rebuild.editor.edit", "redo");

    room_step(t, "Duplicate",
              "Duplicate copies and pastes in 1 step. What you copied earlier is kept and can still be pasted.")
        .open("rebuild.editor.select", "Steps")
        .target("rebuild.editor.viewport")
        .focus("rebuild.editor.menu.edit")
        .action("Press Ctrl+D, or click Duplicate in the Edit menu.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.duplicated")
        .request("rebuild.editor.edit", "duplicate");

    room_step(t, "Cut",
              "Cut removes the selection and remembers it, so you can paste it back. The first paste puts it exactly "
              "where it was.")
        .open("rebuild.editor.select", "Pillar")
        .target("rebuild.editor.viewport")
        .focus("rebuild.editor.menu.edit")
        .action("Press Ctrl+X, or click Cut in the Edit menu.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.cut")
        .request("rebuild.editor.edit", "cut");

    room_step(t, "Delete",
              "Delete removes the selection without remembering it, but Undo still brings it back. Here it only "
              "affects the practice map.")
        .open("rebuild.editor.select", "Crate")
        .target("rebuild.editor.viewport")
        .focus("rebuild.editor.menu.edit")
        .action("Put the mouse over the view and press Delete.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.deleted")
        .request("rebuild.editor.edit", "delete");

    room_step(t, "Take it back",
              "Undo works for all of these commands. The next tutorial, The Properties panel, shows how to change the "
              "settings of an object.")
        .target("rebuild.editor.bar.undo")
        .action("Click Undo to bring the crate back.")
        .missing("Undo is on the bar directly under the menu bar.")
        .on_state("rebuild.editor.undone")
        .request("rebuild.editor.edit", "undo");
}

// ========================================================================================================== properties
RSR_TUTORIAL("rebuild.editor.properties", "rebuild", "The Properties panel", "Read and change the settings of an object.")
{
    room_tutorial(t);
    load_room(t);

    room_step(t, "Settings follow the selection",
              "Properties always shows the selected object. The light is already selected for you. With nothing "
              "selected, the Object page shows the map's own scripts instead.")
        .open("rebuild.editor.show_object_page", "tutorial_light")
        .target("rebuild.editor.panel.properties")
        .focus("rebuild.editor.viewport")
        .missing("Open Properties with View, then Layout, then Panels.");

    room_step(t, "The Object page",
              "Class at the top says what type of entity this is. Below it are the properties that class understands, "
              "such as Position and Rotation. Each property is a row with a name and a value.")
        .open("rebuild.editor.show_object_page", "tutorial_light")
        .target("rebuild.editor.panel.properties")
        .missing("Open Properties with View, then Layout, then Panels.");

    room_step(t, "Change a value",
              "Position holds 3 numbers, for X, Y and Z. Z is the height. Type a new number and press Enter to move "
              "the light there.")
        .open("rebuild.editor.show_object_page", "tutorial_light")
        .target("rebuild.editor.panel.properties")
        .focus("rebuild.editor.viewport")
        .action("Change 1 number in Position and press Enter.")
        .missing("Position is on the Object page of Properties.")
        .on_state("rebuild.editor.edited")
        .request("rebuild.editor.move", "0 0 -64");

    room_step(t, "Size of a brush",
              "For brushes, the top of the page shows Width, Depth and Height. Width runs along X, Depth along Y and "
              "Height along Z. Type a number to resize the crate exactly.")
        .open("rebuild.editor.show_object_page", "Crate")
        .target("rebuild.editor.panel.properties")
        .focus("rebuild.editor.viewport")
        .action("Change Height and press Enter.")
        .missing("Height is at the top of the Object page of Properties.")
        .on_state("rebuild.editor.edited")
        .request("rebuild.editor.scale", "1.25");

    room_step(t, "The Material page",
              "This page chooses a material and applies it to surfaces. The tutorial Faces and materials shows it step "
              "by step.")
        .open("rebuild.editor.show_object_page", "Crate")
        .target("rebuild.editor.properties.page.Material")
        .focus("rebuild.editor.panel.properties")
        .action("Click the Material icon.")
        .missing("The page icons are at the edge of Properties.")
        .on_click()
        .press("rebuild.editor.properties.page.Material");

    room_step(t, "The Surface page",
              "Surface sets how a material lies on the selected faces: its scale, its rotation and where it starts. A "
              "face is 1 flat side of a brush.")
        .target("rebuild.editor.properties.page.Surface")
        .focus("rebuild.editor.panel.properties")
        .action("Click the Surface icon.")
        .missing("The page icons are at the edge of Properties.")
        .on_click()
        .press("rebuild.editor.properties.page.Surface");

    room_step(t, "The 3D view and lighting page",
              "This page sets what the viewport shows and how it is lit. These settings belong to the editor, not to "
              "the selected object.")
        .target("rebuild.editor.properties.page.3D view and lighting")
        .focus("rebuild.editor.panel.properties")
        .action("Click the 3D view and lighting icon.")
        .missing("The page icons are at the edge of Properties.")
        .on_click()
        .press("rebuild.editor.properties.page.3D view and lighting");

    room_step(t, "The Skybox page",
              "A skybox is the sky you see around the map. The tutorial Sky explains this page.")
        .target("rebuild.editor.properties.page.Skybox")
        .focus("rebuild.editor.panel.properties")
        .action("Click the Skybox icon.")
        .missing("The page icons are at the edge of Properties.")
        .on_click()
        .press("rebuild.editor.properties.page.Skybox");

    room_step(t, "The Notes page",
              "Notes are reminders for you and your team, pinned to a place in the map. The tutorial Notes explains them.")
        .target("rebuild.editor.properties.page.Notes")
        .focus("rebuild.editor.panel.properties")
        .action("Click the Notes icon.")
        .missing("The page icons are at the edge of Properties.")
        .on_click()
        .press("rebuild.editor.properties.page.Notes");

    room_step(t, "Search the pages",
              "If you know the name of a page but not where it is, type the name here. ReBuild opens the page that "
              "matches.")
        .open("rebuild.editor.show_tab", "Object")
        .target("kit.search.##filter")
        .focus("rebuild.editor.panel.properties")
        .action("Type Skybox in Search properties.")
        .missing("Search properties is at the top of Properties.")
        .on_edit()
        .type("kit.search.##filter", "Skybox");

    room_step(t, "Next",
              "You can now find and change the settings of any object. Next, Your layout, your way shows how to "
              "arrange the panels to suit your work.")
        .sharp();
}

// ============================================================================================================== layout
RSR_TUTORIAL("rebuild.editor.layout", "rebuild", "Your layout, your way", "Arrange panels, switch workspaces and find any "
                                                                          "command. Your own layout is restored at the end.")
{
    room_tutorial(t);
    load_room(t);

    room_step(t, "Panels can move",
              "Every panel has a tab with its name. Drag the tab to another panel or to an edge of the window, and "
              "drop it on 1 of the marks that appear. To resize 2 panels, drag the line between them.")
        .open("rebuild.editor.layout", "docked")
        .target("rebuild.editor.panel.outliner")
        .missing("Open the Outliner with View, then Layout, then Panels.");

    room_step(t, "Ready made layouts",
              "A preset is a saved arrangement of all panels. Click this button to see the presets, each with a small "
              "picture. ReBuild starts with Studio.")
        .open("rebuild.editor.begin")
        .target("rebuild.editor.bar.layout")
        .action("Click the Layout button.")
        .missing("The Layout button is on the bar directly under the menu bar.")
        .on_click()
        .press("rebuild.editor.bar.layout");

    room_step(t, "Try Workbench",
              "Workbench puts the Outliner and Properties on the left and Content along the bottom. Your own "
              "arrangement returns when this tutorial ends.")
        .open("rebuild.editor.layout", "Studio")
        .target("rebuild.editor.bar.layout")
        .action("Click the Layout button, then Workbench.")
        .missing("The Layout button is on the bar directly under the menu bar.")
        .on_state("rebuild.editor.layout_workbench")
        .request("rebuild.editor.layout", "Workbench");

    room_step(t, "Back to Studio",
              "Studio has Place and Content on the left, and the Outliner above Properties on the right. These "
              "tutorials describe the Studio layout.")
        .target("rebuild.editor.bar.layout")
        .action("Click the Layout button, then Studio.")
        .missing("The Layout button is on the bar directly under the menu bar.")
        .on_state("rebuild.editor.layout_studio")
        .request("rebuild.editor.layout", "Studio");

    room_step(t, "Floating panels",
              "Docked panels sit side by side. Floating panels lie on top of a larger 3D view, and you can put them "
              "anywhere.")
        .open("rebuild.editor.layout", "docked")
        .target("rebuild.editor.bar.floating")
        .focus("rebuild.editor.viewport")
        .action("Click Floating.")
        .missing("Docked and Floating are on the bar directly under the menu bar.")
        .on_state("rebuild.editor.floating")
        .request("rebuild.editor.layout", "floating");

    room_step(t, "Dock them again",
              "Docked returns every panel to its column.")
        .target("rebuild.editor.bar.docked")
        .action("Click Docked.")
        .missing("Docked and Floating are on the bar directly under the menu bar.")
        .on_state("rebuild.editor.docked")
        .request("rebuild.editor.layout", "docked");

    room_step(t, "Only the 3D view",
              "This button hides all panels, so the map fills the whole window. The default shortcut is Ctrl+Space.")
        .open("rebuild.editor.layout", "panels")
        .target("rebuild.editor.bar.full")
        .action("Click the full viewport button, or press Ctrl+Space.")
        .missing("The full viewport button is at the right of the bar under the menu bar.")
        .on_state("rebuild.editor.full_view")
        .request("rebuild.editor.layout", "full");

    room_step(t, "Bring the panels back",
              "The same button or shortcut shows all panels again.")
        .target("rebuild.editor.bar.full")
        .action("Click the button again, or press Ctrl+Space.")
        .missing("Press Ctrl+Space to show the panels again.")
        .on_state("rebuild.editor.panels_shown")
        .request("rebuild.editor.layout", "panels");

    room_step(t, "Hide only the right side",
              "These buttons show or hide 1 side of the window. They are useful on a small screen.")
        .open("rebuild.editor.begin")
        .target("rebuild.editor.bar.right")
        .action("Click the Right panels button.")
        .missing("The panel buttons are on the bar directly under the menu bar.")
        .on_click()
        .press("rebuild.editor.bar.right");

    room_step(t, "Workspaces",
              "A workspace is set up for 1 kind of work, such as Terrain or Lighting. Each has its own tools and "
              "remembers its own layout. Click a name to switch.")
        .open("rebuild.editor.layout", "panels")
        .target("rebuild.editor.workspace.Terrain")
        .focus("rebuild.editor.header")
        .action("Click Terrain.")
        .missing("The workspace names are on the bar at the top of the viewport.")
        .on_state("rebuild.editor.workspace_terrain")
        .request("rebuild.editor.show_workspace", "Terrain");

    room_step(t, "Back to Layout",
              "Layout is the workspace for brushes, props and everyday work.")
        .target("rebuild.editor.workspace.Layout")
        .action("Click Layout.")
        .missing("The workspace names are on the bar at the top of the viewport.")
        .on_state("rebuild.editor.workspace_layout")
        .request("rebuild.editor.show_workspace", "Layout");

    room_step(t, "Find any command",
              "The search window finds tools, settings, panels, layouts and the objects in your map. It is the "
              "quickest way when you forget where something is. The default keys are F3 and Ctrl F.")
        .target("rebuild.editor.bar.search")
        .action("Click the search field, or press F3 or Ctrl F.")
        .missing("The search field is on the bar directly under the menu bar.")
        .on_click()
        .press("rebuild.editor.bar.search");

    room_step(t, "Use the search",
              "Type a few letters, such as grid, and pick a result with the mouse, or with the arrow keys and Enter. "
              "Escape closes the window.")
        .sharp();

    room_step(t, "Keep your own layout",
              "To keep an arrangement you like, open the Layout list and use Save current layout to give it a name. "
              "Import or export presets shares it as a file. Next, Every menu explains the menu bar.")
        .target("rebuild.editor.bar.layout")
        .missing("The Layout button is on the bar directly under the menu bar.");
}

// =============================================================================================================== menus
#define MENU_WHERE "The menu bar is at the top of ReBuild."
#define MENU_OPEN(key, title, body, act)                                                                               \
    t.step(title, body)                                                                                                \
        .target("rebuild.editor.menu." key)                                                                            \
        .action(act)                                                                                                   \
        .missing(MENU_WHERE)                                                                                           \
        .on_click()                                                                                                    \
        .press("rebuild.editor.menu." key)
#define MENU_LIST(key, title, body)                                                                                    \
    t.step(title, body)                                                                                                \
        .target("rebuild.editor.menu." key ".list")                                                                    \
        .focus("rebuild.editor.menu." key)                                                                             \
        .missing("The list closed. Click the menu name again to see it.")

RSR_TUTORIAL("rebuild.editor.menus", "rebuild", "Every menu", "What each menu contains and when you need it.")
{
    room_tutorial(t);
    load_room(t);

    t.step("The menu bar",
           "Every command of ReBuild is in 1 of these menus. The keys written beside a command are its shortcut. This "
           "tutorial only opens the menus and does not run their commands.")
        .target("rebuild.editor.menu.file")
        .focus("rebuild.editor.menu.help")
        .missing(MENU_WHERE);

    MENU_OPEN("file", "File", "File holds the commands for whole maps.", "Click File.");
    MENU_LIST("file", "Inside File",
              "Recent projects lists the maps you opened last. Save writes to the same file, and Save as... asks for a "
              "new name. Recovery snapshots... restores work after a crash.");

    MENU_OPEN("edit", "Edit", "Edit holds the commands for selected objects.", "Click Edit.");
    MENU_LIST("edit", "Inside Edit",
              "Here you find Undo and Redo, the copy commands, Delete selection and the group commands. Snap selection "
              "puts objects back on the grid.");

    MENU_OPEN("view", "View", "View controls what you see. Nothing in it changes the map.", "Click View.");
    MENU_LIST("view", "Inside View",
              "The top part sets the layout and opens panels. Below it are Frame selection, the grid switches and "
              "Wireframe. Text size makes all text larger or smaller, from 75 to 175 percent.");
    MENU_LIST("view", "Asset problems",
              "Asset problems lists models and materials that ReBuild could not find or read. Check it when a surface "
              "or a model is missing.");

    MENU_OPEN("add", "Add", "Add puts new objects into the map.", "Click Add.");
    MENU_LIST("add", "Inside Add",
              "Box brush, Player start and Point light are the basics. Curved brushes & primitives... makes round "
              "shapes. Scatter static props / clutter... spreads many small models over an area.");

    MENU_OPEN("brush", "Brush", "Brush holds the commands for solid shapes.", "Click Brush.");
    MENU_LIST("brush", "Inside Brush",
              "Clip brushes cuts a brush in 2. Presets... and Building... place ready-made shapes. Material paint and "
              "Surface properties change how faces look.");

    MENU_OPEN("terrain", "Terrain", "Terrain is ground with hills and valleys.", "Click Terrain.");
    MENU_LIST("terrain", "Inside Terrain",
              "Add terrain tile makes a flat piece of ground that you can sculpt. Stitch terrain tiles... joins the "
              "edges of neighbouring pieces. The tutorial Terrain teaches all of it.");

    MENU_OPEN("build", "Build", "Build turns your map into something the game can load.", "Click Build.");
    MENU_LIST("build", "Inside Build",
              "Build map makes the map file. Build mod makes a folder the game can install. Live test starts the game "
              "in your map. The tutorials Build a map, Build a mod and Live test explain them, so do not click them "
              "yet.");

    MENU_OPEN("window", "Window", "Window opens the specialised tools.", "Click Window.");
    MENU_LIST("window", "Inside Window",
              "This menu lists the tools for triggers, NPCs, ziplines, water, sky and more. An NPC is a character the "
              "computer controls. The NavMesh marks where NPCs can walk.");

    MENU_OPEN("help", "Help", "Help holds explanations and the tutorials.", "Click Help.");
    MENU_LIST("help", "Inside Help",
              "Editor controls shows a short list of mouse and key controls. You can also start the tutorials again "
              "from here. Next, learn Keyboard shortcuts.");
}

// ================================================================================================================ keys
RSR_TUTORIAL("rebuild.editor.keys", "rebuild", "Keyboard shortcuts", "Look up shortcuts and change them.")
{
    room_tutorial(t);
    load_room(t);

    t.step("Why use shortcuts",
           "A shortcut is a key, or several keys together, that runs a command at once. Knowing a handful saves a lot "
           "of time. These tutorials give the default keys, so yours may differ if you changed them.")
        .sharp();

    t.step("Open the list",
           "This window lists every command that can have a key. Open it with Keyboard shortcuts... in the Window menu.")
        .target("rebuild.editor.menu.window")
        .action("Click Window, then Keyboard shortcuts...")
        .missing(MENU_WHERE)
        .on_state("rebuild.editor.shortcuts_open")
        .request("rebuild.editor.window", "shortcuts");

    t.step("Look up a key",
           "Type the name of a command or a key in the search field. Click a key in the list to change it. Changes "
           "apply to your own ReBuild, so change a key only if you mean to.")
        .open("rebuild.editor.window", "shortcuts")
        .target("rebuild.editor.shortcuts")
        .missing("Click Window, then Keyboard shortcuts... to open the list.");

    t.step("Presets and files",
           "The preset list replaces all keys with a ready-made set. Export... writes your keys to a file, so you can "
           "take them to another PC.")
        .open("rebuild.editor.window", "shortcuts")
        .target("rebuild.editor.shortcuts")
        .missing("Click Window, then Keyboard shortcuts... to open the list.");

    t.step("Where keys work",
           "Copy, paste and save work anywhere in ReBuild. Undo, delete and the tool keys only work while the mouse is "
           "over the 3D view, so typing in a panel does not change the map.")
        .open("rebuild.editor.window", "close")
        .target("rebuild.editor.viewport")
        .missing("The viewport is the large area in the middle of ReBuild.");

    room_step(t, "Practice: rotate",
              "Tools have shortcuts too. The default for Rotate is Ctrl+R.")
        .open("rebuild.editor.prepare", "Select:Crate")
        .target("rebuild.editor.viewport")
        .action("Put the mouse over the view and press Ctrl+R.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.tool_rotate")
        .request("rebuild.editor.tool", "Rotate");

    room_step(t, "Practice: scale",
              "The default key for Scale is S.")
        .target("rebuild.editor.viewport")
        .action("Put the mouse over the view and press S.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.tool_scale")
        .request("rebuild.editor.tool", "Scale");

    room_step(t, "Practice: grid size",
              "Hold Shift and turn the mouse wheel over the view to double or halve the grid size. A large grid suits "
              "walls and a small one suits details.")
        .target("rebuild.editor.viewport")
        .focus("rebuild.editor.header.grid")
        .action("Hold Shift and turn the mouse wheel over the view.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.grid_changed")
        .request("rebuild.editor.grid", "double");

    t.step("A short list on 1 page",
           "Editor controls in the Help menu shows the most used mouse and key controls. Open it whenever you need a "
           "reminder. The last editor tutorial is Saving and recovery.")
        .target("rebuild.editor.menu.help")
        .missing(MENU_WHERE);
}

// ============================================================================================================== saving
RSR_TUTORIAL("rebuild.editor.saving", "rebuild", "Saving and recovery", "Save maps and recover work after a crash.")
{
    room_tutorial(t);
    load_room(t);

    t.step("2 kinds of map files",
           "ReBuild's own format ends in .rmap and keeps everything you make here. The older .map format is plain text "
           "that other map editors can read. Use .rmap for your own maps.")
        .sharp();

    room_step(t, "Make a change",
              "You need a change to save, so move the crate a little.")
        .open("rebuild.editor.prepare", "Move:Crate")
        .target("rebuild.editor.viewport")
        .action("Drag the crate.")
        .missing("The viewport is the large area in the middle of ReBuild.")
        .on_state("rebuild.editor.moved")
        .request("rebuild.editor.move", "64 0 0");

    room_step(t, "Save",
              "Save writes the open map to its file and replaces the previous contents. Here that is only the practice "
              "copy in the tutorial folder. The tutorial never clicks Save for you.")
        .target("rebuild.editor.bar.save")
        .action("Click Save map, or press Ctrl+S.")
        .missing("Save map is on the bar directly under the menu bar.")
        .on_state("rebuild.editor.saved");

    room_step(t, "Saving happens in the background",
              "You can keep working while a map is being written. When it is done, the status text shows Saved and the "
              "file name.")
        .target("rebuild.editor.status")
        .missing("The status text is at the right end of the menu bar.");

    room_step(t, "Save under a new name",
              "Save as... in the File menu asks for a name and a place. From then on, you are working on that new "
              "file. Use it before a big change to keep the older version. ReBuild asks before it replaces an existing "
              "file.")
        .target("rebuild.editor.menu.file")
        .missing(MENU_WHERE);

    room_step(t, "Recovery snapshots",
              "A snapshot is a spare copy of your map that ReBuild makes automatically. If the program or the PC "
              "crashes, you can restore your work from it.")
        .target("rebuild.editor.menu.file")
        .action("Click File, then Recovery snapshots...")
        .missing(MENU_WHERE)
        .on_state("rebuild.editor.recovery_open")
        .request("rebuild.editor.window", "recovery");

    room_step(t, "The recovery window",
              "Automatically save recovery copies turns snapshots on, and Recovery interval sets the seconds between "
              "them. Restore as unsaved map opens a snapshot as a new map, so your files are never replaced. Click "
              "Close when you are done.")
        .open("rebuild.editor.window", "recovery")
        .target("rebuild.editor.recovery")
        .missing("Click File, then Recovery snapshots... to open the window.");

    t.step("You know the editor",
           "You can now open, move around, select, change and save a map. The next tutorials are about building. Start "
           "with Tools and the tool strip, then Your first brush.")
        .open("rebuild.editor.window", "close")
        .sharp();
}
} // namespace
