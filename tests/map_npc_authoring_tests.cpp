#include "formats/map_bsp.hpp"
#include "formats/map_npc_authoring.hpp"
#include "formats/map_scripts.hpp"
#include "formats/rb_ai_navigation.hpp"
#include "foundation/squirrel_compile.hpp"
#include <limits>
#include <stdexcept>
namespace rsr::map
{
namespace
{
void npc_need(bool ok, const char *why)
{
    if (!ok)
        throw std::runtime_error(why);
}
// A map with spawners, or with a server script that could place some, gets the functions that trigger them.
void spawner_functions_test()
{
    using Fields = std::vector<std::pair<std::string, std::string>>;
    const auto script = [](const std::vector<Fields> &entities, bool level_script, const std::vector<Brush> &brushes = {}) {
        Document doc;
        for (const auto &fields : entities)
        {
            Entity e;
            e.id = doc.entities.size() + 1;
            for (const auto &[key, value] : fields)
                e.set_property(key, value);
            doc.entities.push_back(e);
        }
        if (!brushes.empty())
            doc.entities.front().brushes = brushes;
        if (level_script)
            doc.scripts.push_back(map_scripts::level_template("SERVER"));
        std::string text;
        for (const auto &file : map_scripts::compile(doc, "mp_spawners", nullptr))
            if (file.path.ends_with("mp_spawners_resource.gnut"))
                text = file.text;
        for (const auto &found : rewire::check_structure(text, "mp_spawners_resource.gnut"))
            throw std::runtime_error("The spawner script is not valid: line " + std::to_string(found.line) + " " + found.message);
        return text;
    };
    const auto count = [](const std::string &text, std::string_view part) {
        std::size_t n = 0;
        for (auto at = text.find(part); at != text.npos; at = text.find(part, at + part.size()))
            ++n;
        return n;
    };
    const Fields world{{"classname", "worldspawn"}};
    const auto spawner = [](const char *cls, const char *now) {
        Fields fields{{"classname", "spawner"}, {"spawnclass", cls}, {"script_name", "wave"}, {"origin", "64 0 0"}};
        if (*now)
            fields.emplace_back("rb_spawn_now", now);
        return fields;
    };
    constexpr std::string_view start = "void function ResourceSpawners_Work(", at_start = "GetByKey( \"rb_spawn_now\", \"1\" )";
    const auto waiting = script({world, spawner("npc_soldier", ""), spawner("npc_soldier", ""), spawner("npc_prowler", "")}, false);
    npc_need(count(waiting, start) == 1, "A map with spawners has no functions to trigger them");
    npc_need(count(waiting, at_start) == 0, "Spawners that wait are spawned at map start");
    npc_need(count(waiting, "classes.append( \"npc_soldier\" )") == 1 && count(waiting, "classes.append( \"npc_prowler\" )") == 1,
             "The classes of the spawners are not listed once each");
    npc_need(waiting.find("global struct ResourceSpawnRun") < waiting.find(start), "A global declaration comes after a function");
    npc_need(count(waiting, "    ResourceSpawners_Precache( \"npc_soldier\" )") == 1, "The models of a placed spawner are not made ready once");
    auto chosen = spawner("npc_dummie", "");
    chosen.emplace_back("leveled_aisettings", "npc_dummie_combat");
    const auto keyed = script({world, chosen}, false);
    npc_need(count(keyed, "    ResourceSpawners_Precache( \"npc_dummie_combat\" )") == 1 && count(keyed, "ResourceSpawners_Precache( \"npc_dummie\" )") == 0,
             "The chosen AI settings of a spawner are not the ones made ready");
    npc_need(count(waiting, "a.GetEntIndex()") == 1 && waiting.find("a.GetEntIndex()") < waiting.find("GetEntArrayByClass_Expensive"),
             "Placed points without an entity index are sorted by it");
    // The spawner at 64 0 0: a floor below it and a pillar beside it say nothing, a pillar around it and a roof do.
    const auto walled = script({world, spawner("npc_soldier", "")}, false,
                               {make_box(101, {-512, -512, -16}, {512, 512, 0}), make_box(102, {32, -32, 0}, {96, 32, 384}),
                                make_box(103, {128, -32, 0}, {192, 32, 384}), make_box(104, {-512, -512, 400}, {512, 512, 416})});
    npc_need(count(walled, "    ResourceSpawners_AddSolid( <64.000, 0.000, 0.000>, ") == 2 &&
                 count(walled, "<64.000, 0.000, 0.000>, 0.000, 384.000 )") == 1 && count(walled, "<64.000, 0.000, 0.000>, 400.000, 416.000 )") == 1,
             "The brushes around a spawner are not told to its script");
    const auto now = script({world, spawner("npc_soldier", "1"), spawner("npc_soldier", "1"), spawner("npc_soldier", "")}, false);
    npc_need(count(now, at_start) == 1, "Spawners set to spawn at map start are not triggered once");
    npc_need(count(script({world}, true), start) == 1, "A map with a server script has no spawner functions");
    npc_need(count(script({world}, false), start) == 0, "A map without NPCs or scripts has spawner functions");
}
// A squad attacks the named NPC or point's place, else its objective, and is alert before it is sent to cover.
void squad_orders_test()
{
    const auto script = [](const char *attack_target) {
        Document doc;
        const auto add = [&](std::vector<std::pair<std::string, std::string>> fields) {
            Entity e;
            e.id = doc.entities.size() + 1;
            for (const auto &[key, value] : fields)
                e.set_property(key, value);
            doc.entities.push_back(e);
        };
        add({{"classname", "worldspawn"}});
        add({{"classname", "rb_npc_area"}, {"targetname", "area"}, {"origin", "0 0 0"}, {"mins", "-512 -512 -16"}, {"maxs", "512 512 128"}});
        add({{"classname", "npc_soldier"}, {"targetname", "member"}, {"squadname", "squad"}, {"origin", "0 0 0"}});
        add({{"classname", "info_move_target"}, {"targetname", "place"}, {"origin", "300 40 8"}});
        add({{"classname", "rb_npc_squad_cycle"}, {"squadname", "squad"}, {"area", "area"}, {"origin", "16 24 0"},
             {"stages", "cover attack"}, {"stage_time", "5"}, {"attack_target", attack_target}});
        std::string text;
        for (const auto &file : map_scripts::compile(doc, "mp_squad_orders", nullptr))
            text += file.text;
        return text;
    };
    const auto point = script("place"), objective = script("");
    npc_need(point.find("squad.attackPoint = <300") != point.npos, "Squad attack ignored its named point");
    npc_need(objective.find("squad.attackPoint = <16") != objective.npos, "Squad attack without a target missed the objective");
    const auto cover = point.find("case \"cover\":"), next = point.find("case \"spread\":", cover);
    const auto alert = point.find("ResourceNpc_Alert( npc )", cover), order = point.find("ResourceNpc_Order(", cover);
    npc_need(cover != point.npos && alert < order && order < next, "Squad members are sent to cover before they are alert");
}
// "Cannot die" covers every NPC class that uses it, placed or spawned, and wandering needs an area to stay in.
void npc_protection_and_wander_test()
{
    const auto script = [](const char *wander_area) {
        Document doc;
        const auto add = [&](std::vector<std::pair<std::string, std::string>> fields) {
            Entity e;
            e.id = doc.entities.size() + 1;
            for (const auto &[key, value] : fields)
                e.set_property(key, value);
            doc.entities.push_back(e);
        };
        add({{"classname", "worldspawn"}});
        add({{"classname", "rb_npc_area"}, {"targetname", "area"}, {"origin", "0 0 0"}, {"mins", "-512 -512 -16"}, {"maxs", "512 512 128"}});
        add({{"classname", "npc_dummie"}, {"targetname", "walker"}, {"origin", "0 0 0"}, {"script_buddha", "1"},
             {"rb_npc_wander", "1"}, {"rb_npc_area", wander_area}});
        add({{"classname", "npc_spectre"}, {"origin", "64 0 0"}, {"script_buddha", "1"}});
        add({{"classname", "spawner"}, {"spawnclass", "npc_prowler"}, {"origin", "128 0 0"}, {"script_buddha", "1"}});
        add({{"classname", "npc_soldier"}, {"origin", "192 0 0"}});
        std::string text;
        for (const auto &file : map_scripts::compile(doc, "mp_npc_options", nullptr))
            text += file.text;
        return text;
    };
    const auto text = script("area");
    const auto kept = [&](const std::string &cls) {
        return text.find("AddDamageFinalCallback( \"" + cls + "\", ResourceNpc_KeepAlive )") != text.npos;
    };
    npc_need(kept("npc_dummie") && kept("npc_spectre") && kept("npc_prowler"), "An NPC that cannot die is not kept alive");
    npc_need(!kept("npc_soldier"), "An NPC class without the option is kept alive");
    npc_need(text.find("options.wander = true") != text.npos, "The wander option did not reach the map script");
    bool refused = false;
    try
    {
        script("");
    }
    catch (const std::exception &)
    {
        refused = true;
    }
    npc_need(refused, "An NPC wanders without an area to stay in");
}
}
void test_map_npc_authoring()
{
    std::string error;
    squad_orders_test();
    spawner_functions_test();
    npc_protection_and_wander_test();
    NpcPointDraft draft;
    std::size_t graph_sources = 0;
    for (const auto &p : npc_point_catalog())
    {
        auto d = draft;
        d.classname = p.classname;
        if (d.classname == "spawner")
            d.fields = {{"spawnclass", "npc_soldier"}};
        if (d.classname == "info_node_link")
            d.fields = {{"startnode", "0"}, {"endnode", "1"}};
        if (d.classname == "traverse")
            d.fields = {{"traverseType", "0"}};
        if (d.classname == "rb_nav_exclusion")
            d.fields = {{"mins", "-64 -64 -64"}, {"maxs", "64 64 64"}};
        if (d.classname == "rb_nav_jump")
            d.fields = {{"end", "128 0 0"}};
        if (d.classname == "rb_npc_area")
            d.fields = {{"mins", "-64 -64 -64"}, {"maxs", "64 64 64"}};
        if (d.classname == "rb_npc_squad_cycle")
            d.fields = {{"squadname", "squad"}, {"stages", "patrol cover relax"}, {"stage_time", "5"}};
        Entity out;
        npc_need(npc_point_placement_readiness(d, error) && encode_npc_point(d, 2, out, error), error.c_str());
        npc_need(out.property("classname") == p.classname || out.property("editorclass") == p.classname,
                 "NPC profile lost its runtime or editor class");
        if (p.readiness == NpcPointReadiness::RequiresAiGraph)
            ++graph_sources;
    }
    npc_need(graph_sources >= 10, "Missing graph authoring profiles");
    for (const char *type : {"info_node_cover_stand", "info_node_cover_crouch", "info_node_cover_vantage"})
    {
        auto d = draft;
        d.classname = type;
        Entity out;
        npc_need(encode_npc_point(d, 42, out, error) && out.properties.size() == 4 &&
                     out.property("allowdiversionradius").empty(),
                 "Manual cover inherited assault-only fields");
        Document doc;
        doc.entities.push_back(out);
        NpcPointDraft copy;
        npc_need(inspect_npc_point(doc, 42, copy, error) && copy.classname == type,
                 "Manual cover typed roundtrip failed");
        d.script_name = "cover";
        npc_need(encode_npc_point(d, 42, out, error) && out.property("script_name") == "cover",
                 "Missing manual cover script name");
    }
    Editor editor;
    const auto start = editor.revision();
    ObjectId created = 999;
    npc_need(!place_npc_point(editor, draft, start + 1, created, error) && created == 999 && !editor.can_undo(),
             "Stale NPC placement mutated state");
    npc_need(place_npc_point(editor, draft, start, created, error) && created != 999, error.c_str());
    const auto placed = editor.revision();
    bsp::Container image;
    std::vector<bsp::EntitySidecar> companions;
    auto emitted = bsp::emit_entities(editor.document(), image, companions, error);
    npc_need(emitted, error.c_str());
    bool script_point = false;
    for (const auto &part : companions)
        if (part.suffix == "_script.ent")
            script_point =
                std::string(part.bytes.begin(), part.bytes.end()).find("assault_assaultpoint") != std::string::npos;
    npc_need(script_point &&
                 std::string(image.lumps[0].bytes.begin(), image.lumps[0].bytes.end()).find("assault_assaultpoint") ==
                     std::string::npos,
             "Goal point did not use native script partition");
    auto graph_required = editor.document();
    graph_required.entities.back().set_property("classname", "info_node_cover_stand");
    auto previous_entities = image.lumps[0].bytes;
    auto old_count = companions.size();
    npc_need(!bsp::emit_entities(graph_required, image, companions, error) &&
                 image.lumps[0].bytes == previous_entities && companions.size() == old_count,
             "Unbaked cover point bypassed compile readiness or modified output");
    NpcPointDraft read;
    npc_need(inspect_npc_point(editor.document(), created, read, error) && read.targetname == draft.targetname &&
                 read.arrival_tolerance == 16,
             "Goal-point typed readback failed");
    Entity a, b;
    npc_need(encode_npc_point(draft, created, a, error) && encode_npc_point(read, created, b, error) &&
                 a.properties == b.properties,
             "NPC point failed field roundtrip");
    ObjectId unchanged = 777;
    npc_need(!place_npc_point(editor, draft, placed, unchanged, error) && unchanged == 777 &&
                 editor.revision() == placed,
             "Duplicate goal targetname changed document");
    auto case_name = draft;
    case_name.targetname = "ASSAULT_GOAL";
    npc_need(!place_npc_point(editor, case_name, placed, unchanged, error),
             "Case-variant duplicate goal targetname was admitted");
    npc_need(!edit_npc_point(editor, created, draft, placed, error) && error.empty() && editor.revision() == placed,
             "No-op NPC edit created history");
    auto changed = draft;
    changed.arrival_tolerance = 48;
    changed.face_angles = true;
    npc_need(!edit_npc_point(editor, created, changed, start, error) && editor.revision() == placed,
             "Stale NPC update changed document");
    npc_need(edit_npc_point(editor, created, changed, placed, error), error.c_str());
    npc_need(editor.undo() && inspect_npc_point(editor.document(), created, read, error) &&
                 read.arrival_tolerance == 16,
             "NPC update was not one undo step");
    npc_need(editor.undo() && !editor.can_undo() && !inspect_npc_point(editor.document(), created, read, error),
             "NPC placement was not one undo step");
    npc_need(editor.redo() && editor.redo() && inspect_npc_point(editor.document(), created, read, error) &&
                 read.face_angles,
             "NPC redo failed");
    auto invalid = draft;
    invalid.origin.x = std::numeric_limits<double>::quiet_NaN();
    npc_need(!validate_npc_point_draft(invalid, error), "Nonfinite NPC point was admitted");
    invalid = draft;
    invalid.targetname = "bad/name";
    npc_need(!validate_npc_point_draft(invalid, error), "Invalid goal identifier was admitted");
    auto unknown = editor.document();
    unknown.entities.back().set_property("unknown_ai_key", "preserve");
    npc_need(editor.apply_document(std::move(unknown), error), error.c_str());
    const auto before = editor.revision();
    npc_need(inspect_npc_point(editor.document(), created, read, error), error.c_str());
    read.arrival_tolerance = 24;
    npc_need(edit_npc_point(editor, created, read, before, error) &&
                 editor.document().entities.back().property("unknown_ai_key") == "preserve",
             "Typed NPC edit silently dropped unsupported fields");

    // An NPC alone asks for a NavMesh; an NPC area adds its 4 walls to the bake.
    Document npcs;
    npcs.entities.push_back({npcs.next_id++, {{"classname", "worldspawn"}}, {}});
    npcs.entities.push_back({npcs.next_id++, {{"classname", "npc_marvin"}, {"origin", "0 0 0"}}, {}});
    NavMeshOptions bake;
    bool graph = false;
    npc_need(collect_ai_navigation(npcs, bake, graph, error), error.c_str());
    npc_need(!bake.required_by.empty() && bake.exclusions.empty(), "An NPC did not ask for a NavMesh");
    NpcPointDraft area;
    area.classname = "rb_npc_area";
    area.targetname = "area";
    area.fields = {{"mins", "-256 -256 -16"}, {"maxs", "256 256 128"}};
    Entity box;
    npc_need(encode_npc_point(area, npcs.next_id++, box, error), error.c_str());
    npcs.entities.push_back(box);
    npc_need(collect_ai_navigation(npcs, bake, graph, error) && bake.exclusions.size() == 4,
             "An NPC area did not wall off the NavMesh");
}
}
