// Project tutorials. Contract: research/tutorials/API.md. Ids and request handlers: project_tutorial and
// project_tutorial_graph in modules/Project/universal_project.cpp. project.example.open sets the open project aside with its graph,
// view and undo steps, opens the example from the tutorial workspace, and puts the open project back at the end.
#include "formats/atlas.hpp"
#include "foundation/core.hpp"
#include "foundation/ui_tutorial.hpp"
#include <fstream>

namespace
{
namespace fs = std::filesystem;
constexpr const char *kCanvas = "Click \"Graph\" at the top of Project. Then press F with the pointer over the graph.";
constexpr const char *kInspector = "Click a node in the graph. Its details appear in the panel at the right of Project.";
constexpr const char *kLeft = "This is in the panel at the left of Project.";
constexpr const char *kTop = "This is in the row at the top of Project.";
constexpr const char *kBatch = "Click \"Batch workflow\" in the icons of the right panel in Project.";

/* ---------------------------------------------------------------- the example project */
/* 4 pictures and 2 atlases that RUT makes from them. */
bool save_example(const fs::path &out, const void *data, std::size_t size, std::string &error)
{
    std::ofstream file(out, std::ios::binary | std::ios::trunc);
    file.write(static_cast<const char *>(data), std::streamsize(size));
    file.close();
    if (!file)
        error = "the example file could not be written";
    return bool(file);
}
rsr::AtlasResult example_atlas(const fs::path &project, std::initializer_list<const char *> pictures)
{
    std::vector<fs::path> files;
    for (auto *name : pictures)
        files.push_back(project / name);
    return rsr::create_atlas(rsr::load_atlas_images(files));
}
bool save_atlas(const fs::path &out, const rsr::AtlasResult &atlas, const char *name, std::string &error)
{
    if (out.extension() == ".dds")
    {
        const auto dds = rsr::atlas_dds(atlas.width, atlas.height, atlas.rgba, atlas.options.srgb);
        return save_example(out, dds.data(), dds.size(), error);
    }
    const auto text = rsr::atlas_metadata(atlas, name);
    return save_example(out, text.data(), text.size(), error);
}
bool make_icons(const fs::path &out, std::string &error)
{
    return save_atlas(out, example_atlas(out.parent_path().parent_path(), {"icon_key.png", "icon_star.png"}), "icons",
                      error);
}
bool make_badges(const fs::path &out, std::string &error)
{
    return save_atlas(out, example_atlas(out.parent_path().parent_path(), {"icon_shield.png", "icon_star.png"}),
                      "badges", error);
}
bool make_project(const fs::path &out, std::string &error)
{
    const auto folder = fs::absolute(out.parent_path());
    std::string assets, jobs;
    const auto asset = [&](const char *id, const char *relative, const char *kind, const char *producer,
                           const char *inputs, const char *status, bool edited) {
        const auto path = folder / relative;
        const auto data = rsr::read_file(path);
        const auto now = rsr::sha256_hex(data);
        /* An outside edit shows as a hash that differs from the recorded one. */
        const auto recorded = edited ? rsr::sha256_hex(std::span(data).first(data.size() / 2)) : now;
        assets += std::string(assets.empty() ? "" : ",") + "{\"id\":\"" + id + "\",\"name\":\"" +
                  rsr::path_text(path.filename()) + "\",\"kind\":\"" + kind + "\",\"status\":\"" + status +
                  "\",\"path\":\"" + rsr::path_text(path) + "\",\"producer\":" +
                  (producer ? std::string("\"") + producer + "\"" : std::string("null")) + ",\"inputs\":[" + inputs +
                  "],\"sha256\":\"" + recorded + "\",\"observedSha256\":\"" + now +
                  "\",\"size\":" + std::to_string(data.size()) +
                  ",\"bindings\":[{\"tool\":\"atlas\",\"page\":10,\"field\":\"input\",\"action\":\"add\"}]}";
    };
    const auto job = [&](const char *id, const char *name, const char *first, const char *second, const char *inputs,
                         const char *outputs, const char *started) {
        jobs += std::string(jobs.empty() ? "" : ",") + "{\"id\":\"" + id +
                "\",\"module\":\"atlas\",\"action\":\"export\",\"status\":\"passed\",\"inputs\":[" + inputs +
                "],\"outputs\":[" + outputs + "],\"argv\":[\"atlas\",\"" + rsr::path_text(folder / first) + "\",\"" +
                rsr::path_text(folder / second) + "\",\"--out\",\"" + rsr::path_text(folder / name) +
                "\",\"--name\",\"" + name + "\"],\"startedUtc\":\"" + started + "\"}";
    };
    asset("key", "icon_key.png", "image", nullptr, "", "ready", false);
    asset("star", "icon_star.png", "image", nullptr, "", "ready", false);
    asset("shield", "icon_shield.png", "image", nullptr, "", "stale", true);
    asset("heart", "icon_heart.png", "image", nullptr, "", "ready", false);
    asset("icons-dds", "icons/icons.dds", "texture", "icons", "\"key\",\"star\"", "ready", false);
    asset("icons-json", "icons/icons.atlas.json", "atlas", "icons", "\"key\",\"star\"", "ready", false);
    asset("badges-dds", "badges/badges.dds", "texture", "badges", "\"shield\",\"star\"", "stale", false);
    asset("badges-json", "badges/badges.atlas.json", "atlas", "badges", "\"shield\",\"star\"", "stale", false);
    job("icons", "icons", "icon_key.png", "icon_star.png", "\"key\",\"star\"", "\"icons-dds\",\"icons-json\"",
        "2026-12-13T09:12:00+00:00");
    job("badges", "badges", "icon_shield.png", "icon_star.png", "\"shield\",\"star\"",
        "\"badges-dds\",\"badges-json\"", "2026-12-13T09:40:00+00:00");
    const auto text =
        "{\"schema\":\"resource-project-v1\",\"artifacts\":[" + assets + "],\"jobs\":[" + jobs + "]}\n";
    return save_example(out, text.data(), text.size(), error);
}
} // namespace

RSR_TUTORIAL_EXAMPLE("project/icons/icons.dds", make_icons);
RSR_TUTORIAL_EXAMPLE("project/icons/icons.atlas.json", make_icons);
RSR_TUTORIAL_EXAMPLE("project/badges/badges.dds", make_badges);
RSR_TUTORIAL_EXAMPLE("project/badges/badges.atlas.json", make_badges);
RSR_TUTORIAL_EXAMPLE("project/example.resource-project.json", make_project);

RSR_TUTORIAL_LESSON("project.example.open", "Open the example project")
{
    t.step("Wait for the running job",
           "This tutorial uses an example project, which can only open when no job is running. Wait until the job is "
           "done, then press Next.")
        .open("project.example.load")
        .target("project.canvas")
        .missing(kCanvas);
}

RSR_TUTORIAL("project.start", "project", "Start here: your first project",
             "Read a project, move a node, disconnect a wire, connect it again and undo.")
{
    t.examples("project").unsaved("project.unsaved");

    t.step("What a project is",
           "A project keeps track of your files and what you did with them. If a file changes, Project shows which "
           "results must be made again. This is an example project. Your own project comes back when the tutorial ends.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.frame", "")
        .target("project.canvas")
        .missing(kCanvas);

    t.step("A file is a node",
           "Each box is a node. This node is a picture file, icon_key.png. A file in a project is also called an asset.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.node.a:key")
        .missing(kCanvas);

    t.step("A tool is a node too",
           "This node is a tool job. The Sheets tool read the pictures at its left and combined them into 1 bigger "
           "picture.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.node.j:icons")
        .focus("project.node.a:key")
        .focus("project.node.a:star")
        .missing(kCanvas);

    t.step("Results are at the right",
           "The files a tool made are at its right, so you read the graph from left to right.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.node.a:icons-dds")
        .focus("project.node.j:icons")
        .focus("project.node.a:icons-json")
        .missing(kCanvas);

    t.step("Move a node",
           "You can move nodes wherever you like. This only changes the layout of the graph, not your files.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.node.a:key")
        .focus("project.canvas")
        .action("Drag the icon_key.png node to another place, then release the mouse button.")
        .missing(kCanvas)
        .on_state("project.moved")
        .request("project.move", "a:key");

    t.step("Disconnect a wire",
           "The line between 2 nodes is a wire. It shows which file the tool reads. To disconnect it, drag its end off "
           "the tool.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.node.j:icons")
        .focus("project.canvas")
        .focus("project.node.a:key")
        .action("Drag the end of the icon_key.png wire off the Sheets node and release it over an empty place.")
        .missing(kCanvas)
        .on_state("project.wire.cut")
        .request("project.disconnect", "a:key>j:icons");

    t.step("What changed",
           "The job now says \"Wires changed\". Nothing was run and no file was changed. The new wires are used the "
           "next time you run the job.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.node.j:icons")
        .missing(kCanvas);

    t.step("Connect it again",
           "The dot at the right of a file node is its output port. Drag from it to a tool to connect them.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.output.a:key")
        .focus("project.canvas")
        .focus("project.node.a:key")
        .focus("project.node.j:icons")
        .action("Drag from the dot at the right of icon_key.png to the Sheets node.")
        .missing(kCanvas)
        .on_state("project.wire.connected")
        .request("project.connect", "a:key>j:icons");

    t.step("Undo",
           "Each move and each wire change is 1 undo step. Ctrl+Z works while the pointer is over the graph.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.canvas")
        .action("Put the pointer over the graph and press Ctrl+Z.")
        .missing(kCanvas)
        .on_state("project.undone")
        .request("project.undo");

    t.step("Look at a file",
           "The panel at the right shows the details of the node you click.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.node.a:star")
        .focus("project.canvas")
        .focus("kit.proptab.project-props.Node")
        .action("Click the icon_star.png node.")
        .missing(kCanvas)
        .on_state("project.asset.star")
        .request("project.select", "a:star");

    t.step("Run what is out of date",
           "This button runs the jobs whose results are out of date, also called \"stale\". You do not need to press "
           "it now, because this is only an example.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("kit.header.primary")
        .missing(kTop);

    t.step("Done",
           "You know the main parts of Project. The next tutorials cover each part in more detail.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.canvas")
        .missing(kCanvas);
}

RSR_TUTORIAL("project.graph", "project", "Move around the graph",
             "Pan, zoom, select, frame and group nodes.")
{
    t.examples("project").unsaved("project.unsaved");

    t.step("Pan",
           "Drag an empty place to move the whole graph. Dragging with the middle mouse button does the same, even "
           "over a node.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.frame", "")
        .target("project.canvas")
        .action("Drag an empty place of the graph, then press Next.")
        .missing(kCanvas);

    t.step("Zoom",
           "Turn the mouse wheel to zoom in and out.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.canvas")
        .action("Turn the mouse wheel over the graph, then press Next.")
        .missing(kCanvas);

    t.step("See everything again",
           "F or Home brings all nodes back into view. This button does the same.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("kit.icon_button.frame")
        .focus("project.canvas")
        .action("Click the frame button.")
        .missing(kCanvas)
        .on_click()
        .request("project.frame");

    t.step("Select a node",
           "Click a node to select it. Its wires stand out and its details appear at the right.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.node.j:icons")
        .focus("project.canvas")
        .action("Click this Sheets node.")
        .missing(kCanvas)
        .on_state("project.job.selected")
        .request("project.select", "j:icons");

    t.step("Select more nodes",
           "Hold Shift or Ctrl and click to add a node to the selection or remove it. Hold Shift or Ctrl and drag over "
           "an empty place to select nodes with a box. Ctrl+A selects all. Selected nodes move together.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.canvas")
        .action("Try it, then press Next.")
        .missing(kCanvas);

    t.step("Show only 1 node",
           "Double-click a node to show only that node and what belongs to it. In a large project this is easier to read.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.node.a:key")
        .focus("project.canvas")
        .action("Double-click the icon_key.png node.")
        .missing(kCanvas)
        .on_state("project.focused");

    t.step("Go back to all nodes",
           "F shows all nodes again.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.canvas")
        .action("Put the pointer over the graph and press F. Then press Next.")
        .missing(kCanvas)
        .request("project.frame");

    t.step("Group a workflow",
           "A workflow is a set of nodes joined by wires. Tab draws a frame around each workflow, or removes the frames.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.canvas")
        .action("Put the pointer over the graph, press Tab, then press Next.")
        .missing(kCanvas);

    t.step("Menus",
           "Right-click to open a menu. On a node it has \"Focus selection\" and \"Automatic position\". On an empty "
           "place it has \"Frame all\", \"Show every node\" and \"Arrange automatically\".")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.canvas")
        .action("Right-click a node, then an empty place. Press Next when you are done.")
        .missing(kCanvas);

    t.step("The Node menu",
           "The \"Node\" menu at the top also has many of these actions, such as \"Undo\", \"Redo\" and \"Frame all\".")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("kit.header_menu.Node")
        .action("Click \"Node\".")
        .missing(kTop)
        .on_click()
        .press("kit.header_menu.Node");
}

RSR_TUTORIAL("project.wires", "project", "Connect and disconnect",
             "Add a file to a job, replace a file and learn which wires are fixed.")
{
    t.examples("project").unsaved("project.unsaved");

    t.step("An unused file",
           "No wire leaves icon_heart.png. It is in the project, but no job reads it.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.frame", "")
        .target("project.node.a:heart")
        .missing(kCanvas);

    t.step("Add it to a job",
           "A tool that reads a list of files can take another one. While you drag, nodes that cannot take the wire "
           "are dimmed.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.output.a:heart")
        .focus("project.canvas")
        .focus("project.node.a:heart")
        .focus("project.node.j:icons")
        .action("Drag from the dot at the right of icon_heart.png to the Sheets node that made icons.dds.")
        .missing(kCanvas)
        .on_state("project.wire.connected")
        .request("project.connect", "a:heart>j:icons");

    t.step("Select a wire",
           "You can also disconnect a wire with the keyboard. First select the wire.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.canvas")
        .action("Click the wire from icon_heart.png to the Sheets node.")
        .missing(kCanvas)
        .on_state("project.wire.selected");

    t.step("Delete the wire",
           "Press Delete to disconnect the selected wire. This removes only the wire, never the file.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.canvas")
        .action("Keep the pointer over the graph and press Delete.")
        .missing(kCanvas)
        .on_state("project.wire.cut")
        .request("project.disconnect", "a:heart>j:icons");

    t.step("Replace a file",
           "If you drop a wire on an input that already has one, the new file replaces the old file as that input.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.node.j:icons")
        .focus("project.canvas")
        .focus("project.node.a:heart")
        .focus("project.node.a:key")
        .action("Drag from icon_heart.png to the end of the icon_key.png wire. Then press Next.")
        .missing(kCanvas);

    t.step("Drop on an empty place",
           "If you release a new wire over an empty place, a search list opens. There you choose what to connect it to.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.canvas")
        .action("Drag from the dot of icon_heart.png to an empty place. Press Escape to close the list, then press "
                "Next.")
        .missing(kCanvas);

    t.step("Fixed wires",
           "Some wires cannot be moved. They are thinner and end in a small bar. The Sheets tool writes to a folder "
           "and picks the file names itself, so its output wires are fixed. Point at a wire to read why.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.node.a:icons-dds")
        .focus("project.canvas")
        .focus("project.node.j:icons")
        .missing(kCanvas);

    t.step("Output wires",
           "Some tools write to a file that you name. You can drag the output wire of such a tool to another file that "
           "was made by a tool. A file that no tool made cannot be overwritten this way.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.canvas")
        .missing(kCanvas);

    t.step("Files that name other files",
           "Some files hold the name of another file, for example a material that names its texture. If you move such "
           "a wire, RUT edits that file, so do this only when you want the file to change. Undo restores it.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.canvas")
        .missing(kCanvas);

    t.step("Undo and redo",
           "Ctrl+Z undoes a change. Ctrl+Shift+Z or Ctrl+Y redoes it.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.canvas")
        .action("Put the pointer over the graph and press Ctrl+Z.")
        .missing(kCanvas)
        .on_state("project.undone")
        .request("project.undo");

    t.step("Restore the original wires",
           "Right-click a tool node and choose \"Restore recorded wires\". The job then has the wires it had when it "
           "ran.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.node.j:icons")
        .focus("project.canvas")
        .missing(kCanvas);
}

RSR_TUTORIAL("project.views", "project", "Graph, Cards and Table",
             "See the same files in 3 ways and find a file by name.")
{
    t.examples("project").unsaved("project.unsaved");

    t.step("3 views",
           "This switch changes how the project is shown. The files stay the same.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .target("kit.segmented.view")
        .missing(kTop);

    t.step("Cards",
           "Cards shows only the files, not the tools. Textures have a small picture.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("kit.segment.view.Cards")
        .action("Click \"Cards\".")
        .missing(kTop)
        .on_click()
        .press("kit.segment.view.Cards");

    t.step("Find a file",
           "Type part of a name to see only the files that match.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Cards")
        .target("kit.search.##filter")
        .action("Type icon in the field.")
        .missing("Click \"Cards\" at the top of Project.")
        .on_edit()
        .type("kit.search.##filter", "icon");

    t.step("Clear the filter",
           "Empty the field to see all files again.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Cards")
        .target("kit.search.##filter")
        .action("Delete the text in the field.")
        .missing("Click \"Cards\" at the top of Project.")
        .on_edit()
        .type("kit.search.##filter", "");

    t.step("From a card to the graph",
           "Click a card to select the file. Double-click it to show that file in the graph.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("kit.segmented.view")
        .missing(kTop);

    t.step("Table",
           "Table shows 1 file per row, with \"Asset\", \"Type\", \"Status\" and \"Inputs\". \"Inputs\" is the "
           "number of files it was made from.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("kit.segment.view.Table")
        .action("Click \"Table\".")
        .missing(kTop)
        .on_click()
        .press("kit.segment.view.Table");

    t.step("Search the table",
           "The same field works in the table. Double-click a row to show the file in the graph.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Table")
        .target("kit.search.##filter")
        .missing("Click \"Table\" at the top of Project.");

    t.step("Back to the graph",
           "The graph shows how files and tools are connected.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("kit.segment.view.Graph")
        .action("Click \"Graph\".")
        .missing(kTop)
        .on_click()
        .press("kit.segment.view.Graph");
}

RSR_TUTORIAL("project.inspector", "project", "Details of a node",
             "Use the Node, History and Verification tabs.")
{
    t.examples("project").unsaved("project.unsaved");

    t.step("A tool job",
           "For a job, the panel shows the action, the status, the start time, and the inputs and outputs.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.tab", "Node")
        .open("project.select", "j:icons")
        .target("kit.proptab.project-props.Node")
        .focus("project.node.j:icons")
        .missing(kInspector);

    t.step("Run node",
           "\"Run node\" runs this job again. It writes real files, so the tutorial does not press it.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.tab", "Node")
        .open("project.select", "j:icons")
        .target("kit.button.Run node")
        .missing(kInspector);

    t.step("Run downstream",
           "Downstream means everything that follows from this node. This button runs the job and then each job that "
           "uses its results.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.tab", "Node")
        .open("project.select", "j:icons")
        .target("kit.button.Run downstream")
        .missing(kInspector);

    t.step("Copy command",
           "Every job runs as a command. This button copies that command, so you can use it in a terminal.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.tab", "Node")
        .open("project.select", "j:icons")
        .target("kit.button.Copy command")
        .missing(kInspector);

    t.step("A file",
           "For a file, the panel shows a preview, the status and the nodes that depend on it.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.tab", "Node")
        .open("project.select", "a:icons-dds")
        .target("kit.proptab.project-props.Node")
        .focus("project.node.a:icons-dds")
        .missing(kInspector);

    t.step("Send to",
           "\"Send to\" opens the file in another module. RUT checks the file first. The buttons work only when the "
           "status is Ready.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.tab", "Node")
        .open("project.select", "a:icons-dds")
        .target("kit.section.Send to")
        .missing(kInspector);

    t.step("File verification",
           "RUT stores a SHA-256 for each file. This is a code calculated from the contents of the file. If the "
           "contents change, the code changes too.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.tab", "Node")
        .open("project.select", "a:icons-dds")
        .target("kit.section.File verification")
        .missing(kInspector);

    t.step("Depends on and Used by",
           "\"Depends on\" lists what this file was made from. \"Used by\" lists what was made from it.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.tab", "Node")
        .open("project.select", "a:icons-dds")
        .target("kit.section.Depends on")
        .missing(kInspector);

    t.step("The History tab",
           "History lists the jobs that belong to the file. Click a job to open it. \"All jobs\" lists every job in "
           "the project.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.select", "a:icons-dds")
        .target("kit.proptab.project-props.History")
        .action("Click the History tab.")
        .missing(kInspector)
        .on_click()
        .press("kit.proptab.project-props.History");

    t.step("The Verification tab",
           "Verification shows the recorded SHA-256 code of the file and its current one. If they differ, the file has "
           "changed.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("kit.proptab.project-props.Verification")
        .action("Click the Verification tab.")
        .missing(kInspector)
        .on_click()
        .press("kit.proptab.project-props.Verification");

    t.step("Refresh file status",
           "This button checks all files again. Use it after you change files outside RUT.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.select", "a:icons-dds")
        .open("project.tab", "Verification")
        .target("kit.button.Refresh file status")
        .missing(kInspector);
}

RSR_TUTORIAL("project.status", "project", "What is out of date",
             "Find changed files and decide what to run again.")
{
    t.examples("project").unsaved("project.unsaved");

    t.step("Status colours",
           "Each node has a status. The row above the graph explains the colours: Ready, Edited, Needs rerun, Running "
           "and Failed.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.frame", "")
        .target("project.canvas")
        .missing(kCanvas);

    t.step("An edited file",
           "This picture has changed since the project recorded it. RUT calls this \"Edited outside RUT\".")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.node.a:shield")
        .missing(kCanvas);

    t.step("What that means for results",
           "badges.dds was made from the old picture, so it says \"Needs rerun\".")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.node.a:badges-dds")
        .focus("project.node.a:shield")
        .focus("project.node.j:badges")
        .missing(kCanvas);

    t.step("A result that is up to date",
           "icons.dds does not use the edited picture, so it stays Ready. You only rerun what is needed.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.node.a:icons-dds")
        .missing(kCanvas);

    t.step("Compare",
           "\"Compare\" opens the Verification tab. There you see that the recorded code and the current code differ.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.tab", "Node")
        .open("project.select", "a:shield")
        .target("kit.button.Compare")
        .focus("project.node.a:shield")
        .action("Click \"Compare\".")
        .missing(kInspector)
        .on_click();

    t.step("Accept revision",
           "If you want to keep the edit, \"Accept revision\" records the file as it is now. If the edit was a "
           "mistake, put the old file back and refresh the status.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.tab", "Node")
        .open("project.select", "a:shield")
        .target("kit.button.Accept revision")
        .missing(kInspector);

    t.step("Run stale jobs",
           "The button at the top counts the jobs that are out of date. It asks before it runs them. This tutorial "
           "does not press it.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("kit.header.primary")
        .missing(kTop);

    t.step("Run downstream",
           "Shift+R with the pointer over the graph runs the selected node and everything after it. The Node menu has "
           "this action too.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("kit.header_menu.Node")
        .missing(kTop);

    t.step("Failed jobs",
           "A job that did not finish correctly has the status Failed. Select it to read its details, fix the cause, "
           "then use \"Run node\".")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.frame", "")
        .target("project.canvas")
        .missing(kCanvas);
}

RSR_TUTORIAL("project.add", "project", "Your own project",
             "Create a project, bring in files and add tools.")
{
    t.examples("project").unsaved("project.unsaved");

    t.step("The Project menu",
           "\"New project...\" creates a project file. \"Open project...\" opens an existing project. \"Refresh file "
           "status\" checks all files.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.view", "Graph")
        .open("project.frame", "")
        .target("kit.header_menu.Project")
        .action("Click \"Project\".")
        .missing(kTop)
        .on_click()
        .press("kit.header_menu.Project");

    t.step("A project fills itself",
           "You do not have to add each file by hand. When you use a tool in another module, its job is recorded in "
           "the open project.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.canvas")
        .missing(kCanvas);

    t.step("The Add menu",
           "\"Import assets...\" adds files. \"Import folder...\" adds a whole folder. This menu also lists the tools.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("kit.header_menu.Add")
        .action("Click \"Add\".")
        .missing(kTop)
        .on_click()
        .press("kit.header_menu.Add");

    t.step("Drop files",
           "You can also drag files from Windows Explorer and drop them on Project.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.drop")
        .missing(kLeft);

    t.step("Add node",
           "This list shows the tools you can use. Click a tool to open its module. Do the work there, and the job "
           "appears in the graph.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.add.Sheets")
        .focus("kit.search.##add-search")
        .missing(kLeft);

    t.step("Search the list",
           "Type part of a name to find a tool.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("kit.search.##add-search")
        .action("Type sheets in the field.")
        .missing(kLeft)
        .on_edit()
        .type("kit.search.##add-search", "sheets");

    t.step("Clear the search",
           "Empty the field to see all tools again.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("kit.search.##add-search")
        .action("Delete the text in the field.")
        .missing(kLeft)
        .on_edit()
        .type("kit.search.##add-search", "");

    t.step("Search from the graph",
           "This button, or Shift+A with the pointer over the graph, puts the text cursor in the search field at the "
           "left.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("kit.icon_button.add")
        .focus("project.canvas")
        .missing(kCanvas);

    t.step("Jobs",
           "Jobs lists what was run. Click a job to select it in the graph.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.job.badges")
        .action("Click this job.")
        .missing(kLeft)
        .on_click()
        .press("project.job.badges");

    t.step("When a project is empty",
           "An empty project shows \"Start a project\" with the buttons \"Import assets\", \"Import folder\" and "
           "\"Open project\". Begin with \"Import assets\".")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.canvas")
        .missing(kCanvas);
}

RSR_TUTORIAL("project.workflow", "project", "Batch workflow",
             "Run the same steps on many files.")
{
    t.examples("project").unsaved("project.unsaved");

    t.step("What it is for",
           "A batch workflow sends many files through the same tools. You set it up here and run it as 1 job.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("kit.proptab.project-props.Batch workflow")
        .action("Click the Batch workflow tab.")
        .missing(kBatch)
        .on_click()
        .press("kit.proptab.project-props.Batch workflow");

    t.step("Choose the files",
           "\"Choose source files...\" picks files. The button below it picks a whole folder. The example files are "
           "already filled in.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.workflow.example", "")
        .target("project.workflow.files")
        .missing(kBatch);

    t.step("Sources",
           "Each line is the path of 1 file or folder. You can type or paste paths here.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.workflow.example", "")
        .target("project.workflow.sources")
        .missing(kBatch);

    t.step("Steps",
           "These are the tools to run, in order, separated by commas. With auto, RUT chooses the steps for your files.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.workflow.example", "")
        .target("project.workflow.steps")
        .missing(kBatch);

    t.step("Output folder",
           "The results go to this folder. Use a new folder for each batch. In this example it is a tutorial folder.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.workflow.example", "")
        .target("project.workflow.output")
        .missing(kBatch);

    t.step("Parallel workers",
           "This is how many jobs may run at the same time. With auto, RUT chooses the number.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.workflow.example", "")
        .target("project.workflow.workers")
        .missing(kBatch);

    t.step("Prepare workflow",
           "This writes a workflow file next to the project file. It is only a plan, so nothing is converted yet.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.workflow.example", "")
        .target("project.workflow.prepare")
        .missing(kBatch);

    t.step("Open workflow",
           "\"Open workflow...\" opens a plan you made earlier.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.workflow.example", "")
        .target("project.workflow.open")
        .missing(kBatch);

    t.step("Run the plan",
           "When a plan is open, \"Run workflow\" appears below it. It writes the results. \"Stage options and "
           "routing\" lets you edit the plan first. While it runs, \"Cancel workflow\" stops it.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .open("project.workflow.example", "")
        .target("project.workflow.open")
        .missing(kBatch);

    t.step("Changed wires",
           "A workflow uses the wires you changed in the graph. It cannot use a moved output wire, because it "
           "always writes to its own new folder.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("project.canvas")
        .missing(kCanvas);

    t.step("The Workflow menu",
           "The \"Workflow\" menu has the same actions.")
        .open("project.example.load")
        .need("project.example.open", "Wait until the running job is done. The example project can open after that.")
        .target("kit.header_menu.Workflow")
        .action("Click \"Workflow\".")
        .missing(kTop)
        .on_click()
        .press("kit.header_menu.Workflow");
}
