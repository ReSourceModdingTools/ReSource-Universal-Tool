#include "modules/ReBuild/map_trigger_placement.hpp"
#include "formats/map_trigger_compile.hpp"
#include <limits>
#include <stdexcept>
namespace rsr::map
{
void test_map_trigger_placement()
{
    auto need = [](bool pass, const std::string &why) {
        if (!pass)
            throw std::runtime_error(why);
    };
    Editor editor;
    TriggerDraft draft;
    draft.minimum = {-64, -64, 0};
    draft.maximum = {64, 64, 128};
    draft.properties = {{"targetname", "typed_volume"}, {"wait", "1"}};
    std::string error;
    need(trigger_draft_compilable(draft, error), error);
    auto before = editor.document();
    const auto next_id = before.next_id;
    ObjectId output = 999;
    need(place_trigger_draft(editor, draft, output, error), error);
    need(output == next_id && editor.document().next_id == next_id + 2 &&
             editor.document().entities.size() == before.entities.size() + 1,
         "Trigger placement did not reserve exact entity/brush IDs");
    const auto &entity = editor.document().entities.back();
    need(entity.brushes.size() == 1 && entity.brushes[0].id == output + 1 &&
             entity.property("classname") == "trigger_multiple" && entity.property("model").empty() &&
             entity.property("*coll0").empty(),
         "Typed placement leaked generated collision keys or lost shape");
    bsp::TriggerCompileInput input;
    need(bsp::collect_trigger_volumes(editor.document(), input, error) && input.volumes.size() == 1,
         "Placed shape does not pass actual compiler contract");
    need(editor.undo() && editor.document().entities.size() == before.entities.size(),
         "Trigger placement is not a single undo edit");
    need(editor.redo() && editor.document().entities.size() == before.entities.size() + 1,
         "Trigger placement redo lost volume");
    {
        Editor linked;
        auto source = draft;
        source.outputs = {{"OnStartTouch", "a,Enable,,0,-1"}, {"OnStartTouch", "b,Disable,,1,1"}};
        ObjectId placed{}, resolved{};
        need(place_trigger_draft(linked, source, placed, error), "Could not place repeated trigger outputs");
        std::string text;
        Document restored;
        need(serialize(linked.document(), text, error) && parse(text, restored, error),
             "Repeated outputs failed map interchange");
        TriggerDraft read;
        need(read_placed_trigger(restored, restored.entities.back().id, read, resolved, error) &&
                 read.outputs == source.outputs,
             "Map round trip lost output order");
        source.outputs.pop_back();
        need(update_placed_trigger(linked, placed, linked.revision(), source, error),
             "Output-only edit reported no change");
    }
    // Read by brush selection, edit dimensions/behavior, preserve identities and
    // face metadata, prove native output and one-step undo/redo.
    ObjectId identity = 999;
    TriggerDraft loaded;
    need(read_placed_trigger(editor.document(), output + 1, loaded, identity, error) && identity == output &&
             loaded.properties == draft.properties,
         "Placed trigger did not resolve from its brush selection");
    const auto placed_id = identity, brush_id = editor.document().entities.back().brushes.front().id,
               allocator = editor.document().next_id;
    auto edit = loaded;
    edit.minimum.x -= 32;
    edit.maximum.z += 64;
    edit.properties["scr_flagSet"] = "map_door_ready";
    auto edit_revision = editor.revision();
    need(update_placed_trigger(editor, placed_id, edit_revision, edit, error), error);
    need(editor.document().next_id == allocator && editor.document().entities.back().id == placed_id &&
             editor.document().entities.back().brushes.front().id == brush_id,
         "Trigger edit replaced persistent identities or allocator");
    need(bsp::collect_trigger_volumes(editor.document(), input, error) && input.volumes.size() == 1 &&
             input.volumes[0].bounds.minimum.x == edit.minimum.x &&
             input.volumes[0].properties.property("scr_flagSet") == "map_door_ready",
         "Edited trigger lost bounds/action in actual native compilation");
    auto after_edit = editor.revision();
    need(!update_placed_trigger(editor, placed_id, edit_revision, loaded, error) && !error.empty() &&
             editor.revision() == after_edit,
         "Stale trigger edit overwrote newer data");
    need(!update_placed_trigger(editor, placed_id, after_edit, edit, error) && error.empty() &&
             editor.revision() == after_edit,
         "No-op trigger edit created history");
    need(editor.undo() && read_placed_trigger(editor.document(), placed_id, loaded, identity, error) &&
             !loaded.properties.contains("scr_flagSet") && loaded.minimum.x == draft.minimum.x,
         "Trigger update is not one undo step");
    need(editor.redo() && read_placed_trigger(editor.document(), placed_id, loaded, identity, error) &&
             loaded.properties.at("scr_flagSet") == "map_door_ready",
         "Trigger edit redo lost action");
    std::vector<TriggerFlagConnection> connections;
    need(inspect_trigger_flag_connections(editor.document(), connections, error) && connections.size() == 1 &&
             connections.front().flag == "map_door_ready" &&
             connections.front().setters == std::vector<ObjectId>{placed_id},
         "Flag-link inspector lost a placed setter");
    TriggerDraft gated;
    need(make_trigger_template("flag-gated-touch", gated, error), error);
    gated.properties["scr_flagTrueAll"] = "map_door_ready";
    ObjectId gated_id{};
    need(place_trigger_draft(editor, gated, gated_id, error) &&
             inspect_trigger_flag_connections(editor.document(), connections, error) && connections.size() == 1 &&
             connections.front().conditions == std::vector<ObjectId>{gated_id},
         "Shared flag producer and condition did not link by exact flag identity");
    auto before_bad = editor.revision();
    edit.properties["model"] = "*99";
    need(!update_placed_trigger(editor, placed_id, before_bad, edit, error) && editor.revision() == before_bad,
         "Invalid placed edit modified map");
    TriggerDraft untouched;
    untouched.label = "preserved";
    identity = 987;
    need(!read_placed_trigger(editor.document(), max_object_id, untouched, identity, error) &&
             untouched.label == "preserved" && identity == 987,
         "Failed trigger read modified outputs");
    auto revision = editor.revision();
    auto invalid = draft;
    invalid.properties["modelindex"] = "1";
    output = 999;
    need(!place_trigger_draft(editor, invalid, output, error) && output == 999 && editor.revision() == revision,
         "Invalid trigger placement changed output ID or document");
    // Any finite box compiles: the stored model origin is the nearest float32 point to the box center.
    auto unrepresentable = draft;
    unrepresentable.maximum.x = 1. / 3.;
    need(trigger_draft_compilable(unrepresentable, error),
         "Trigger readiness rejected a finite box whose center is not exactly float32: " + error);
    auto nonfinite = draft;
    nonfinite.maximum.x = std::numeric_limits<double>::quiet_NaN();
    need(!trigger_draft_compilable(nonfinite, error) && !error.empty(), "Trigger readiness accepted a non-finite box");
    auto exhausted = before;
    exhausted.next_id = max_next_id;
    Editor limited;
    need(limited.load_document(exhausted, error), error);
    output = 999;
    need(!place_trigger_draft(limited, draft, output, error) && output == 999,
         "Exhausted persistent IDs wrapped or changed output");
}
}
