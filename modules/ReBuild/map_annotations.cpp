// Editor-only map annotations (developer comments). See rsr/map_annotations.hpp.
#include "formats/map_annotations.hpp"
#include "rapidjson/document.h"
#include "rapidjson/stringbuffer.h"
#include "rapidjson/writer.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <set>
#include <unordered_set>

namespace rsr::map
{
namespace
{
constexpr std::size_t npos = ~std::size_t(0);
bool finite_vec(Vec3 v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
void grow(Vec3 &low, Vec3 &high, Vec3 p)
{
    low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
    high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
}
constexpr double inf = std::numeric_limits<double>::infinity();
// Bounds of a brush from its face polygons (the plane points of a face need not lie on the brush).
bool brush_bounds(const Brush &brush, Vec3 &low, Vec3 &high)
{
    std::vector<FacePolygon> faces;
    std::string error;
    bool any = false;
    if (polygons(brush, faces, error))
        for (const auto &face : faces)
            for (const auto &v : face.vertices)
            {
                grow(low, high, v);
                any = true;
            }
    if (!any)
        for (const auto &face : brush.faces)
            for (const auto &p : face.points)
            {
                grow(low, high, p);
                any = true;
            }
    return any;
}
std::string entity_label(const Entity &e)
{
    auto name = e.property("classname");
    if (name.empty())
        name = "Entity";
    if (const auto target = e.property("targetname"); !target.empty())
        name += " " + target;
    return name;
}
// Index in the current container of a post-removal index of an inverse patch (`removed` ascending, current indices).
std::size_t current_index(const std::vector<std::size_t> &removed, std::size_t post_removal)
{
    std::size_t c = post_removal;
    for (const auto r : removed)
    {
        if (r > c)
            break;
        ++c;
    }
    return c;
}
void write_vec(rapidjson::Writer<rapidjson::StringBuffer> &w, Vec3 v)
{
    w.StartArray();
    w.Double(v.x);
    w.Double(v.y);
    w.Double(v.z);
    w.EndArray();
}
bool read_vec(const rapidjson::Value &value, Vec3 &v)
{
    if (!value.IsArray() || value.Size() != 3)
        return false;
    for (const auto &n : value.GetArray())
        if (!n.IsNumber())
            return false;
    v = {value[0].GetDouble(), value[1].GetDouble(), value[2].GetDouble()};
    return finite_vec(v);
}
}

std::size_t annotation_bytes(const std::vector<Annotation> &notes)
{
    std::size_t bytes = notes.capacity() * sizeof(Annotation);
    for (const auto &n : notes)
        bytes += n.text.capacity();
    return bytes;
}
bool validate_annotations(const std::vector<Annotation> &notes, std::string &error)
{
    std::unordered_set<std::uint64_t> ids;
    ids.reserve(notes.size());
    for (const auto &n : notes)
    {
        if (!n.id || !ids.insert(n.id).second)
        {
            error = "Note IDs must be non-zero and unique";
            return false;
        }
        if (!finite_vec(n.position) || !finite_vec(n.offset) || !finite_vec(n.extent) || n.extent.x < 0 ||
            n.extent.y < 0 || n.extent.z < 0)
        {
            error = "Note position or area is not a finite size";
            return false;
        }
        if (n.text.find('\0') != std::string::npos)
        {
            error = "Note text contains a NUL character";
            return false;
        }
        if (n.detached && n.target)
        {
            error = "A detached note cannot have an object";
            return false;
        }
    }
    error.clear();
    return true;
}
std::uint64_t next_annotation_id(const std::vector<Annotation> &notes)
{
    std::uint64_t high = 0;
    for (const auto &n : notes)
        high = std::max(high, n.id);
    return high + 1;
}
bool annotation_is_area(const Annotation &note)
{
    return note.extent.x > 0 || note.extent.y > 0 || note.extent.z > 0;
}
std::string annotation_title(const Annotation &note)
{
    const auto begin = note.text.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos)
        return {};
    const auto end = note.text.find_first_of("\r\n", begin);
    auto line = note.text.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
    while (!line.empty() && (line.back() == ' ' || line.back() == '\t'))
        line.pop_back();
    return line;
}
bool annotation_matches(const Annotation &note, std::string_view query)
{
    if (query.empty())
        return true;
    const auto lower = [](char c) {
        return char(std::tolower(static_cast<unsigned char>(c)));
    };
    const auto it = std::search(note.text.begin(), note.text.end(), query.begin(), query.end(),
                                [&](char a, char b) { return lower(a) == lower(b); });
    return it != note.text.end();
}

bool object_anchor(const Entity &entity, Vec3 &anchor)
{
    if (!entity.property("origin").empty() || entity.brushes.empty())
    {
        anchor = entity.origin();
        return finite_vec(anchor);
    }
    Vec3 low{inf, inf, inf}, high{-inf, -inf, -inf};
    bool any = false;
    for (const auto &b : entity.brushes)
        any |= brush_bounds(b, low, high);
    if (!any)
        return false;
    anchor = (low + high) * .5;
    return finite_vec(anchor);
}
bool object_anchor(const Brush &brush, Vec3 &anchor)
{
    Vec3 low{inf, inf, inf}, high{-inf, -inf, -inf};
    if (!brush_bounds(brush, low, high))
        return false;
    anchor = (low + high) * .5;
    return finite_vec(anchor);
}
bool object_anchor(const TerrainMesh &mesh, Vec3 &anchor)
{
    if (mesh.vertices.empty())
        return false;
    Vec3 low{inf, inf, inf}, high{-inf, -inf, -inf};
    for (const auto &v : mesh.vertices)
        grow(low, high, {v.position.x, v.position.y, v.position.z});
    anchor = (low + high) * .5;
    return finite_vec(anchor);
}
bool annotation_target_allowed(const Document &document, ObjectId id)
{
    if (!id)
        return false;
    for (const auto &e : document.entities)
    {
        if (e.id == id)
            return e.property("classname") != "worldspawn";
        for (const auto &b : e.brushes)
            if (b.id == id)
                return true;
    }
    for (const auto &t : document.terrains)
        if (t.id == id)
            return true;
    return false;
}

std::size_t detach_unknown_annotation_targets(Document &document)
{
    std::unordered_set<ObjectId> targets;
    for (const auto &n : document.annotations)
        if (n.target)
            targets.insert(n.target);
    if (targets.empty())
        return 0;
    std::unordered_set<ObjectId> found;
    for (const auto &e : document.entities)
    {
        if (targets.contains(e.id) && e.property("classname") != "worldspawn")
            found.insert(e.id);
        for (const auto &b : e.brushes)
            if (targets.contains(b.id))
                found.insert(b.id);
    }
    for (const auto &t : document.terrains)
        if (targets.contains(t.id))
            found.insert(t.id);
    std::size_t changed = 0;
    for (auto &n : document.annotations)
        if (n.target && !found.contains(n.target))
        {
            n.target = 0;
            n.offset = {};
            n.detached = true;
            ++changed;
        }
    return changed;
}
bool detach_lost_annotation_targets(std::vector<Annotation> &notes, const Document &now,
                                    const detail::HistoryPatch<Entity> &old_entities,
                                    const detail::HistoryPatch<TerrainMesh> &old_terrains)
{
    std::unordered_set<ObjectId> targets;
    for (const auto &n : notes)
        if (n.target)
            targets.insert(n.target);
    if (targets.empty() || (old_entities.empty() && old_terrains.empty()))
        return false;
    // Targets among the prior values of the changed objects, with the anchor they had.
    std::unordered_map<ObjectId, Vec3> gone;
    const auto consider_entity = [&](const Entity &e) {
        Vec3 a{};
        if (targets.contains(e.id) && object_anchor(e, a))
            gone.emplace(e.id, a);
        for (const auto &b : e.brushes)
            if (targets.contains(b.id) && object_anchor(b, a))
                gone.emplace(b.id, a);
    };
    for (const auto &item : old_entities.insert)
        consider_entity(item.second);
    for (const auto &item : old_entities.modify)
        consider_entity(item.second);
    for (const auto &item : old_terrains.insert)
        if (Vec3 a{}; targets.contains(item.second.id) && object_anchor(item.second, a))
            gone.emplace(item.second.id, a);
    for (const auto &item : old_terrains.modify)
        if (Vec3 a{}; targets.contains(item.second.id) && object_anchor(item.second, a))
            gone.emplace(item.second.id, a);
    if (gone.empty())
        return false;
    // Still present after the edit: only the changed or newly inserted objects can hold them.
    const auto present_in = [&](const Entity &e) {
        gone.erase(e.id);
        for (const auto &b : e.brushes)
        {
            if (gone.empty())
                return;
            gone.erase(b.id);
        }
    };
    for (const auto &item : old_entities.modify)
        if (const auto c = current_index(old_entities.remove, item.first); c < now.entities.size() && !gone.empty())
            present_in(now.entities[c]);
    for (const auto i : old_entities.remove)
        if (i < now.entities.size() && !gone.empty())
            present_in(now.entities[i]);
    for (const auto &item : old_terrains.modify)
        if (const auto c = current_index(old_terrains.remove, item.first); c < now.terrains.size())
            gone.erase(now.terrains[c].id);
    for (const auto i : old_terrains.remove)
        if (i < now.terrains.size())
            gone.erase(now.terrains[i].id);
    if (gone.empty())
        return false;
    bool changed = false;
    for (auto &n : notes)
        if (const auto it = gone.find(n.target); n.target && it != gone.end())
        {
            n.position = it->second + n.offset;
            n.offset = {};
            n.target = 0;
            n.detached = true;
            changed = true;
        }
    return changed;
}
std::size_t copy_annotations_to_duplicates(std::vector<Annotation> &notes,
                                           std::span<const std::pair<ObjectId, ObjectId>> copies)
{
    if (copies.empty() || notes.empty())
        return 0;
    std::unordered_multimap<ObjectId, ObjectId> to;
    for (const auto &[from, copy] : copies)
        if (from && copy)
            to.emplace(from, copy);
    auto id = next_annotation_id(notes);
    const auto count = notes.size();
    std::size_t added = 0;
    for (std::size_t i = 0; i < count; ++i)
    {
        if (!notes[i].target)
            continue;
        const auto [begin, end] = to.equal_range(notes[i].target);
        for (auto it = begin; it != end; ++it)
        {
            auto copy = notes[i];
            copy.id = id++;
            copy.target = it->second;
            notes.push_back(std::move(copy));
            ++added;
        }
    }
    return added;
}

void write_annotations_json(const std::vector<Annotation> &notes, std::string &out)
{
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> w(buffer);
    w.StartArray();
    for (const auto &n : notes)
    {
        w.StartObject();
        w.Key("id");
        w.Uint64(n.id);
        w.Key("text");
        w.String(n.text.data(), rapidjson::SizeType(n.text.size()));
        w.Key("resolved");
        w.Bool(n.resolved);
        w.Key("position");
        write_vec(w, n.position);
        if (n.target)
        {
            w.Key("target");
            w.Uint64(n.target);
            w.Key("offset");
            write_vec(w, n.offset);
        }
        if (annotation_is_area(n))
        {
            w.Key("extent");
            write_vec(w, n.extent);
        }
        if (n.detached)
        {
            w.Key("detached");
            w.Bool(true);
        }
        w.EndObject();
    }
    w.EndArray();
    out.append(buffer.GetString(), buffer.GetSize());
}
bool read_annotations_json(std::string_view array_json, std::vector<Annotation> &notes, std::string &error)
{
    rapidjson::Document doc;
    doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseFullPrecisionFlag>(array_json.data(),
                                                                                           array_json.size());
    if (doc.HasParseError() || !doc.IsArray())
    {
        error = "Project annotations must be an array";
        return false;
    }
    std::vector<Annotation> result;
    result.reserve(doc.Size());
    static const std::set<std::string_view> known{"id",     "text",   "resolved", "position",
                                                  "target", "offset", "extent",   "detached"};
    for (const auto &item : doc.GetArray())
    {
        if (!item.IsObject())
        {
            error = "Project annotation must be an object";
            return false;
        }
        for (auto m = item.MemberBegin(); m != item.MemberEnd(); ++m)
            if (!known.contains({m->name.GetString(), m->name.GetStringLength()}))
            {
                error = "Unsupported project annotation field; refusing lossy load";
                return false;
            }
        Annotation n;
        const auto has = [&](const char *key) {
            return item.HasMember(key);
        };
        if (!has("id") || !item["id"].IsUint64() || !has("text") || !item["text"].IsString() || !has("resolved") ||
            !item["resolved"].IsBool() || !has("position") || !read_vec(item["position"], n.position))
        {
            error = "Invalid project annotation";
            return false;
        }
        n.id = item["id"].GetUint64();
        n.text.assign(item["text"].GetString(), item["text"].GetStringLength());
        n.resolved = item["resolved"].GetBool();
        if (has("target") != has("offset") ||
            (has("target") && (!item["target"].IsUint64() || !item["target"].GetUint64() ||
                               !read_vec(item["offset"], n.offset))) ||
            (has("extent") && !read_vec(item["extent"], n.extent)) || (has("detached") && !item["detached"].IsBool()))
        {
            error = "Invalid project annotation placement";
            return false;
        }
        if (has("target"))
            n.target = item["target"].GetUint64();
        n.detached = has("detached") && item["detached"].GetBool();
        result.push_back(std::move(n));
    }
    if (!validate_annotations(result, error))
        return false;
    notes = std::move(result);
    error.clear();
    return true;
}

bool AnnotationLocator::refresh(const Document &document, ObjectId id, Slot &slot) const
{
    if (slot.terrain != npos)
    {
        if (slot.terrain >= document.terrains.size() || document.terrains[slot.terrain].id != id)
            return false;
        slot.found = object_anchor(document.terrains[slot.terrain], slot.anchor);
        slot.label = "Terrain " + std::to_string(id);
        return true;
    }
    if (slot.entity >= document.entities.size())
        return false;
    const auto &e = document.entities[slot.entity];
    if (slot.brush == npos)
    {
        if (e.id != id)
            return false;
        slot.found = object_anchor(e, slot.anchor);
        slot.label = entity_label(e);
        return true;
    }
    if (slot.brush >= e.brushes.size() || e.brushes[slot.brush].id != id)
        return false;
    slot.found = object_anchor(e.brushes[slot.brush], slot.anchor);
    const auto owner = e.property("classname");
    slot.label = "Brush " + std::to_string(id) + (owner.empty() || owner == "worldspawn" ? "" : " in " + owner);
    return true;
}
void AnnotationLocator::update(const Document &document, std::uint64_t revision)
{
    if (&document == document_ && revision == revision_)
        return;
    document_ = &document;
    revision_ = revision;
    std::unordered_set<ObjectId> targets;
    for (const auto &n : document.annotations)
        if (n.target)
            targets.insert(n.target);
    std::erase_if(slots_, [&](const auto &item) { return !targets.contains(item.first); });
    std::unordered_map<ObjectId, Slot *> missing;
    for (const auto id : targets)
    {
        auto &slot = slots_[id];
        if (!refresh(document, id, slot))
        {
            slot = {};
            missing.emplace(id, &slot);
        }
    }
    if (missing.empty())
        return;
    // One document pass relocates every target whose container position changed.
    std::size_t left = missing.size();
    for (std::size_t ei = 0; ei < document.entities.size() && left; ++ei)
    {
        const auto &e = document.entities[ei];
        if (const auto it = missing.find(e.id); it != missing.end() && it->second->entity == npos)
        {
            it->second->entity = ei;
            --left;
        }
        for (std::size_t bi = 0; bi < e.brushes.size() && left; ++bi)
            if (const auto it = missing.find(e.brushes[bi].id); it != missing.end() && it->second->entity == npos)
            {
                it->second->entity = ei;
                it->second->brush = bi;
                --left;
            }
    }
    for (std::size_t ti = 0; ti < document.terrains.size() && left; ++ti)
        if (const auto it = missing.find(document.terrains[ti].id); it != missing.end() && it->second->entity == npos)
        {
            it->second->terrain = ti;
            --left;
        }
    for (auto &[id, slot] : missing)
        if (!refresh(document, id, *slot))
            *slot = {};
}
Vec3 AnnotationLocator::position(const Annotation &note, bool *found) const
{
    if (found)
        *found = true;
    if (!note.target)
        return note.position;
    if (const auto it = slots_.find(note.target); it != slots_.end() && it->second.found)
        return it->second.anchor + note.offset;
    if (found)
        *found = false;
    return note.position;
}
const std::string &AnnotationLocator::target_label(ObjectId id) const
{
    static const std::string none;
    const auto it = slots_.find(id);
    return it != slots_.end() && it->second.found ? it->second.label : none;
}
bool AnnotationLocator::anchor(const Document &document, ObjectId id, Vec3 &anchor) const
{
    if (const auto it = slots_.find(id); it != slots_.end() && it->second.found && document_ == &document)
    {
        anchor = it->second.anchor;
        return true;
    }
    for (const auto &e : document.entities)
    {
        if (e.id == id)
            return object_anchor(e, anchor);
        for (const auto &b : e.brushes)
            if (b.id == id)
                return object_anchor(b, anchor);
    }
    for (const auto &t : document.terrains)
        if (t.id == id)
            return object_anchor(t, anchor);
    return false;
}
}
