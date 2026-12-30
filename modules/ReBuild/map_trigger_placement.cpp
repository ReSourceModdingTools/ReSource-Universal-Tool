#include "formats/rb_triggers_io.hpp"
// Original typed trigger placement; no game or engine changes.
#include "modules/ReBuild/map_trigger_placement.hpp"
#include "formats/map_entity_io.hpp"
#include "formats/map_trigger_compile.hpp"
#include <stdexcept>
#include <algorithm>
namespace rsr::map
{
namespace
{
Entity typed_entity(const TriggerDraft &draft, ObjectId entity, ObjectId brush)
{
    Entity result;
    result.id = entity;
    result.set_property("classname", draft.classname);
    for (const auto &[key, value] : draft.properties)
        result.set_property(key, value);
    result.properties.insert(result.properties.end(), draft.outputs.begin(), draft.outputs.end());
    result.brushes.push_back(make_box(brush, draft.minimum, draft.maximum, "tools/toolstrigger"));
    return result;
}
}
bool trigger_draft_compilable(const TriggerDraft &draft, std::string &error)
{
    try
    {
        if (!validate_trigger_draft(draft, error))
            return false;
        Document mini;
        Entity world;
        world.id = 1;
        world.set_property("classname", "worldspawn");
        mini.entities.push_back(std::move(world));
        mini.entities.push_back(typed_entity(draft, 2, 3));
        mini.next_id = 4;
        bsp::TriggerCompileInput proof;
        return bsp::collect_trigger_volumes(mini, proof, error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool place_trigger_draft(Editor &editor, const TriggerDraft &input, ObjectId &output, std::string &error)
{
    try
    {
        // A trigger without any key lets nobody in, so an empty draft starts with the values of its class.
        auto draft = input;
        if (draft.properties.empty())
            draft.properties = rb_triggers::trigger_profile().defaults(draft.classname);
        if (!trigger_draft_compilable(draft, error))
            return false;
        const auto &source = editor.document();
        if (!bsp::validate_trigger_staging(source, error))
            return false;
        const auto entity = source.next_id;
        if (!entity || entity > max_object_id - 1)
        {
            error = "Trigger placement requires two available persistent object IDs";
            return false;
        }
        Document next = source;
        next.entities.push_back(typed_entity(draft, entity, entity + 1));
        next.next_id = entity + 2;
        if (!bsp::validate_trigger_staging(next, error))
            return false;
        if (!editor.apply_document(std::move(next), error))
            return false;
        output = entity;
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool read_placed_trigger(const Document &source, ObjectId selected, TriggerDraft &output, ObjectId &identity,
                         std::string &error)
{
    try
    {
        if (!bsp::validate_trigger_staging(source, error))
            return false;
        const Entity *found = nullptr;
        for (const auto &entity : source.entities)
        {
            bool hit = entity.id == selected;
            for (const auto &brush : entity.brushes)
                hit |= brush.id == selected;
            if (hit)
            {
                if (found)
                    throw std::runtime_error("Selected trigger identity is ambiguous");
                found = &entity;
            }
        }
        if (!found || !find_trigger_class(found->property("classname")))
            throw std::runtime_error("Select one supported trigger entity or its box brush");
        Document mini;
        mini.entities.push_back(*found);
        mini.next_id = source.next_id;
        bsp::TriggerCompileInput proof;
        if (!bsp::collect_trigger_volumes(mini, proof, error))
            return false;
        if (proof.volumes.size() + proof.script_volumes.size() != 1)
            throw std::runtime_error("Selected trigger did not resolve to one box");
        const auto &volume = proof.volumes.empty() ? proof.script_volumes.front() : proof.volumes.front();
        TriggerDraft next;
        next.classname = volume.properties.property("classname");
        next.minimum = volume.bounds.minimum;
        next.maximum = volume.bounds.maximum;
        for (const auto &[key, value] : volume.properties.properties)
            if (rb_triggers::output(next.classname, key))
                next.outputs.emplace_back(key, value);
            else if (key != "classname" && !audio_output_key(key))
                next.properties.emplace(key, value);
        next.label = found->property("targetname");
        if (next.label.empty())
            next.label = "Trigger " + std::to_string(found->id);
        if (!validate_trigger_draft(next, error))
            return false;
        output = std::move(next);
        identity = found->id;
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool update_placed_trigger(Editor &editor, ObjectId entity, std::uint64_t revision, const TriggerDraft &draft,
                           std::string &error)
{
    try
    {
        if (editor.revision() != revision)
            throw std::runtime_error(
                "Map changed after loading this trigger. Reload the selected trigger before applying edits.");
        TriggerDraft original;
        ObjectId resolved{};
        if (!read_placed_trigger(editor.document(), entity, original, resolved, error) || resolved != entity)
            return false;
        if (!trigger_draft_compilable(draft, error))
            return false;
        if (original.classname == draft.classname && original.properties == draft.properties &&
            original.outputs == draft.outputs && length(original.minimum - draft.minimum) == 0 &&
            length(original.maximum - draft.maximum) == 0)
        {
            error.clear();
            return false;
        }
        const auto &source = editor.document();
        Document next = source;
        auto found = std::find_if(next.entities.begin(), next.entities.end(),
                                  [&](const auto &item) { return item.id == entity; });
        auto replacement = typed_entity(draft, entity, found->brushes.front().id);
        // Authoring origins are non-transforming hints in this world-space box profile.
        // Preserve admitted zero angles/origin text and face metadata rather than
        // replacing unrelated authored data while adjusting volume dimensions.
        for (const auto &[key, value] : found->properties)
            if (key == "origin" || key == "angles" || audio_output_key(key))
                replacement.properties.emplace_back(key, value);
        for (auto &face : replacement.brushes.front().faces)
        {
            auto normal = normalized(cross(face.points[2] - face.points[0], face.points[1] - face.points[0]));
            for (const auto &prior : found->brushes.front().faces)
            {
                auto prior_normal =
                    normalized(cross(prior.points[2] - prior.points[0], prior.points[1] - prior.points[0]));
                if (dot(normal, prior_normal) > .999999)
                {
                    auto points = face.points;
                    face = prior;
                    face.points = points;
                    break;
                }
            }
        }
        *found = std::move(replacement);
        bsp::TriggerCompileInput proof;
        if (!bsp::collect_trigger_volumes(next, proof, error))
            return false;
        return editor.apply_document(std::move(next), error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
