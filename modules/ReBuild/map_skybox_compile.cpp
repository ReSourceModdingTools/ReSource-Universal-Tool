// Original source-to-runtime preparation for native sky static-prop routing.
#include "formats/map_entity_output.hpp"
#include "modules/ReBuild/map_skybox_compile.hpp"
#include "formats/map_static_props.hpp"
#include "formats/map_bsp_job.hpp"
#include "modules/ReBuild/map_cell_box_classifier.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cctype>
#include <set>
#include <string_view>
namespace rsr::map
{
namespace
{
using Warnings = std::vector<std::pair<ObjectId, std::string>>;
std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}
// Engine origin parse (sscanf "%f %f %f"): numeric prefixes, missing components stay 0.
// Returns false when the text has no 3 finite components.
bool origin_of(std::string_view s, Vec3 &p)
{
    double v[3]{};
    std::size_t at = 0;
    for (auto &n : v)
    {
        while (at < s.size() && (s[at] == ' ' || s[at] == '\t'))
            ++at;
        const auto r = std::from_chars(s.data() + at, s.data() + s.size(), n);
        if (r.ec != std::errc{})
            return false;
        at = std::size_t(r.ptr - s.data());
    }
    p = {v[0], v[1], v[2]};
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}
}
bool prepare_projected_sky_static_compile(const Document &source, SkyStaticCompilePlan &output, std::string &error,
                                          std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    error.clear();
    try
    {
        const auto &region = source.projected_sky;
        if (region.objects.empty() && !region.camera)
        {
            output = {};
            return true;
        }
        Warnings staged_warnings;
        auto note = [&](ObjectId id, std::string message) { staged_warnings.emplace_back(id, std::move(message)); };
        SkyStaticCompilePlan staged;
        staged.use_runtime_document = true;
        staged.runtime_document = source;
        staged.runtime_document.projected_sky = {};
        auto finish = [&] {
            output = std::move(staged);
            if (warnings)
                warnings->insert(warnings->end(), staged_warnings.begin(), staged_warnings.end());
            return true;
        };
        // Nothing routable: the map still builds; the region members are ordinary world content.
        auto unrouted = [&](ObjectId id, const std::string &why) {
            note(id, why + "; the projected sky cell is not built and the region members compile as ordinary world "
                           "content at their authored positions");
            staged.enabled = false;
            return finish();
        };
        const std::set<ObjectId> members(region.objects.begin(), region.objects.end());
        if (members.size() != region.objects.size())
            note(region.camera, "Projected sky region lists duplicate object identities; each object is routed once");
        std::vector<ObjectId> cameras;
        for (const auto &e : source.entities)
            if (rb_class_is_s3("sky_camera", e.property("classname")))
                cameras.push_back(e.id);
        ObjectId camera_id{};
        if (region.camera && std::find(cameras.begin(), cameras.end(), region.camera) != cameras.end())
            camera_id = region.camera;
        else if (cameras.size() == 1)
        {
            camera_id = cameras.front();
            note(camera_id, region.camera ? "Projected sky region camera " + std::to_string(region.camera) +
                                                " is not a sky_camera; the map's only sky_camera is used"
                                          : "Projected sky region names no camera; the map's only sky_camera is used");
        }
        else
            return unrouted(region.camera,
                            cameras.empty() ? "Projected sky region has no sky_camera in the map"
                                            : "Projected sky region camera does not name one of the map's " +
                                                  std::to_string(cameras.size()) + " sky_camera entities");
        if (cameras.size() > 1)
            note(camera_id, "Map has " + std::to_string(cameras.size()) + " sky_camera entities; the sky cell is built "
                            "for region camera " + std::to_string(camera_id) +
                            " and the others are emitted as ordinary entities");
        SkyCameraInspection camera;
        std::string why;
        if (!inspect_sky_camera(source, camera, why, &staged_warnings, camera_id))
            return unrouted(camera_id, "Sky camera " + std::to_string(camera_id) + " cannot place the sky cell: " + why);
        // Current renderer route is established for stock sky-cell static props.
        // Opaque brush/terrain miniatures need a separately validated geometry append, so
        // such members stay world content at their authored positions (reported, not refused).
        // Water, trigger and decal stages compose with the sky cell: water maps publish the
        // sky as one more detached cell of their partition, trigger models only extend the
        // model table/entities, and decal meshes stay world-cell render objects.
        std::set<ObjectId> admitted, located;
        for (const auto &e : source.entities)
        {
            if (members.contains(e.id))
            {
                located.insert(e.id);
                const auto cls = lower(e.property("classname"));
                if (cls != "prop_static" || !e.brushes.empty())
                    note(e.id, "Projected sky object " + std::to_string(e.id) + " (" + e.property("classname") +
                                   (e.brushes.empty() ? "" : " with brushes") +
                                   ") is not a point prop_static; native sky routing carries point prop_static "
                                   "models, so it compiles as ordinary world content");
                else
                    admitted.insert(e.id);
            }
            for (const auto &b : e.brushes)
                if (members.contains(b.id) && located.insert(b.id).second)
                    note(b.id, "Projected sky object " + std::to_string(b.id) +
                                   " is brush geometry; native sky routing carries point prop_static models, so it "
                                   "compiles as ordinary world geometry");
        }
        for (const auto &t : source.terrains)
            if (members.contains(t.id) && located.insert(t.id).second)
                note(t.id, "Projected sky object " + std::to_string(t.id) +
                               " is a mesh; native sky routing carries point prop_static models, so it compiles as "
                               "ordinary world geometry");
        for (auto id : members)
            if (!located.contains(id))
                note(id, "Projected sky region references object " + std::to_string(id) +
                             ", which is not in the map; the identity is ignored");
        bsp::StaticPropDictionary props;
        // Prop issues are reported by the caller's own static-prop collection of the runtime document.
        Warnings prop_warnings;
        if (!bsp::collect_static_props(source, props, error, &prop_warnings))
            return false;
        for (auto it = admitted.begin(); it != admitted.end();)
        {
            const auto prop = std::find_if(props.instances.begin(), props.instances.end(),
                                           [&](const auto &p) { return p.entity == *it; });
            if (prop == props.instances.end())
            {
                note(*it, "Projected sky prop " + std::to_string(*it) +
                              " did not resolve to a native static prop (see static-prop warnings); it is not routed "
                              "into the sky cell");
                it = admitted.erase(it);
                continue;
            }
            // Instance collision lives in the collision lumps, independent of the visibility cells.
            if (prop->solid != 0)
                note(*it, "Projected sky prop " + std::to_string(*it) + " has solid " + std::to_string(prop->solid) +
                              "; it keeps its collision inside the sky cell");
            ++it;
        }
        if (admitted.empty())
            return unrouted(camera_id, "Projected sky region has no routable prop_static member");
        staged.enabled = true;
        staged.camera_id = camera.entity_id;
        staged.camera = camera.draft;
        staged.props.assign(admitted.begin(), admitted.end());
        return finish();
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_projected_sky_runtime_entities(const bsp::Container &image, std::span<const bsp::EntitySidecar> sidecars,
                                             std::string &error,
                                             std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    error.clear();
    try
    {
        const auto &cells = image.lumps[0x6b].bytes;
        // Same profile test as validate_authored_candidate: water maps carry the sky as a
        // detached cell of their own partition, proven by the water validator instead.
        if (cells.size() != 16 || cells[12] != 3 || cells[13] != 0 || !image.lumps[0x24].bytes.empty())
            return true;
        std::string text;
        if (!bsp::assemble_candidate_ai_graph_entities(image, sidecars, text, error))
            return false;
        Document entities;
        if (!entity_output::parse_body(text, entities, error))
            return false;
        Warnings staged;
        auto cell_of = [&](Vec3 p, std::uint32_t &cell) {
            return query_cell_box_classifier(image.lumps[1].bytes, image.lumps[0x6a].bytes, p, cell, error);
        };
        // The emitter places the routed camera inside the sky cell; anything else means the
        // emitted partition does not render the sky, so that stays fatal.
        bool camera_in_sky = false;
        std::size_t camera_count = 0;
        for (const auto &entity : entities.entities)
        {
            const auto cls = entity.property("classname");
            if (cls == "worldspawn")
                continue;
            const bool is_camera = rb_class_is_s3("sky_camera", cls);
            camera_count += is_camera;
            auto value = entity.property("origin");
            if (value.empty())
                value = "0 0 0";
            Vec3 p;
            if (!origin_of(value, p))
            {
                staged.emplace_back(entity.id, "Entity " + cls + " has origin '" + value +
                                                   "', which is not 3 finite numbers; its visibility cell is not "
                                                   "checked");
                continue;
            }
            std::uint32_t cell{};
            if (!cell_of(p, cell))
                return false;
            if (is_camera)
                camera_in_sky |= cell == 1;
            else if (cell != 0)
            {
                const auto name = entity.property("targetname");
                staged.emplace_back(entity.id, "Entity " + cls + (name.empty() ? "" : " '" + name + "'") + " at " +
                                                   value +
                                                   " lies inside the projected sky cell; it is emitted there as "
                                                   "authored and renders with the sky region");
            }
        }
        if (!camera_count)
        {
            error = "Emitted projected-sky map has no sky_camera entity";
            return false;
        }
        if (!camera_in_sky)
        {
            error = "Emitted sky camera or world entity belongs to the wrong native visibility cell";
            return false;
        }
        if (warnings)
            warnings->insert(warnings->end(), staged.begin(), staged.end());
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
