// Original map project persistence. Existing RapidJSON is already vendored by UT.
#include "formats/map_entity_output.hpp"
#include "formats/map_project_io.hpp"
#include "foundation/map_import_budget.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/map_apex_sky.hpp"
#include "formats/map_annotations.hpp"
#include "formats/map_npc_authoring.hpp"
#include "formats/map_scripts.hpp"
#include "formats/map_requirements.hpp"
#include "formats/map_zipline_gameplay.hpp"
#include "rapidjson/document.h"
#include "rapidjson/writer.h"
#include "rapidjson/stringbuffer.h"
#include <cmath>
#include <set>
#include <stdexcept>
#include <unordered_map>
namespace rsr::map
{
namespace
{
using J = rapidjson::Document;
using V = rapidjson::Value;
using A = J::AllocatorType;
constexpr std::size_t maximum_bytes = map_project_max_bytes;
void require(bool okay, const char *why)
{
    if (!okay)
        throw std::runtime_error(why);
}
void depth_guard(std::string_view input)
{
    unsigned depth = 0;
    bool quoted = false, escaped = false;
    for (char c : input)
    {
        if (quoted)
        {
            if (escaped)
                escaped = false;
            else if (c == '\\')
                escaped = true;
            else if (c == '"')
                quoted = false;
            continue;
        }
        if (c == '"')
            quoted = true;
        else if (c == '{' || c == '[')
        {
            if (++depth > 256)
                throw std::runtime_error("Project JSON nesting exceeds 256 levels");
        }
        else if (c == '}' || c == ']')
        {
            if (!depth)
                throw std::runtime_error("Unbalanced project JSON");
            --depth;
        }
    }
}
void geometry_budget(const Document &input)
{
    require(input.terrains.size() <= MapImportBudgets{}.meshes, "Excessive terrain object count");
    std::size_t vertices = 0, triangles = 0;
    for (const auto &mesh : input.terrains)
    {
        require(mesh.vertices.size() <= MapImportBudgets{}.vertices - vertices &&
                    mesh.triangles.size() <= MapImportBudgets{}.triangles - triangles,
                "Project terrain exceeds geometry budget");
        vertices += mesh.vertices.size();
        triangles += mesh.triangles.size();
    }
}
void keys(const V &value, std::initializer_list<const char *> names, std::initializer_list<const char *> optional = {})
{
    require(value.IsObject(), "Project record must be an object");
    std::set<std::string> seen;
    for (auto member = value.MemberBegin(); member != value.MemberEnd(); ++member)
    {
        std::string key(member->name.GetString(), member->name.GetStringLength());
        require(seen.insert(key).second, "Duplicate project key");
        bool known = false;
        for (auto name : names)
            known |= key == name;
        for (auto name : optional)
            known |= key == name;
        require(known, "Unsupported project field; refusing lossy load");
    }
    for (auto name : names)
        require(value.HasMember(name), "Missing required project field");
}
double number(const V &value)
{
    require(value.IsNumber(), "Expected numeric project coordinate");
    double n = value.GetDouble();
    require(std::isfinite(n), "Nonfinite project coordinate");
    return n;
}
std::string text(const V &value)
{
    require(value.IsString() && value.GetStringLength() <= 4096, "Invalid or excessive project text");
    std::string result(value.GetString(), value.GetStringLength());
    require(result.find('\0') == std::string::npos, "Embedded NUL in project text");
    return result;
}
}
// Streams straight into the output string; no DOM, document copy or reparse.
struct StringOut
{
    typedef char Ch;
    std::string *s;
    void Put(char c) { s->push_back(c); }
    void Flush() {}
};
bool serialize_project(const Document &input, std::string &output, std::string &error, bool editor_annotations)
{
    try
    {
        geometry_budget(input);
        if (!validate_native_document(input, error))
            return false;
        std::string result;
        StringOut stream{&result};
        rapidjson::Writer<StringOut> w(stream);
        auto key = [&](const char *name) {
            w.Key(name);
        };
        auto string = [&](const std::string &s) {
            w.String(s.data(), rapidjson::SizeType(s.size()));
        };
        w.StartObject();
        key("schema");
        w.String("resource-map-project-v1");
        key("target");
        w.String(map_target_profile_id);
        {
            std::string classic;
            if (!serialize_project_brushes(input, classic, error))
                return false;
            require(classic.size() <= maximum_bytes, "Project exceeds host persistence budget");
            result.reserve(classic.size() + classic.size() / 8 + input.entities.size() * 24 + 1024);
            key("brush_map");
            string(classic);
        }
        if (input.apex_sky)
        {
            key("apex_sky");
            string(apex_sky::encode(*input.apex_sky));
        }
        key("next_id");
        w.Uint64(input.next_id);
        {
            std::size_t count = 0;
            bool open = false;
            for (const auto &entity : input.entities)
                for (const auto &brush : entity.brushes)
                    for (std::size_t index = 0; index < brush.faces.size(); ++index)
                    {
                        const auto value = brush.faces[index].gameplay_contents;
                        require(valid_gameplay_contents(value), "Unsupported authored gameplay contents");
                        if (value != GameplayContents::None)
                        {
                            require(count++ < UINT32_MAX, "Excessive face gameplay metadata");
                            if (!open)
                            {
                                key("brush_face_gameplay");
                                w.StartArray();
                                open = true;
                            }
                            w.StartArray();
                            w.Uint64(brush.id);
                            w.Uint(std::uint32_t(index));
                            w.Uint(gameplay_contents_bits(value));
                            w.EndArray();
                        }
                    }
            if (open)
                w.EndArray();
        }
        {
            bool open = false;
            for (const auto &entity : input.entities)
                for (const auto &brush : entity.brushes)
                    for (std::size_t index = 0; index < brush.faces.size(); ++index)
                        if (const auto &value = brush.faces[index].smoothing)
                        {
                            if (!open)
                            {
                                key("brush_face_smoothing");
                                w.StartArray();
                                open = true;
                            }
                            w.StartArray();
                            w.Uint64(brush.id);
                            w.Uint(std::uint32_t(index));
                            w.Uint(*value);
                            w.EndArray();
                        }
            if (open)
                w.EndArray();
        }
        if (input.projected_sky.camera)
        {
            key("projected_sky");
            w.StartObject();
            key("camera");
            w.Uint64(input.projected_sky.camera);
            key("objects");
            w.StartArray();
            for (auto id : input.projected_sky.objects)
                w.Uint64(id);
            w.EndArray();
            w.EndObject();
        }
        if (editor_annotations && !input.annotations.empty())
        {
            std::string notes, why;
            require(validate_annotations(input.annotations, why), why.c_str());
            write_annotations_json(input.annotations, notes);
            key("annotations");
            w.RawValue(notes.data(), notes.size(), rapidjson::kArrayType);
        }
        if (!input.scripts.empty())
        {
            // Project scripts (map_scripts.hpp); always saved so the compile snapshot carries them.
            std::string why;
            require(map_scripts::validate(input.scripts, why), why.c_str());
            key("scripts");
            w.StartArray();
            for (const auto &script : input.scripts)
            {
                w.StartObject();
                key("name");
                string(script.name);
                key("realm");
                string(script.realm);
                key("level");
                w.Bool(script.level);
                key("text");
                string(script.text);
                w.EndObject();
            }
            w.EndArray();
        }
        key("entity_ids");
        w.StartArray();
        for (const auto &entity : input.entities)
            w.Uint64(entity.id);
        w.EndArray();
        key("brush_ids");
        w.StartArray();
        for (const auto &entity : input.entities)
        {
            w.StartArray();
            for (const auto &brush : entity.brushes)
                w.Uint64(brush.id);
            w.EndArray();
        }
        w.EndArray();
        key("terrains");
        w.StartArray();
        for (const auto &mesh : input.terrains)
        {
            w.StartObject();
            key("id");
            w.Uint64(mesh.id);
            if (!mesh.receives_decals)
            {
                key("receives_decals");
                w.Bool(false);
            }
            if (mesh.uv_projection)
            {
                const auto &uv = *mesh.uv_projection;
                key("uv_projection");
                w.StartArray();
                for (double value : {uv.shift_u, uv.shift_v, uv.rotation, uv.scale_u, uv.scale_v})
                    w.Double(value);
                w.EndArray();
            }
            if (mesh.kind == TerrainMeshKind::Decal)
            {
                key("kind");
                w.String("decal");
                if (const auto &d = mesh.decal_source; d.valid)
                {
                    // Projector: hit, normal, width axis, width, height, offset, stretch limit, texture size, tile.
                    key("decal_source");
                    w.StartArray();
                    for (double v : {d.hit.x, d.hit.y, d.hit.z, d.normal.x, d.normal.y, d.normal.z, d.axis.x, d.axis.y,
                                     d.axis.z, d.width, d.height, d.surface_offset, d.stretch_limit, d.texture[0],
                                     d.texture[1], d.tile ? 1. : 0.})
                        w.Double(v);
                    w.EndArray();
                }
            }
            if (!mesh.material_layers.empty())
            {
                key("material_layers");
                w.StartArray();
                for (const auto &name : mesh.material_layers)
                    string(name);
                w.EndArray();
                key("material_weights");
                w.StartArray();
                // 1 weight per layer; at least 4, the fixed count older versions read.
                std::vector<float> row(std::max<std::size_t>(4, mesh.material_layers.size()));
                for (const auto &vertex : mesh.vertices)
                {
                    vertex.material_weights.spread(row);
                    w.StartArray();
                    for (auto value : row)
                        w.Double(double(value));
                    w.EndArray();
                }
                w.EndArray();
            }
            // Tangents of an imported mesh: 1 row per vertex {x, y, z, binormal sign}, all 0 = none. Left out when
            // no vertex holds one.
            if (std::any_of(mesh.vertices.begin(), mesh.vertices.end(),
                            [](const TerrainVertex &v) { return v.tangent != std::array<float, 4>{}; }))
            {
                key("tangents");
                w.StartArray();
                for (const auto &vertex : mesh.vertices)
                {
                    w.StartArray();
                    for (auto value : vertex.tangent)
                        w.Double(double(value));
                    w.EndArray();
                }
                w.EndArray();
            }
            key("vertices");
            w.StartArray();
            for (const auto &vertex : mesh.vertices)
            {
                w.StartArray();
                for (double n : {vertex.position.x, vertex.position.y, vertex.position.z, vertex.uv[0], vertex.uv[1],
                                 vertex.normal.x, vertex.normal.y, vertex.normal.z})
                    w.Double(n);
                if (vertex.color != std::array<std::uint8_t, 4>{255, 255, 255, 255})
                    for (auto c : vertex.color)
                        w.Uint(unsigned(c));
                w.EndArray();
            }
            w.EndArray();
            key("triangles");
            w.StartArray();
            for (const auto &triangle : mesh.triangles)
            {
                w.StartArray();
                for (auto index : triangle.indices)
                    w.Uint(index);
                w.Uint(triangle.material);
                if (triangle.gameplay_contents != GameplayContents::None)
                    w.Uint(gameplay_contents_bits(triangle.gameplay_contents));
                w.EndArray();
            }
            w.EndArray();
            key("materials");
            w.StartArray();
            for (const auto &name : mesh.materials)
                string(name);
            w.EndArray();
            w.EndObject();
            require(result.size() <= maximum_bytes, "Project exceeds host persistence budget");
        }
        w.EndArray();
        w.EndObject();
        require(w.IsComplete(), "Cannot encode project data");
        require(result.size() <= maximum_bytes, "Project exceeds host persistence budget");
        output.swap(result);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool parse_project(std::string_view input, Document &output, std::string &error)
{
    try
    {
        require(input.size() <= maximum_bytes, "Project exceeds host input budget");
        depth_guard(input);
        J doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag |
                  rapidjson::kParseFullPrecisionFlag>(input.data(), input.size());
        require(!doc.HasParseError(), "Invalid project JSON");
        keys(doc, {"schema", "target", "brush_map", "next_id", "entity_ids", "brush_ids", "terrains"},
             {"brush_face_gameplay", "brush_face_smoothing", "projected_sky", "apex_sky", "annotations", "scripts"});
        require(text(doc["schema"]) == "resource-map-project-v1" && text(doc["target"]) == map_target_profile_id,
                "Unsupported project version or game target");
        require(doc["brush_map"].IsString(), "Project brush_map must be text");
        Document result;
        Limits limits;
        limits.bytes = maximum_bytes;
        if (!parse({doc["brush_map"].GetString(), doc["brush_map"].GetStringLength()}, result, error, limits))
            return false;
        require(doc["next_id"].IsUint64(), "Invalid next object ID");
        result.next_id = doc["next_id"].GetUint64();
        auto &ids = doc["entity_ids"];
        auto &brushes = doc["brush_ids"];
        auto &terrains = doc["terrains"];
        require(ids.IsArray() && brushes.IsArray() && ids.Size() == result.entities.size() &&
                    brushes.Size() == result.entities.size(),
                "Project identity table differs from brush document");
        for (std::size_t e = 0; e < result.entities.size(); ++e)
        {
            require(ids[rapidjson::SizeType(e)].IsUint64(), "Invalid entity ID");
            auto &entity = result.entities[e];
            entity.id = ids[rapidjson::SizeType(e)].GetUint64();
            auto &row = brushes[rapidjson::SizeType(e)];
            require(row.IsArray() && row.Size() == entity.brushes.size(), "Brush identity count mismatch");
            for (std::size_t b = 0; b < entity.brushes.size(); ++b)
            {
                require(row[rapidjson::SizeType(b)].IsUint64(), "Invalid brush ID");
                entity.brushes[b].id = row[rapidjson::SizeType(b)].GetUint64();
            }
        }
        if (doc.HasMember("brush_face_gameplay"))
        {
            const auto &rows = doc["brush_face_gameplay"];
            require(rows.IsArray(), "Excessive face gameplay metadata");
            std::unordered_map<ObjectId, Brush *> by_id;
            for (auto &entity : result.entities)
                for (auto &brush : entity.brushes)
                    require(by_id.emplace(brush.id, &brush).second, "Duplicate brush metadata identity");
            std::set<std::pair<ObjectId, std::uint32_t>> seen;
            for (const auto &row : rows.GetArray())
            {
                require(row.IsArray() && row.Size() == 3 && row[0].IsUint64() && row[1].IsUint() && row[2].IsUint(),
                        "Invalid face gameplay metadata");
                const auto id = row[0].GetUint64();
                const auto index = row[1].GetUint();
                const auto value = static_cast<GameplayContents>(row[2].GetUint());
                require(valid_gameplay_contents(value), "Unsupported authored gameplay contents");
                auto found = by_id.find(id);
                require(found != by_id.end() && index < found->second->faces.size() && seen.emplace(id, index).second,
                        "Missing or duplicate face gameplay target");
                found->second->faces[index].gameplay_contents = value;
            }
        }
        if (doc.HasMember("brush_face_smoothing"))
        {
            const auto &rows = doc["brush_face_smoothing"];
            require(rows.IsArray(), "Invalid face smoothing metadata");
            std::unordered_map<ObjectId, Brush *> by_id;
            for (auto &entity : result.entities)
                for (auto &brush : entity.brushes)
                    require(by_id.emplace(brush.id, &brush).second, "Duplicate brush metadata identity");
            for (const auto &row : rows.GetArray())
            {
                require(row.IsArray() && row.Size() == 3 && row[0].IsUint64() && row[1].IsUint() && row[2].IsUint(),
                        "Invalid face smoothing metadata");
                const auto found = by_id.find(row[0].GetUint64());
                require(found != by_id.end() && row[1].GetUint() < found->second->faces.size() &&
                            !found->second->faces[row[1].GetUint()].smoothing,
                        "Missing or duplicate face smoothing target");
                found->second->faces[row[1].GetUint()].smoothing = row[2].GetUint();
            }
        }
        require(terrains.IsArray() && terrains.Size() <= MapImportBudgets{}.meshes, "Excessive terrain object count");
        std::size_t total_vertices = 0, total_triangles = 0;
        for (const auto &item : terrains.GetArray())
        {
            keys(item, {"id", "vertices", "triangles", "materials"},
                 {"kind", "material_layers", "material_weights", "receives_decals", "decal_source", "tangents",
                  "uv_projection"});
            require(item["id"].IsUint64(), "Invalid terrain ID");
            TerrainMesh mesh;
            mesh.id = item["id"].GetUint64();
            if (item.HasMember("kind"))
            {
                auto kind = text(item["kind"]);
                require(kind == "surface" || kind == "decal", "Unknown native mesh kind");
                mesh.kind = kind == "decal" ? TerrainMeshKind::Decal : TerrainMeshKind::Surface;
            }
            if (item.HasMember("decal_source"))
            {
                const auto &row = item["decal_source"];
                require(mesh.kind == TerrainMeshKind::Decal && row.IsArray() && row.Size() == 16,
                        "Invalid decal projector record");
                double v[16];
                for (unsigned i = 0; i < 16; ++i)
                    v[i] = number(row[i]);
                auto &d = mesh.decal_source;
                d.valid = true;
                d.hit = {v[0], v[1], v[2]};
                d.normal = {v[3], v[4], v[5]};
                d.axis = {v[6], v[7], v[8]};
                d.width = v[9];
                d.height = v[10];
                d.surface_offset = v[11];
                d.stretch_limit = v[12];
                d.texture = {v[13], v[14]};
                d.tile = v[15] != 0;
                require(d.width > 0 && d.height > 0, "Invalid decal projector size");
            }
            auto &vertices = item["vertices"];
            auto &triangles = item["triangles"];
            auto &materials = item["materials"];
            if (item.HasMember("receives_decals"))
            {
                require(item["receives_decals"].IsBool(), "Invalid decal receiver flag");
                mesh.receives_decals = item["receives_decals"].GetBool();
            }
            if (item.HasMember("uv_projection"))
            {
                const auto &row = item["uv_projection"];
                require(row.IsArray() && row.Size() == 5, "Invalid terrain UV projection");
                const UVProjection uv{number(row[0]), number(row[1]), number(row[2]), number(row[3]), number(row[4])};
                require(uv.scale_u != 0 && uv.scale_v != 0, "Terrain UV projection has a zero scale");
                mesh.uv_projection = uv;
            }
            require(vertices.IsArray() && triangles.IsArray() && materials.IsArray(), "Invalid terrain tables");
            total_vertices += vertices.Size();
            total_triangles += triangles.Size();
            require(total_vertices <= MapImportBudgets{}.vertices && total_triangles <= MapImportBudgets{}.triangles,
                    "Project terrain exceeds geometry budget");
            mesh.vertices.reserve(vertices.Size());
            mesh.triangles.reserve(triangles.Size());
            for (const auto &row : vertices.GetArray())
            {
                require(row.IsArray() && (row.Size() == 8 || row.Size() == 12),
                        "Terrain vertex must retain position, UV, normal and optionalRGBA");
                mesh.vertices.push_back({{number(row[0]), number(row[1]), number(row[2])},
                                         {number(row[3]), number(row[4])},
                                         {number(row[5]), number(row[6]), number(row[7])}});
                if (row.Size() == 12)
                    for (unsigned c = 0; c < 4; ++c)
                    {
                        require(row[8 + c].IsUint() && row[8 + c].GetUint() <= 255,
                                "Invalid nativeRGBA vertex component");
                        mesh.vertices.back().color[c] = std::uint8_t(row[8 + c].GetUint());
                    }
            }
            for (const auto &row : triangles.GetArray())
            {
                require(row.IsArray() && (row.Size() == 4 || row.Size() == 5), "Invalid terrain triangle");
                for (const auto &n : row.GetArray())
                    require(n.IsUint(), "Invalid terrain index, material slot or gameplay contents");
                auto value = row.Size() == 5 ? static_cast<GameplayContents>(row[4].GetUint()) : GameplayContents::None;
                require(valid_gameplay_contents(value), "Unsupported authored gameplay contents");
                mesh.triangles.push_back(
                    {{row[0].GetUint(), row[1].GetUint(), row[2].GetUint()}, row[3].GetUint(), value});
            }
            require(item.HasMember("material_layers") == item.HasMember("material_weights"),
                    "Terrain blend layers and weights must be stored together");
            if (item.HasMember("material_layers"))
            {
                const auto &layers = item["material_layers"];
                const auto &weights = item["material_weights"];
                require(layers.IsArray() && layers.Size() > 0 && weights.IsArray() &&
                            weights.Size() == mesh.vertices.size(),
                        "Invalid terrain blend tables");
                for (const auto &name : layers.GetArray())
                    mesh.material_layers.push_back(text(name));
                std::vector<float> shares;
                for (rapidjson::SizeType i = 0; i < weights.Size(); ++i)
                {
                    const auto &row = weights[i];
                    require(row.IsArray() && row.Size() >= layers.Size(), "Terrain material weights need 1 per layer");
                    shares.clear();
                    for (const auto &weight : row.GetArray())
                        shares.push_back(float(number(weight)));
                    mesh.vertices[i].material_weights = TerrainLayerWeights::of(shares);
                }
            }
            if (item.HasMember("tangents"))
            {
                const auto &tangents = item["tangents"];
                require(tangents.IsArray() && tangents.Size() == mesh.vertices.size(),
                        "Terrain tangents need 1 row per vertex");
                for (rapidjson::SizeType i = 0; i < tangents.Size(); ++i)
                {
                    const auto &row = tangents[i];
                    require(row.IsArray() && row.Size() == 4, "Terrain tangent needs a direction and a binormal sign");
                    for (unsigned c = 0; c < 4; ++c)
                        mesh.vertices[i].tangent[c] = float(number(row[c]));
                }
            }
            for (const auto &name : materials.GetArray())
                mesh.materials.push_back(text(name));
            if (!validate_terrain(mesh, error))
                return false;
            result.terrains.push_back(std::move(mesh));
        }
        if (doc.HasMember("apex_sky"))
        {
            const auto &sky = doc["apex_sky"];
            require(sky.IsString(), "Invalid Apex sky payload");
            result.apex_sky = apex_sky::decode({sky.GetString(), sky.GetStringLength()});
        }
        if (doc.HasMember("projected_sky"))
        {
            const auto &region = doc["projected_sky"];
            keys(region, {"camera", "objects"});
            require(region["camera"].IsUint64() && region["camera"].GetUint64() != 0 && region["objects"].IsArray() &&
                        !region["objects"].Empty(),
                    "Invalid projected sky membership");
            result.projected_sky.camera = region["camera"].GetUint64();
            for (const auto &id : region["objects"].GetArray())
            {
                require(id.IsUint64(), "Invalid projected sky object identity");
                result.projected_sky.objects.push_back(id.GetUint64());
            }
        }
        if (!validate_native_document(result, error))
            return false;
        if (doc.HasMember("annotations"))
        {
            // Editor-only notes (map_annotations.hpp); projects without them load unchanged.
            rapidjson::StringBuffer notes;
            rapidjson::Writer<rapidjson::StringBuffer> writer(notes);
            require(doc["annotations"].IsArray() && doc["annotations"].Accept(writer), "Invalid project annotations");
            if (!read_annotations_json({notes.GetString(), notes.GetSize()}, result.annotations, error))
                return false;
            // A note naming an object the project does not contain stays where it was, as a free note.
            detach_unknown_annotation_targets(result);
        }
        if (doc.HasMember("scripts"))
        {
            require(doc["scripts"].IsArray(), "Invalid project scripts");
            for (const auto &item : doc["scripts"].GetArray())
            {
                keys(item, {"name", "realm", "level", "text"});
                require(item["level"].IsBool(), "Invalid project script level flag");
                // Script bodies are bounded only by the project budget (validate refuses NUL).
                require(item["text"].IsString(), "Invalid project script text");
                result.scripts.push_back({text(item["name"]), text(item["realm"]),
                                          std::string(item["text"].GetString(), item["text"].GetStringLength()),
                                          item["level"].GetBool()});
            }
            std::string why;
            require(map_scripts::validate(result.scripts, why), why.c_str());
        }
        output = std::move(result);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
// Map scripts implementation (build.ps1 lists this translation unit).
#include "formats/map_scripts.inl"
#include "formats/map_world_rui.inl"
