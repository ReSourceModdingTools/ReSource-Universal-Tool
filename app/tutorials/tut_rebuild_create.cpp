// ReBuild tutorials, part 2: creating content and building. Part 1 (editor basics) is tut_rebuild.cpp.
// Contract: research/tutorials/API.md. The state, events and requests used here are in map_editor_tutorial_create.inl.
#include "foundation/ui_tutorial.hpp"

namespace
{
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

constexpr const char *in_view = "The 3D view is the large area in the middle. If it is not there, close the start page "
                                "or open a map.";
constexpr const char *in_place = "Open Place from the tabs on the left, or from the Window menu.";
constexpr const char *in_strip = "The tool strip is the column of buttons at the left edge of the 3D view.";
constexpr const char *in_props = "Open Properties from the tabs on the right, or from the Window menu.";
constexpr const char *in_content = "Open Content from the tabs on the left, or from the Window menu.";
constexpr const char *in_build = "Open the Build tab next to Properties, or choose Testing options... in the Build menu.";

void begin(Tutorial &t)
{
    t.examples("rebuild");
    t.unsaved("rebuild.unsaved");
}
// Every step works on the example map only.
Step map_step(Tutorial &t, const char *title, const char *body)
{
    Step step = t.step(title, body);
    step.need("rebuild.create.example_open", "This step works on the example map. Open it first, so your own maps stay "
                                             "unchanged.");
    return step;
}
Step category(Tutorial &t, const char *title, const char *body, const char *name, const char *target, const char *state,
              const char *action)
{
    Step step = map_step(t, title, body);
    step.open("rebuild.create.show", "place")
        .target(target)
        .action(action)
        .missing(in_place)
        .on_state(state)
        .request("rebuild.create.show_category", name);
    return step;
}

// ---------------------------------------------------------------------------------------------------- creating
RSR_TUTORIAL("rebuild.create.tools", "rebuild", "Tools and the tool strip", "What each tool does and how to switch between "
                                                                            "them.")
{
    begin(t);
    map_step(t, "The 3D view",
             "This is where you build your map, the level the game loads. Everything in this tutorial happens on an "
             "example map, and you can undo it.")
        .target("rebuild.editor.viewport").missing(in_view);
    map_step(t, "The tool strip",
             "Each button is a tool, and the active tool decides what a click in the view does. The highlighted button "
             "is the active tool. Point at a button to read its name and shortcut.")
        .target("rebuild.editor.rail").focus("rebuild.editor.viewport").missing(in_strip);
    map_step(t, "Select", "Select picks objects. It never creates or moves anything, so it is the safe tool to return to.")
        .target("rebuild.editor.tool.tool.select").action("Click Select.").missing(in_strip)
        .on_state("rebuild.create.tool_select").request("rebuild.create.use_tool", "tool.select");
    map_step(t, "Move",
             "Move puts 3 arrows on the selected object. Drag an arrow to slide the object along that axis only. A "
             "sideways move then keeps its height.")
        .target("rebuild.editor.tool.tool.move").focus("rebuild.editor.viewport").action("Click Move.").missing(in_strip)
        .on_state("rebuild.create.tool_move").request("rebuild.create.use_tool", "tool.move");
    map_step(t, "Rotate", "Rotate puts rings around the selected object. Drag a ring to turn the object around that axis.")
        .target("rebuild.editor.tool.tool.rotate").focus("rebuild.editor.viewport").action("Click Rotate.").missing(in_strip)
        .on_state("rebuild.create.tool_rotate").request("rebuild.create.use_tool", "tool.rotate");
    map_step(t, "Scale", "Scale makes the selected object larger or smaller. For an exact size, type it in Properties.")
        .target("rebuild.editor.tool.tool.scale").focus("rebuild.editor.viewport").action("Click Scale.").missing(in_strip)
        .on_state("rebuild.create.tool_scale").request("rebuild.create.use_tool", "tool.scale");
    map_step(t, "The options row",
             "This row above the view belongs to the active tool and changes with it. Look here to adjust how a tool "
             "behaves, for example to change the grid it snaps to.")
        .target("rebuild.editor.header").missing("The options row is at the top edge of the 3D view.");
    map_step(t, "Measure",
             "Measure shows the distance between the points you click. Distances are in units, the game's measure of "
             "length.")
        .target("rebuild.editor.tool.tool.measure").focus("rebuild.editor.viewport").action("Click Measure.").missing(in_strip)
        .on_state("rebuild.create.tool_measure").request("rebuild.create.use_tool", "tool.measure");
    map_step(t, "Leave a tool",
             "Click Select to leave the current tool. Do this whenever a click in the view does something you did not "
             "expect.")
        .target("rebuild.editor.tool.tool.select").action("Go back to Select.").missing(in_strip)
        .on_state("rebuild.create.tool_select").request("rebuild.create.use_tool", "tool.select");
}

RSR_TUTORIAL("rebuild.create.brushes", "rebuild", "Your first brush", "Place, size and cut solid blocks.")
{
    begin(t);
    map_step(t, "The Place panel",
             "Place holds everything you can add to a map. The column of buttons lists the categories. Click a "
             "category to see what it offers.")
        .open("rebuild.create.show", "place").target("rebuild.editor.panel.place").missing(in_place);
    category(t, "Open Geometry",
             "Geometry holds brushes. A brush is a solid block, and floors, walls and ramps are all built from brushes.",
             "Geometry", "rebuild.create.category.Geometry", "rebuild.create.category_geometry", "Click Add shape (Geometry).");
    map_step(t, "Pick Box", "Every shape has a picture. After you click one, an outline of the block follows the cursor in the view.")
        .open("rebuild.create.show_category", "Geometry").target("rebuild.create.tile.Box").focus("rebuild.editor.viewport")
        .action("Click Box.").missing(in_place).on_state("rebuild.create.placing").press("rebuild.create.tile.Box");
    map_step(t, "Place it in the map",
             "An orange outline means the block fits, and red means something is in the way. Click to place the block "
             "at the size shown. To set the size yourself, drag to draw its floor area, then move the cursor to set "
             "the height and click.")
        .target("rebuild.editor.viewport").action("Click a free spot on the floor.").missing(in_view)
        .on_state("rebuild.create.brush_added").request("rebuild.create.add", "box");
    map_step(t, "While you place",
             "Press R to turn the outline. Hold Shift while you click to keep placing blocks, and press Esc to stop. "
             "The block you placed stays selected, so you can change it right away.")
        .target("rebuild.editor.viewport").missing(in_view);
    map_step(t, "Type an exact size",
             "The Object tab in Properties shows the selected block. Width, Depth and Height are its size in units. "
             "Exact sizes help blocks line up without gaps.")
        .open("rebuild.create.show_properties", "Object").target("rebuild.editor.panel.properties")
        .action("Change Width, Depth or Height of the selected block.").missing(in_props)
        .on_state("rebuild.create.map_edited").request("rebuild.create.change", "size");
    map_step(t, "Drag a side",
             "A selected block also has handles on its sides. Drag a handle to pull that side out or push it in. The "
             "opposite side stays where it is. Each drag is 1 undo step.")
        .target("rebuild.editor.viewport").action("Drag a handle on the block.").missing(in_view)
        .on_state("rebuild.create.map_edited").request("rebuild.create.change", "size");
    map_step(t, "Other shapes",
             "Every other shape is placed the same way. Use a wedge as a ramp and an arch as a round doorway. While a "
             "shape follows the cursor, Properties shows its settings.")
        .open("rebuild.create.show_category", "Geometry").target("rebuild.create.tile.Cylinder").focus("rebuild.editor.viewport")
        .action("Click Cylinder, then click in the view.").missing(in_place)
        .on_state("rebuild.create.brush_added").request("rebuild.create.add", "cylinder");
    map_step(t, "Cut a brush",
             "Clip cuts the selected brush along a line. With the tool active, click 2 points across the brush. A 3rd "
             "point tilts the cut. You can keep the front, the back or both halves.")
        .target("rebuild.editor.tool.tool.clip").focus("rebuild.editor.viewport").action("Click Clip.").missing(in_strip)
        .on_state("rebuild.create.tool_clip").request("rebuild.create.use_tool", "tool.clip");
    map_step(t, "Back to Select", "You can now place, size and cut blocks. Switch back to Select so that your next "
                                  "click does not cut anything.")
        .target("rebuild.editor.tool.tool.select").action("Click Select.").missing(in_strip)
        .on_state("rebuild.create.tool_select").request("rebuild.create.use_tool", "tool.select");
}

RSR_TUTORIAL("rebuild.create.faces", "rebuild", "Faces and materials", "Choose how every surface looks.")
{
    begin(t);
    map_step(t, "Select a brush",
             "A face is 1 flat side of a brush. A material defines how a surface looks, such as concrete or metal. "
             "Every face can have its own material.")
        .target("rebuild.editor.viewport").action("Click a brush in the view.").missing(in_view)
        .on_state("rebuild.create.brush_selected").request("rebuild.create.select", "brush");
    map_step(t, "The Material tab",
             "The Material tab in Properties shows the material of the selection. With nothing selected, it sets the "
             "material for new brushes.")
        .open("rebuild.create.show", "properties").target("rebuild.editor.properties.page.Material").action("Click Material.")
        .missing(in_props).on_state("rebuild.create.properties_material").press("rebuild.editor.properties.page.Material");
    map_step(t, "The Materials list",
             "Materials in Content lists the loaded materials. Type part of a name in the search box and click a tile "
             "to choose it. Game packages are the files that hold game assets. Until you load some, the list has only "
             "tool materials.")
        .open("rebuild.create.show_content", "Materials").target("rebuild.editor.panel.content").missing(in_content);
    map_step(t, "Apply it to the whole brush", "This gives every face of the selected brush the chosen material.")
        .open("rebuild.create.show_content", "Materials").target("rebuild.create.materials.apply")
        .action("Choose a tile, then click Apply to selection.")
        .missing("Apply to selection is at the end of the Materials list in Content. Scroll down to it.")
        .on_state("rebuild.create.material_applied")
        .request("rebuild.create.change", "material");
    map_step(t, "Work on 1 face", "Face select picks a single face, where Select picks the whole brush.")
        .target("rebuild.editor.tool.tool.faces").focus("rebuild.editor.viewport").action("Click Face select.").missing(in_strip)
        .on_state("rebuild.create.tool_faces").request("rebuild.create.use_tool", "tool.faces");
    map_step(t, "Pick the face", "The face you pick is outlined in the view.")
        .target("rebuild.editor.viewport").action("Click 1 side of the brush.").missing(in_view)
        .on_state("rebuild.create.face_selected").request("rebuild.create.select", "face");
    map_step(t, "Fit the material",
             "Surface shows the settings of the picked face. Rotation turns the material, Scale makes its pattern "
             "larger or smaller and Shift slides it. Use them to line up a pattern with an edge.")
        .open("rebuild.create.show_properties", "Surface").target("rebuild.editor.panel.properties").action("Change Scale, Shift or Rotation.")
        .missing(in_props).on_state("rebuild.create.map_edited").request("rebuild.create.change", "uv");
    map_step(t, "Push or pull the face",
             "Push / pull in the same tab moves only this face, so the brush grows or shrinks on that side.")
        .open("rebuild.create.show_properties", "Surface").target("rebuild.editor.panel.properties").action("Move the face with Push / pull.")
        .missing(in_props).on_state("rebuild.create.map_edited").request("rebuild.create.change", "push");
    map_step(t, "Paint faces",
             "Material paint applies the chosen material to every face you click. Use it to cover a room quickly.")
        .target("rebuild.editor.tool.tool.paint").focus("rebuild.editor.viewport").action("Click Material paint.").missing(in_strip)
        .on_state("rebuild.create.tool_paint").request("rebuild.create.use_tool", "tool.paint");
    map_step(t, "Stop painting", "Leave the tool when you are done. Otherwise your next click paints again.")
        .target("rebuild.editor.tool.tool.select").action("Click Select.").missing(in_strip)
        .on_state("rebuild.create.tool_select").request("rebuild.create.use_tool", "tool.select");
}

RSR_TUTORIAL("rebuild.create.presets", "rebuild", "Shapes, buildings and presets", "Reuse groups of objects and generate new ones.")
{
    begin(t);
    map_step(t, "Open Presets", "A preset, or template, is a saved group of brushes, models or both that you can place "
                                "as often as you like.")
        .open("rebuild.create.show_category", "Geometry").target("rebuild.create.card.Presets").action("Click Presets.").missing(in_place)
        .on_state("rebuild.create.presets_open").press("rebuild.create.card.Presets");
    map_step(t, "Find a preset",
             "All, Brushes, Models and Mixed choose what is listed. Search templates finds one by name. The Shapes "
             "category holds rooms, stairs and other shapes that ReBuild generates for you.")
        .open("rebuild.create.show_presets").target("rebuild.editor.panel.place").missing(in_place);
    map_step(t, "Open a shape", "Click a shape to show its settings in Properties. Without Properties they are below the list.")
        .open("rebuild.create.show_presets").target("rebuild.editor.panel.place").action("Click a shape in the Shapes category.").missing(in_place)
        .on_state("rebuild.create.shape_open").request("rebuild.create.show_presets", "shape");
    map_step(t, "Set it up",
             "Dimensions sets the size in units. Repeat makes copies in a row, or a stack along Z, and Spacing is the "
             "gap between them. Preview shows the result in the view before anything is added.")
        .open("rebuild.create.show_presets", "shape").target("rebuild.editor.panel.place").focus("rebuild.editor.viewport").missing(in_place);
    map_step(t, "Add it to the map",
             "Place brushes attaches the shape to your cursor so you can click a spot. Create at base centre adds it "
             "at the position typed under Base centre.")
        .open("rebuild.create.show_presets", "shape").target("rebuild.create.presets.place").focus("rebuild.editor.viewport")
        .action("Click Place brushes, then click in the view.").missing("Place brushes is below the settings of the shape, in Properties. Scroll down there.")
        .on_state("rebuild.create.brush_added").request("rebuild.create.add", "box");
    map_step(t, "Buildings",
             "A building preset stacks floors, called tiers, from bottom to top. Add tier adds another. Floors and "
             "Floor height set how tall a tier is. Setback makes it narrower than the tier below. Model tiers and "
             "facades need assets from a game package.")
        .open("rebuild.create.show_presets").target("rebuild.editor.panel.place").missing(in_place);
    map_step(t, "Keep your own",
             "To make your own template, select objects and click Save selection as template. Type a name and a category, then click "
             "Save to write it to your preset files. Only do this for things you want to keep.")
        .open("rebuild.create.show_presets").target("rebuild.create.presets.save")
        .missing("Save selection as template is under the list. Scroll down in Place.");
}

RSR_TUTORIAL("rebuild.create.props", "rebuild", "Props and the asset browser", "Find models and place them in the map.")
{
    begin(t);
    category(t, "Open Props", "A prop is a model placed in the map, such as a crate or a tree.", "Props",
             "rebuild.create.category.Props", "rebuild.create.category_props", "Click Model (Props).");
    map_step(t, "Where models come from",
             "The tiles are models from an installed game or from loaded packages. ReBuild includes no game models, so "
             "without either the list is empty. In that case, read this tutorial now and return to it later.")
        .open("rebuild.create.show_category", "Props").target("rebuild.editor.panel.place").missing(in_place);
    map_step(t, "The Models tab",
             "Models in Content is the same list with more room. Loaded shows models that are ready now. Map RPaks "
             "sorts them by map package. An RPak is one of the game's package files, and Open RPak... loads one you "
             "choose.")
        .open("rebuild.create.show_content", "Models").target("rebuild.editor.panel.content").missing(in_content);
    map_step(t, "Choose its class",
             "Type sets the class of the placed model, which decides what it can do. A static prop never moves and "
             "costs the game the least. Other classes can move, play animations or be opened.")
        .open("rebuild.create.show_content", "Models").target("rebuild.editor.panel.content").missing(in_content);
    map_step(t, "Size and model settings",
             "Open Placement to set the scale, angle, size and skin before you place the model. A skin is an "
             "alternative set of materials. Bodygroups are parts that can be switched. The same box edits the model "
             "once it is placed.")
        .open("rebuild.create.show_content", "Models").target("rebuild.editor.panel.content").missing(in_content);
    map_step(t, "Place a prop",
             "Click a tile, then click in the view. Hold Shift to place several. You can also drag a tile into the view.")
        .open("rebuild.create.show_category", "Props").target("rebuild.editor.viewport").focus("rebuild.editor.panel.place")
        .action("Place a model, or use Skip step if the list is empty.").missing(in_view).on_state("rebuild.create.entity_added");
    map_step(t, "Placement options",
             "These options appear while you place. Snap to objects lines a prop up with its neighbours. Align to view "
             "turns it to face you. Collide stops you from placing it inside something else.")
        .target("rebuild.editor.header").missing("The options row is at the top edge of the 3D view.");
    map_step(t, "Change it later",
             "With the prop selected, Object shows its class, model, position, rotation and scale, then all its "
             "properties. Click the class at the top to change it. Add property adds a property.")
        .open("rebuild.create.show_properties", "Object").target("rebuild.editor.panel.properties").missing(in_props);
    map_step(t, "Everything in 1 list",
             "Assets shows materials, models and particles together. Use it when you do not know which kind of asset "
             "you need.")
        .open("rebuild.create.show_content", "Assets").target("rebuild.editor.panel.content").missing(in_content);
}

RSR_TUTORIAL("rebuild.create.entities", "rebuild", "Entities and the player start", "Add objects that do something.")
{
    begin(t);
    category(t, "Open Entities", "An entity is an object with a function, such as a light, a sound, a door or a place "
                                 "where players appear.",
             "Entities", "rebuild.create.category.Entities", "rebuild.create.category_entities", "Click Entities.");
    map_step(t, "Find the player start",
             "A map needs a place where the player appears. The class name of that entity is info_player_start. The "
             "search checks names and descriptions.")
        .open("rebuild.create.show_category", "Entities").target("rebuild.create.place.search")
        .action("Type info_player_start.").missing(in_place).on_state("rebuild.create.searching_start")
        .type("rebuild.create.place.search", "info_player_start");
    map_step(t, "Pick it", "Common shows the entities you need most, All lists every class and Recent shows what you "
                        "placed before. Click the player start under All entities, and its marker follows your "
                        "cursor. Properties shows its settings before you place it.")
        .target("rebuild.create.entity.info_player_start").focus("rebuild.editor.viewport").action("Click the player start in the list.")
        .missing("Type info_player_start in the Place search box, then open the group in the list.").on_state("rebuild.create.placing")
        .press("rebuild.create.entity.info_player_start");
    map_step(t, "Place it", "Place it on top of a floor. Press R to turn it, so the player faces the right way at the "
                            "start.")
        .target("rebuild.editor.viewport").action("Click on a floor.").missing(in_view)
        .on_state("rebuild.create.entity_added").request("rebuild.create.add", "info_player_start");
    map_step(t, "Read its settings",
             "Position is where the entity is and Rotation is which way it faces. Type a new value and press Enter to "
             "apply it.")
        .open("rebuild.create.show_properties", "Object").target("rebuild.editor.panel.properties").missing(in_props);
    map_step(t, "Add a property",
             "Properties lists everything that is set on the entity. Add property shows every property its class takes, "
             "with what it does and its default. You can also type a name of your own.")
        .open("rebuild.create.show_properties", "Object").target("rebuild.property.add").action("Click Add property.")
        .missing("Click the player start in the view to select it. Add property is in the Object tab of Properties.")
        .on_click().press("rebuild.property.add");
    map_step(t, "Change a property",
             "Choose a property, set its value and click Add. It is then in the list, where you can change it at any time. "
             "Right-click its name to remove it, so the game uses its default.")
        .open("rebuild.create.show_properties", "Object").target("rebuild.editor.panel.properties").action("Add or change any property.")
        .missing(in_props).on_state("rebuild.create.map_edited").request("rebuild.create.change", "key");
    map_step(t, "Clear the search", "Clear the search so that Place shows the whole list again.")
        .open("rebuild.create.show", "place").target("rebuild.create.place.search").action("Clear the search box.").missing(in_place)
        .on_state("rebuild.create.search_empty").request("rebuild.create.clear_search");
}

RSR_TUTORIAL("rebuild.create.lights", "rebuild", "Lights and spawn points", "Light the map and mark where players and others "
                                                                            "appear.")
{
    begin(t);
    category(t, "Open Lighting", "A map with baked light is dark wherever no light reaches. The Lighting category "
                                 "holds the lights.", "Lighting",
             "rebuild.create.category.Lighting", "rebuild.create.category_lighting", "Click Lighting.");
    map_step(t, "Add a light", "A point light shines in all directions. A spot light shines in a cone, like a torch. "
                              "While it is on your cursor, Properties sets its color, intensity and radius.")
        .open("rebuild.create.show_category", "Lighting").target("rebuild.editor.panel.place").focus("rebuild.editor.viewport")
        .action("Click a light, then click in the view.").missing(in_place)
        .on_state("rebuild.create.entity_added").request("rebuild.create.add", "light");
    map_step(t, "Light settings",
             "Selected lights changes the lights you picked. Colour tints the light, and Temperature (K) goes from "
             "warm to cold. Brightness is its strength and Range is how far it reaches. "
             "With Show radius in viewport on, you can also drag the white handle in the view.")
        .open("rebuild.create.show_properties", "Lighting").target("rebuild.editor.panel.properties").focus("rebuild.editor.viewport").missing(in_props);
    map_step(t, "Find any light",
             "Scene lights lists every light in the map. Solo shows only that light, so you can judge it on its own.")
        .open("rebuild.create.show_properties", "Lighting").target("rebuild.editor.panel.properties").missing(in_props);
    category(t, "Open Spawns", "The Spawns category holds markers for where players and others appear.", "Spawns",
             "rebuild.create.category.Spawns", "rebuild.create.category_spawns", "Click Spawns.");
    map_step(t, "Add a spawn", "Leave room around the marker, so nobody appears inside a wall. Yaw in Properties "
                              "turns it before you place it.")
        .open("rebuild.create.show_category", "Spawns").target("rebuild.editor.panel.place").focus("rebuild.editor.viewport")
        .action("Click a marker, then click on a floor.").missing(in_place)
        .on_state("rebuild.create.entity_added").request("rebuild.create.add", "info_player_start");
}

RSR_TUTORIAL("rebuild.create.terrain", "rebuild", "Terrain", "Shape and paint the ground.")
{
    begin(t);
    category(t, "Open Terrain", "Terrain is ground made from a grid of points that you can raise and lower.", "Terrain",
             "rebuild.create.category.Terrain", "rebuild.create.category_terrain", "Click Terrain.");
    map_step(t, "Add a tile",
             "A tile is a flat sheet of ground. Under New tile, Size (cells) is the number of squares per side and "
             "Spacing (u) is the size of each square. Smaller squares allow finer shapes but cost more performance.")
        .open("rebuild.create.show_category", "Terrain").target("rebuild.create.terrain.add_tile").focus("rebuild.editor.viewport")
        .action("Click Add tile, then click in the view.").missing("Open the New tile group in Place, under Terrain.")
        .on_state("rebuild.create.terrain_added").request("rebuild.create.add", "terrain");
    map_step(t, "Pick a brush",
             "The tiles at the top are brushes for sculpting. They raise, smooth, level or roughen the ground, or cut "
             "it into steps. Point at a brush to read what it does.")
        .open("rebuild.create.show_category", "Terrain").target("rebuild.editor.panel.place").action("Click a sculpt brush.").missing(in_place)
        .on_state("rebuild.create.tool_sculpt").request("rebuild.create.use_tool", "sculpt");
    map_step(t, "Brush settings",
             "Brush radius (u) is the size of the brush. Strength is how fast it works. A higher Hardness keeps the "
             "full strength closer to the edge.")
        .open("rebuild.create.show_category", "Terrain").target("rebuild.editor.panel.place").missing(in_place);
    map_step(t, "Sculpt", "Drag on the ground to shape it. Each stroke is 1 undo step.")
        .target("rebuild.editor.viewport").action("Drag on the terrain tile.").missing(in_view)
        .on_state("rebuild.create.map_edited").request("rebuild.create.change", "terrain");
    map_step(t, "Refine, Thicken and Erode",
             "Selected terrain works on the whole tile. Refine splits every triangle into 4 for finer work. Thicken "
             "adds an underside. Erode wears the ground down as rain would.")
        .open("rebuild.create.show_category", "Terrain").target("rebuild.editor.panel.place").missing(in_place);
    map_step(t, "Join 2 tiles",
             "The Stitch tiles group appears when exactly 2 tiles are selected. Stitch joins their open edges. "
             "Tolerance (u) is how far apart the edges may be.")
        .open("rebuild.create.show_category", "Terrain").target("rebuild.editor.panel.place").missing(in_place);
    category(t, "Open Paint", "Paint applies materials to the selected terrain in layers.", "Paint", "rebuild.create.category.Paint",
             "rebuild.create.category_paint", "Click Blend paint (Paint).");
    map_step(t, "Layers",
             "Base covers everything, and Add layer adds a material on top of it. Paint applies the layer, Erase "
             "removes it and Smooth softens the border. The materials come from loaded packages.")
        .open("rebuild.create.show_category", "Paint").target("rebuild.editor.panel.place").focus("rebuild.editor.viewport").missing(in_place);
    map_step(t, "Back to Select", "Leave the brush so that your next click only selects.")
        .target("rebuild.editor.tool.tool.select").action("Click Select.").missing(in_strip)
        .on_state("rebuild.create.tool_select").request("rebuild.create.use_tool", "tool.select");
}

RSR_TUTORIAL("rebuild.create.effects", "rebuild", "Water, decals, vegetation and particles", "Add detail and life to the map.")
{
    begin(t);
    category(t, "Open Water", "Water fills a box-shaped volume in the map.", "Water", "rebuild.create.category.Water",
             "rebuild.create.category_water", "Click Water.");
    map_step(t, "Draw water",
             "Choose water sets the material and Depth (u) sets how deep the water is. Drag in the view to draw it, or "
             "use Add with these bounds for an exact box. Water materials come from game packages.")
        .open("rebuild.create.show_category", "Water").target("rebuild.editor.panel.place").focus("rebuild.editor.viewport").missing(in_place);
    category(t, "Open Decals", "A decal is an image laid on a surface, such as a sign or a stain.", "Decals",
             "rebuild.create.category.Decals", "rebuild.create.category_decals", "Click Decals.");
    map_step(t, "Place a decal",
             "Choose decal picks the image. Click a surface to place it at the size shown in Size (u), or drag to set the "
             "size. Rotation (deg) turns it. The images come from game packages.")
        .open("rebuild.create.show_category", "Decals").target("rebuild.editor.panel.place").focus("rebuild.editor.viewport").missing(in_place);
    map_step(t, "Vegetation",
             "Vegetation paints the models you pick wherever you drag. Use it for grass, trees and rocks. It is in "
             "Props under Prop tools and presets, and it needs models from a game or a package.")
        .open("rebuild.create.show_tool", "vegetation").target("rebuild.editor.panel.place").focus("rebuild.editor.viewport").missing(in_place);
    map_step(t, "Control the brush",
             "Spacing (u) is the smallest gap between plants, and Density is how many are placed in an area. Scale "
             "sets the smallest and largest random size, so they do not all look the same.")
        .open("rebuild.create.show_tool", "vegetation").target("rebuild.editor.panel.place").missing(in_place);
    map_step(t, "Particles",
             "Particles places effects such as smoke or sparks. Pick an effect, then click in the view. Scale sets its "
             "size. Start active plays it from the start of the map. The effect must be loaded before you build.")
        .open("rebuild.create.show_tool", "particles").target("rebuild.editor.panel.place").focus("rebuild.editor.viewport").missing(in_place);
    map_step(t, "Change an effect",
             "With a placed effect selected, the effect row in Object replaces it and Effect preview plays it. EFCT is "
             "the file type of game effects. You can make your own in ReIgnite.")
        .open("rebuild.create.show_properties", "Object").target("rebuild.editor.panel.properties").missing(in_props);
    map_step(t, "Back to Select", "Leave the brush so that your next click only selects.")
        .target("rebuild.editor.tool.tool.select").action("Click Select.").missing(in_strip)
        .on_state("rebuild.create.tool_select").request("rebuild.create.use_tool", "tool.select");
}

RSR_TUTORIAL("rebuild.create.sky", "rebuild", "Sky", "Set the sky and the distant scenery.")
{
    begin(t);
    category(t, "Open Sky", "The Sky category sets what players see above and far beyond your map.", "Sky", "rebuild.create.category.Sky",
             "rebuild.create.category_sky", "Click Sky.");
    map_step(t, "Ready-made skies",
             "The tiles are the skies of your installed maps. Click one to use that sky in the open map. Undo restores "
             "the old one. Without an installed game, the list says No skies found.")
        .open("rebuild.create.show_category", "Sky").target("rebuild.editor.panel.place").focus("rebuild.editor.viewport").missing(in_place);
    map_step(t, "Add an empty sky",
             "Distant scenery is a small model of the surroundings, seen by a sky camera. The game draws it behind the "
             "map as if it were many times larger. Add empty sky creates that camera and needs no game files.")
        .open("rebuild.create.show_category", "Sky").target("rebuild.editor.panel.place").focus("rebuild.editor.viewport")
        .action("Click Add empty sky.").missing(in_place).on_state("rebuild.create.has_sky").request("rebuild.create.add", "sky");
    map_step(t, "Work inside the sky",
             "Go to sky moves your view to it. Show only the sky hides the rest of the map. Place new models in sky "
             "puts the models you add next into the small scene at the right size.")
        .open("rebuild.create.show_category", "Sky").target("rebuild.editor.panel.place").focus("rebuild.editor.viewport").missing(in_place);
    map_step(t, "Keep a sky",
             "Save as sky stores this sky in your own sky list so other maps can use it. Save writes a file, so click "
             "it only if you want to keep the sky.")
        .open("rebuild.create.show_category", "Sky").target("rebuild.editor.panel.place").missing(in_place);
}

RSR_TUTORIAL("rebuild.create.gameplay", "rebuild", "Triggers, NPCs and ziplines", "Make the map react to players.")
{
    begin(t);
    category(t, "Open Triggers", "A trigger is an invisible volume that reacts when something enters or touches it.", "Triggers",
             "rebuild.create.category.Triggers", "rebuild.create.category_triggers", "Click Triggers.");
    map_step(t, "Draw a trigger",
             "Each tile is a trigger type. Point at a tile to read what it does. Height (u) is how tall new triggers are.")
        .open("rebuild.create.show_category", "Triggers").target("rebuild.editor.panel.place").focus("rebuild.editor.viewport")
        .action("Click a type, then drag on the floor in the view.").missing(in_place).on_state("rebuild.create.entity_added")
        .request("rebuild.create.add", "trigger");
    map_step(t, "Outputs",
             "An output tells another object to do something when an event happens. When is the event, Target is the "
             "object and Action is the command. Delay (s) is the wait before it runs. Pick target lets you click the "
             "object in the view.")
        .open("rebuild.create.show_category", "Triggers").target("rebuild.editor.panel.place").focus("rebuild.editor.viewport").missing(in_place);
    category(t, "Open NPCs",
             "An NPC is a character the game controls. NPCs walk on the NavMesh, a map of the walkable floor that has "
             "its own tutorial.",
             "NPCs", "rebuild.create.category.NPCs", "rebuild.create.category_npcs", "Click NPC nodes (NPCs).");
    map_step(t, "Place an NPC or a point", "Points tell NPCs where to appear, walk or take cover. Press Esc to stop "
                                           "placing.")
        .open("rebuild.create.show_category", "NPCs").target("rebuild.editor.panel.place").focus("rebuild.editor.viewport")
        .action("Click a tile, then click in the view.").missing(in_place).on_state("rebuild.create.entity_added")
        .request("rebuild.create.add", "npc_point");
    category(t, "Open Ziplines", "A zipline is a cable that players can ride.", "Ziplines", "rebuild.create.category.Ziplines",
             "rebuild.create.category_ziplines", "Click Ziplines.");
    map_step(t, "Set both ends",
             "The 1st click sets the start of the cable and the 2nd sets the end. Then drag a round handle to slide an "
             "end, or an arrow to lift it. When both ends are right, click Add zipline.")
        .open("rebuild.create.show_category", "Ziplines").target("rebuild.editor.viewport").focus("rebuild.editor.panel.place")
        .action("Click 2 points in the view, then click Add zipline.").missing(in_view)
        .on_state("rebuild.create.entity_added").request("rebuild.create.add", "zipline");
    map_step(t, "Sag and speed",
             "Sag (u) is how far the cable hangs below a straight line. Speed is how fast players ride. Reverse swaps "
             "the start and the end. Changes to a selected zipline apply at once.")
        .open("rebuild.create.show_category", "Ziplines").target("rebuild.editor.panel.place").missing(in_place);
}

RSR_TUTORIAL("rebuild.create.scripts", "rebuild", "Map scripts", "Attach scripts to the map.")
{
    begin(t);
    map_step(t, "Select nothing",
             "A script is a text file with code that the game runs. The map's own scripts are shown when nothing is "
             "selected.")
        .target("rebuild.editor.viewport").action("Click empty space in the view.").missing(in_view)
        .on_state("rebuild.create.nothing_selected").request("rebuild.create.select", "none");
    map_step(t, "Add a level script",
             "A level script belongs to this map and starts with it. The Add buttons create one for the server, which "
             "runs the game rules, the client, which runs on each player's PC, or both. The script is stored in the "
             "map, so undo removes it.")
        .open("rebuild.create.show_properties", "Object").target("rebuild.editor.panel.properties").action("Click an Add button under Map scripts.")
        .missing(in_props).on_state("rebuild.create.script_added").request("rebuild.create.add", "script");
    map_step(t, "Edit it",
             "Click a script in the list to edit its text. Save script puts the text into the map, and Close leaves "
             "the editor. Nothing is written to disk until you save the map. ReWire teaches you to write scripts.")
        .open("rebuild.create.show_properties", "Object").target("rebuild.editor.panel.properties").missing(in_props);
    map_step(t, "Scripts on 1 entity",
             "With 1 entity selected, the Script section attaches a new or existing script to that entity only. Detach "
             "removes it again.")
        .open("rebuild.create.show_properties", "Object").target("rebuild.editor.panel.properties").missing(in_props);
}

RSR_TUTORIAL("rebuild.create.notes", "rebuild", "Notes", "Leave reminders in the map.")
{
    begin(t);
    map_step(t, "Open Notes", "Notes are reminders for you and your team. They are never part of the built map.")
        .open("rebuild.create.show", "properties").target("rebuild.editor.properties.page.Notes").action("Click Notes.").missing(in_props)
        .on_state("rebuild.create.properties_notes").press("rebuild.editor.properties.page.Notes");
    map_step(t, "The Annotate tool", "With this tool active, clicking in the view creates a note.")
        .target("rebuild.editor.tool.tool.annotate").focus("rebuild.editor.viewport").action("Click Annotate.").missing(in_strip)
        .on_state("rebuild.create.tool_annotate").request("rebuild.create.use_tool", "tool.annotate");
    map_step(t, "Pin a note",
             "Click a surface or an object to pin a note there, or drag to mark an area. With Pin onto objects on, the "
             "note follows its object when the object moves.")
        .target("rebuild.editor.viewport").action("Click something in the view.").missing(in_view)
        .on_state("rebuild.create.note_added").request("rebuild.create.add", "note");
    map_step(t, "Write it", "Type the text, then click outside the box to store it in the map. Saving the map writes "
                            "it to disk.")
        .open("rebuild.create.show_properties", "Notes").target("rebuild.editor.panel.properties").action("Type a note, then click outside the box.")
        .missing(in_props).on_state("rebuild.create.map_edited").request("rebuild.create.change", "note");
    map_step(t, "Finish a note",
             "Turn on Resolved when the job is done. All, Open and Resolved choose which notes are listed. Delete note "
             "removes a note, and undo brings it back.")
        .open("rebuild.create.show_properties", "Notes").target("rebuild.editor.panel.properties").missing(in_props);
    map_step(t, "Back to Select", "Leave the tool so that your next click does not add a note.")
        .target("rebuild.editor.tool.tool.select").action("Click Select.").missing(in_strip)
        .on_state("rebuild.create.tool_select").request("rebuild.create.use_tool", "tool.select");
}

RSR_TUTORIAL("rebuild.create.assets", "rebuild", "Asset status and game assets", "See what is loaded and what is missing.")
{
    begin(t);
    map_step(t, "What is an asset",
             "An asset is a file the map uses, such as a model, a material or an effect. The status in the view shows "
             "whether packages are still loading and how many assets have a problem. Click it for details.")
        .target("rebuild.editor.viewport").missing(in_view);
    map_step(t, "Asset problems",
             "Asset problems in the View menu lists assets the map uses that were not found. Load the package that "
             "holds the asset, or choose another one. A missing asset may stop a build.")
        .target("rebuild.editor.viewport").missing(in_view);
    map_step(t, "Browse the game",
             "This page lists the models and materials of an installed game. Choose game folder tells ReBuild where "
             "the game is, and Detect again searches for it. Without a game, the page says Game files not found.")
        .open("rebuild.create.show_tool", "game_assets").target("rebuild.editor.panel.place").missing(in_place);
    map_step(t, "Use a game asset",
             "Load from game makes the chosen asset ready to use. Use on brushes applies a material to the selected "
             "brushes. Copies, Direction and Spacing place a row of models.")
        .open("rebuild.create.show_tool", "game_assets").target("rebuild.editor.panel.place").missing(in_place);
}

// ---------------------------------------------------------------------------------------------------- building
RSR_TUTORIAL("rebuild.build.navmesh", "rebuild", "NavMesh", "Define where NPCs can walk.")
{
    begin(t);
    category(t, "Open NavMesh", "The NavMesh is a map of the floor that NPCs can walk on. You need it only if the map "
                                "has NPCs.",
             "NavMesh", "rebuild.create.category.NavMesh", "rebuild.create.category_navmesh", "Click NavMesh.");
    map_step(t, "NPC sizes", "Each tile is a body size. Pick the sizes that your NPCs have. Generating more sizes "
                             "takes longer.")
        .open("rebuild.create.show_category", "NavMesh").target("rebuild.editor.panel.place").missing(in_place);
    map_step(t, "Preview it", "Generate calculates the NavMesh so that you can look at it. This is a preview and does "
                              "not change your map.")
        .open("rebuild.create.show_category", "NavMesh").target("kit.button.Generate").action("Click Generate and wait.")
        .missing("Generate is under the NPC sizes. Pick at least 1 size.").on_state("rebuild.build.navmesh_ready");
    map_step(t, "Look at it",
             "Show in viewport draws the walkable floor over the map. The line above it counts the separate areas. "
             "NPCs cannot get from one area to another without a jump or a ladder.")
        .open("rebuild.create.show_category", "NavMesh").target("rebuild.editor.panel.place").focus("rebuild.editor.viewport").missing(in_place);
    map_step(t, "Place it in the map",
             "The preview is not in your map yet. With Include in build on, the build creates the NavMesh for the "
             "finished map. Generate turns this option on for you.")
        .open("rebuild.create.show_category", "NavMesh").target("rebuild.editor.panel.place").missing(in_place);
}

RSR_TUTORIAL("rebuild.build.map", "rebuild", "Build a map", "Turn your work into a file the game can load.")
{
    begin(t);
    map_step(t, "What building does",
             "Building turns the open map into a BSP, the map file the game loads. The map you edit is not changed. A map "
             "needs at least a floor and an info_player_start.")
        .target("rebuild.editor.viewport").missing(in_view);
    map_step(t, "The Build panel",
             "This panel holds everything for building. For this tutorial, the output is set to the tutorial "
             "workspace. Your own build settings return when the tutorial ends.")
        .open("rebuild.build.use_example_output", "map").target("rebuild.build.panel").missing(in_build);
    map_step(t, "Map name", "The game loads the map by this name. It must start with mp_ and is not the title players "
                            "see.")
        .open("rebuild.build.use_example_output", "map").target("rebuild.build.name").missing(in_build);
    map_step(t, "Output",
             "This is the folder the build writes to. If you choose none, the folder of your saved map is used. Every "
             "build makes a new folder inside it, so older builds are never replaced.")
        .open("rebuild.build.use_example_output", "map").target("rebuild.build.output").missing(in_build);
    map_step(t, "Target",
             "Map makes only the map files. Game mod also makes a mod, a folder that a game with mod support can load.")
        .open("rebuild.build.use_example_output", "map").target("kit.segmented.target").action("Choose Map.").missing(in_build)
        .on_state("rebuild.build.target_map").request("rebuild.build.set", "map");
    map_step(t, "Lighting",
             "Unlit is fast and good for testing. Baked calculates light and shadow and stores them in the map, which "
             "gives the finished look but takes longer.")
        .open("rebuild.build.use_example_output", "map").target("kit.segmented.lighting").action("Choose Unlit for this 1st build.")
        .missing(in_build).on_state("rebuild.build.lighting_unlit").request("rebuild.build.set", "unlit");
    map_step(t, "Build it",
             "Clicking the button starts the build, which writes a new folder with the map files into the tutorial "
             "workspace. If something is missing, the reason appears under the button.")
        .open("rebuild.build.use_example_output", "map").target("kit.button.Build map").focus("rebuild.build.panel")
        .action("Click Build map.").missing(in_build).on_state("rebuild.build.started");
    map_step(t, "What the stages mean",
             "This line shows the current stage. ReBuild checks the map, takes a copy, turns shapes into game surfaces "
             "and adds props, objects and light. Finally it checks the file and saves it. Cancel stops the build.")
        .open("rebuild.create.show", "build").target("rebuild.build.panel").action("Wait for the build to end.").missing(in_build)
        .on_state("rebuild.build.idle");
    map_step(t, "Read the result",
             "Map ready means the build worked, and Open folder shows the files. If it failed, the list names each "
             "problem. Click the object of a problem to jump to it, and open How to fix for help.")
        .open("rebuild.create.show", "build").target("rebuild.build.panel").missing(in_build);
    map_step(t, "Details and advanced options",
             "Details is the full log. The advanced options limit how many CPU threads and how much memory a build uses. "
             "Pack used assets puts the models and materials of the map into its own package.")
        .open("rebuild.create.show", "build").target("rebuild.build.panel").missing(in_build);
}

RSR_TUTORIAL("rebuild.build.mod", "rebuild", "Build a mod", "Make a folder that the game can install.")
{
    begin(t);
    map_step(t, "Choose Game mod", "This mod is a folder that adds your map to the game. The output is the tutorial "
                                   "workspace again.")
        .open("rebuild.build.use_example_output", "map").target("kit.segmented.target").action("Choose Game mod.").missing(in_build)
        .on_state("rebuild.build.target_mod").request("rebuild.build.set", "mod");
    map_step(t, "Mod settings",
             "Open Mod to set the Name, Author, Description and Version. Pack map files puts the map into the mod's "
             "archives. Extra packages adds package files you choose.")
        .open("rebuild.build.use_example_output", "mod").target("rebuild.build.panel").missing(in_build);
    map_step(t, "Build it",
             "Clicking the button builds the map and then makes the mod from it, both in the tutorial workspace. "
             "Nothing is installed into a game.")
        .open("rebuild.build.use_example_output", "mod").target("kit.button.Build mod").focus("rebuild.build.panel")
        .action("Click Build mod.").missing(in_build).on_state("rebuild.build.started");
    map_step(t, "Wait for both steps", "Step 1 builds the map and step 2 makes the mod. Cancel stops the build.")
        .open("rebuild.create.show", "build").target("rebuild.build.panel").action("Wait for the build to end.").missing(in_build)
        .on_state("rebuild.build.idle");
    map_step(t, "Check the result", "Map and mod ready means both steps worked. Open folder shows the files.")
        .open("rebuild.create.show", "build").target("rebuild.build.panel").missing(in_build);
}

RSR_TUTORIAL("rebuild.build.test", "rebuild", "Live test", "Play your map in the game.")
{
    begin(t);
    map_step(t, "Open Test", "Test builds a mod, installs it and starts the game on your map. This needs an installed game.")
        .open("rebuild.build.use_example_output", "mod").target("rebuild.build.panel").action("Click Test.").missing(in_build)
        .on_state("rebuild.build.tab_test").request("rebuild.build.show_tab", "Test");
    map_step(t, "Game and Mods",
             "Game is the folder that holds the game program. Mods is where the mod is installed. The line Mod goes to "
             "shows the exact folder, so read it before you test.")
        .open("rebuild.build.show_tab", "Test").target("rebuild.build.panel").missing(in_build);
    map_step(t, "Program and Launch options",
             "Program is the file that starts the game. In Launch options, {map} is replaced by the name of your map.")
        .open("rebuild.build.show_tab", "Test").target("rebuild.build.panel").missing(in_build);
    map_step(t, "Test in game",
             "This button writes the mod into the folder named above and starts the game. That changes your game "
             "install, so the tutorial never clicks it for you. Click it only if you want that, or continue with Next.")
        .open("rebuild.build.show_tab", "Test").target("kit.button.Test in game").missing(in_build);
    map_step(t, "What happens",
             "Test builds the mod, installs it, then waits for the game to load the map. If a step fails, the message "
             "says why. Choose the game folder means that the Game row is empty.")
        .open("rebuild.build.show_tab", "Test").target("rebuild.build.panel").missing(in_build);
    map_step(t, "The whole loop",
             "Change the map, test it and repeat. Use Unlit while you work, because it is fast, and Baked for the "
             "finished map.")
        .open("rebuild.build.show_tab", "Build").target("rebuild.build.panel").missing(in_build);
}

RSR_TUTORIAL_LESSON("rebuild.create.example_open", "Open the example map")
{
    t.step("Open the example map",
           "This is a small room made for the tutorials. It is separate from your own maps, so you can change anything "
           "in it.")
        .action("Click Do it for me, or choose Open map... in the File menu and pick the file below.")
        .path("rebuild/tutorial_room.map")
        .on_state("rebuild.create.example_open")
        .request("rebuild.load_example", "rebuild/tutorial_room.map");
}
} // namespace
