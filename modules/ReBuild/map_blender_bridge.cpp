// Original ReSource data-only Blender terrain bridge; no GUI/process automation.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <string_view>
#include <windows.h>
#include <bcrypt.h>
#include "modules/ReBuild/map_blender_bridge.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/map_editor.hpp"
#include "formats/map_project_io.hpp"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"
#include "rapidjson/document.h"
#include "rapidjson/writer.h"
#include "rapidjson/stringbuffer.h"
#include <chrono>
#include <algorithm>
#include <fstream>
#include <set>
#include <stdexcept>

namespace rsr
{
namespace
{
using J = rapidjson::Document;
using V = rapidjson::Value;
// Bridge messages and files are admitted against the RAM available when they are read or written.
size_t limit()
{
    return rsr::map::map_memory_budget(0);
}
void require(bool condition, const char *why)
{
    if (!condition)
        throw std::runtime_error(why);
}
void require(bool condition, const std::string &why)
{
    if (!condition)
        throw std::runtime_error(std::string(why));
}
std::string value(const V &v)
{
    require(v.IsString(), "Expected bridge text");
    return {v.GetString(), v.GetStringLength()};
}
void exact(const V &v, std::initializer_list<const char *> names)
{
    require(v.IsObject(), "Bridge message must be an object");
    std::set<std::string> seen;
    for (auto i = v.MemberBegin(); i != v.MemberEnd(); ++i)
    {
        auto key = value(i->name);
        require(seen.insert(key).second, "Duplicate bridge field");
        bool known = false;
        for (auto name : names)
            known |= key == name;
        require(known, "Unsupported bridge field");
    }
    for (auto name : names)
        require(v.HasMember(name), "Missing bridge field");
}
void depth_guard(std::string_view text)
{
    unsigned depth = 0;
    bool quoted = false, escaped = false;
    for (char c : text)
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
            require(++depth <= 64, "Bridge JSON nesting exceeds 64levels");
        }
        else if (c == '}' || c == ']')
        {
            require(depth > 0, "Unbalanced bridge JSON");
            --depth;
        }
    }
}
J json(std::string_view text)
{
    require(text.size() <= limit(), "This terrain is too large for the free memory");
    depth_guard(text);
    J j;
    j.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(text.data(), text.size());
    require(!j.HasParseError(), "Invalid bridge JSON");
    return j;
}
std::string encode(const V &v)
{
    rapidjson::StringBuffer b;
    rapidjson::Writer<rapidjson::StringBuffer> w(b);
    require(v.Accept(w), "Cannot encode bridge JSON");
    require(b.GetSize() <= limit(), "This terrain is too large for the free memory");
    return {b.GetString(), b.GetSize()};
}
double now()
{
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}
std::string token()
{
    unsigned char bytes[16];
    require(BCryptGenRandom(nullptr, bytes, 16, BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0,
            "The connection to Blender cannot be started");
    constexpr char hex[] = "0123456789abcdef";
    std::string s;
    for (auto b : bytes)
    {
        s += hex[b >> 4];
        s += hex[b & 15];
    }
    return s;
}
bool valid_token(std::string_view token)
{
    return token.size() == 32 && std::all_of(token.begin(), token.end(),
                                             [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}
std::string read(const std::filesystem::path &path)
{
    std::error_code ec;
    auto size = std::filesystem::file_size(path, ec);
    require(!ec && size <= limit(), "Blender has not sent anything yet, or the file is too large for the free memory");
    std::ifstream f(path, std::ios::binary);
    std::string text(size, '\0');
    require(bool(f.read(text.data(), std::streamsize(size))), "The file from Blender cannot be read");
    return text;
}
void write(const std::filesystem::path &path, std::string_view text)
{
    require(text.size() <= limit(), "This terrain is too large for the free memory");
    auto temp = path;
    temp += L"." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64()) + L".tmp";
    {
        std::ofstream f(temp, std::ios::binary | std::ios::trunc);
        require(bool(f) && bool(f.write(text.data(), std::streamsize(text.size()))) && bool(f.flush()),
                "Windows cannot write to the shared folder");
    }
    require(MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0,
            "Windows cannot write to the shared folder");
}
std::string utf8(const std::filesystem::path &p)
{
    auto u = p.u8string();
    return {u.begin(), u.end()};
}
std::filesystem::path path_utf8(std::string_view value)
{
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t *>(value.data()), value.size()));
}
struct Bridge
{
    bool active = false;
    std::string directory, session, request,
        status = "Not connected. Install the RUT add-on in Blender, then click Connect.";
    std::filesystem::path root, inbox;
    std::uint64_t revision = 0;
    double heartbeat = 0;
    Bridge()
    {
        wchar_t temporary[32768]{};
        auto n = GetTempPathW(32768, temporary);
        directory = utf8((n && n < 32768 ? std::filesystem::path(temporary) : std::filesystem::current_path()) /
                         L"resource-map-bridge");
    }
};
Bridge bridge;
void descriptor()
{
    auto &b = bridge;
    J doc;
    doc.SetObject();
    auto &a = doc.GetAllocator();
    doc.AddMember("schema", "resource-map-bridge-v1", a);
    doc.AddMember("session", V(b.session.c_str(), a), a);
    doc.AddMember("pid", unsigned(GetCurrentProcessId()), a);
    doc.AddMember("updated", now(), a);
    doc.AddMember("capability", "terrain-update-existing", a);
    write(b.root / L"active.json", encode(doc));
    b.heartbeat = now();
}
void stop()
{
    auto &b = bridge;
    if (b.active)
    {
        try
        {
            auto j = json(read(b.root / L"active.json"));
            if (j.IsObject() && j.HasMember("session") && value(j["session"]) == b.session)
                std::filesystem::remove(b.root / L"active.json");
        }
        catch (...)
        {
        }
    }
    b.active = false;
    b.request.clear();
    b.status = "Not connected.";
}
void start()
{
    auto &b = bridge;
    stop();
    b.root = std::filesystem::absolute(path_utf8(b.directory)).lexically_normal();
    std::filesystem::create_directories(b.root);
    b.session = token();
    b.inbox = b.root / path_utf8(b.session);
    std::filesystem::create_directory(b.inbox);
    b.active = true;
    descriptor();
    b.status = "Waiting for Blender. Choose the same folder in the add-on there and press Connect, then click Send terrain.";
}
void send()
{
    auto &b = bridge;
    const auto &editor = map_editor_session();
    require(!editor.document().terrains.empty(),
            "The map has no terrain to send. Only terrain can be edited in Blender, not brushes or entities");
    std::string project, error;
    require(map::serialize_project(editor.document(), project, error), error);
    auto payload = json(project);
    J doc;
    doc.SetObject();
    auto &a = doc.GetAllocator();
    auto request = token();
    doc.AddMember("schema", "resource-map-bridge-v1", a);
    doc.AddMember("session", V(b.session.c_str(), a), a);
    doc.AddMember("request", V(request.c_str(), a), a);
    doc.AddMember("base_revision", editor.revision(), a);
    doc.AddMember("kind", "terrain-scene", a);
    doc.AddMember("project", payload, a);
    write(b.inbox / L"editor-to-blender.json", encode(doc));
    b.request = request;
    b.revision = editor.revision();
    b.status = "Terrain sent. Import it in Blender, change it, press Send updates there, then click Get changes.";
}
void receive()
{
    auto &b = bridge;
    require(!b.request.empty(), "Click Send terrain first");
    map::Document updated;
    std::string error;
    auto text = read(b.inbox / L"blender-to-editor.json");
    const auto &editor = map_editor_session();
    require(map::apply_blender_terrain_reply(editor.document(), editor.revision(), b.session, b.request, b.revision,
                                             text, updated, error),
            error);
    require(map_editor_apply_document(std::move(updated), error), error);
    b.request.clear();
    b.status = "Terrain updated from Blender. 1 undo takes it back.";
}
}
namespace map
{
bool apply_blender_terrain_reply(const Document &base, std::uint64_t current_revision, std::string_view session,
                                 std::string_view request, std::uint64_t expected_revision, std::string_view message,
                                 Document &output, std::string &error)
{
    try
    {
        require(valid_token(session) && valid_token(request), "Click Send terrain first");
        require(current_revision == expected_revision,
                "The map changed after the terrain was sent. Send it again");
        auto reply = json(message);
        exact(reply, {"schema", "session", "request", "base_revision", "kind", "terrains"});
        require(value(reply["schema"]) == "resource-map-bridge-v1" && value(reply["kind"]) == "terrain-update",
                "The add-on in Blender is another version. Install the one that comes with this RUT");
        require(value(reply["session"]) == session && value(reply["request"]) == request,
                "These changes belong to an earlier Send. Send the terrain again");
        require(reply["base_revision"].IsUint64() && reply["base_revision"].GetUint64() == expected_revision,
                "These changes belong to an earlier Send. Send the terrain again");
        require(reply["terrains"].IsArray() && !reply["terrains"].Empty(), "Blender sent no changed terrain");
        // Reuse the strict native schema validator. The incoming envelope cannot supply
        // brush/entity text; those fields are always taken from the canonical base.
        std::string native;
        require(serialize_project(base, native, error), error);
        auto project = json(native);
        auto &items = project["terrains"];
        std::set<std::uint64_t> incoming;
        for (const auto &item : reply["terrains"].GetArray())
        {
            require(item.IsObject() && item.HasMember("id") && item["id"].IsUint64(),
                    "Terrain update needs a stable native ID");
            auto id = item["id"].GetUint64();
            require(incoming.insert(id).second, "Duplicate terrain update ID");
            bool found = false;
            for (auto &old : items.GetArray())
                if (old["id"].GetUint64() == id)
                {
                    // Geometry edits cannot change collision/export classification. Older
                    // Blender bridges omit kind; retain the editor's authoritative value.
                    const auto old_kind = old.HasMember("kind") ? value(old["kind"]) : std::string("surface");
                    require(!item.HasMember("kind") || value(item["kind"]) == old_kind,
                            "Blender may not change mesh classification");
                    // Bridges that do not send the projection keep the editor's.
                    rapidjson::Value projection;
                    if (old.HasMember("uv_projection") && !item.HasMember("uv_projection"))
                        projection = old["uv_projection"];
                    old.CopyFrom(item, project.GetAllocator());
                    if (!projection.IsNull())
                        old.AddMember("uv_projection", projection, project.GetAllocator());
                    if (old_kind == "decal" && !old.HasMember("kind"))
                        old.AddMember("kind", "decal", project.GetAllocator());
                    found = true;
                    break;
                }
            require(found, "Blender may update existing terrain IDs only; new objects require a new editor handoff");
        }
        Document result;
        require(parse_project(encode(project), result, error), error);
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
void test_map_blender_bridge()
{
    // Count structure only, respecting quoted strings and escaped quotes.
    auto boundary = json(std::string(64, '[') + "0" + std::string(64, ']'));
    require(boundary.IsArray(), "64-level bridge boundary was rejected");
    for (std::size_t depth : {std::size_t(65), std::size_t(20000)})
    {
        bool rejected = false;
        try
        {
            auto excessive = json(std::string(depth, '[') + "0" + std::string(depth, ']'));
            (void)excessive;
        }
        catch (const std::exception &)
        {
            rejected = true;
        }
        require(rejected, "Deep bridge JSON bypassed nesting budget");
    }
    J quoted;
    quoted.SetObject();
    auto &qa = quoted.GetAllocator();
    std::string quoted_text = std::string(1, char(92)) + char(34) + std::string(200, '[') + std::string(200, ']');
    quoted.AddMember("text", V(quoted_text.c_str(), qa), qa);
    auto decoded = json(encode(quoted));
    require(value(decoded["text"]) == quoted_text, "Bridge depth guard misread escaped string brackets");
    Editor editor;
    editor.add_box({0, 0, 0}, {16, 16, 16}, "common/caulk");
    editor.add_point_entity("info_player_start", {8, 8, 32});
    std::string error;
    auto mesh = make_flat_terrain_grid(2, 2, 16, "terrain/test");
    require(editor.add_terrain(mesh, error) != 0, error);
    auto base = editor.document();
    const std::string session(32, 'a'), request(32, 'b');
    std::string native;
    require(serialize_project(base, native, error), error);
    auto source = json(native);
    auto &terrain = source["terrains"][0];
    terrain["vertices"][0][2].SetDouble(12);
    J reply;
    reply.SetObject();
    auto &a = reply.GetAllocator();
    reply.AddMember("schema", "resource-map-bridge-v1", a);
    reply.AddMember("session", V(session.c_str(), a), a);
    reply.AddMember("request", V(request.c_str(), a), a);
    reply.AddMember("base_revision", editor.revision(), a);
    reply.AddMember("kind", "terrain-update", a);
    V updates(rapidjson::kArrayType);
    updates.PushBack(V(terrain, a), a);
    reply.AddMember("terrains", updates, a);
    auto message = encode(reply);
    Document result;
    require(apply_blender_terrain_reply(base, editor.revision(), session, request, editor.revision(), message, result,
                                        error),
            error);
    require(result.terrains[0].vertices[0].position.z == 12, "Terrain position transfer failed");
    require(result.terrains[0].vertices[0].uv == base.terrains[0].vertices[0].uv &&
                result.terrains[0].materials == base.terrains[0].materials,
            "Terrain UV/material transfer failed");
    require(result.entities.size() == base.entities.size() &&
                result.entities[0].brushes[0].faces[0].material == "common/caulk" &&
                result.entities[1].property("classname") == "info_player_start",
            "Bridge lost brushes/entities");
    std::string before, after;
    Document base_brush = base, result_brush = result;
    base_brush.terrains.clear();
    result_brush.terrains.clear();
    require(
        serialize_project(base_brush, before, error) && serialize_project(result_brush, after, error) &&
            before == after,
        // A receive is one ordinary edit, and its resulting revision invalidates the
        "Bridge changed retained brush/entity document");
    // previous request. Undo returns to the saved document in exactly one step.
    Editor receiver;
    require(receiver.load_document(base, error), error);
    receiver.mark_saved();
    auto sent_revision = receiver.revision();
    reply["base_revision"].SetUint64(sent_revision);
    auto receive_message = encode(reply);
    Document received;
    require(apply_blender_terrain_reply(receiver.document(), receiver.revision(), session, request, sent_revision,
                                        receive_message, received, error),
            error);
    require(receiver.apply_document(std::move(received), error), error);
    require(receiver.dirty() && receiver.revision() != sent_revision &&
                receiver.document().terrains[0].vertices[0].position.z == 12,
            "Bridge receive did not become a dirty document edit");
    require(!apply_blender_terrain_reply(receiver.document(), receiver.revision(), session, request, sent_revision,
                                         receive_message, received, error),
            "Previously sent revision accepted after receive");
    require(receiver.undo() && !receiver.can_undo() && !receiver.dirty() &&
                receiver.document().terrains[0].vertices[0].position.z == 0,
            "Bridge receive is not exactly one undo step");
    require(receiver.redo() && receiver.document().terrains[0].vertices[0].position.z == 12,
            "Bridge receive redo failed");
    reply["base_revision"].SetUint64(editor.revision());
    auto decal_base = base;
    decal_base.terrains[0].kind = TerrainMeshKind::Decal;
    require(apply_blender_terrain_reply(decal_base, editor.revision(), session, request, editor.revision(), message,
                                        result, error),
            error);
    require(result.terrains[0].kind == TerrainMeshKind::Decal, "Legacy Blender reply lost decal classification");
    auto changed_kind = json(message);
    changed_kind["terrains"][0].AddMember("kind", "decal", changed_kind.GetAllocator());
    require(!apply_blender_terrain_reply(base, editor.revision(), session, request, editor.revision(),
                                         encode(changed_kind), result, error),
            "Blender changed surface into decal");
    changed_kind["terrains"][0]["kind"].SetString("surface", changed_kind.GetAllocator());
    require(!apply_blender_terrain_reply(decal_base, editor.revision(), session, request, editor.revision(),
                                         encode(changed_kind), result, error),
            "Blender changed decal into colliding surface");
    require(!apply_blender_terrain_reply(base, editor.revision() + 1, session, request, editor.revision(), message,
                                         result, error),
            "Stale editor revision accepted");
    require(!apply_blender_terrain_reply(base, editor.revision(), session, std::string(32, 'c'), editor.revision(),
                                         message, result, error),
            "Foreign request accepted");
    reply["terrains"][0]["id"].SetUint64(999999);
    require(!apply_blender_terrain_reply(base, editor.revision(), session, request, editor.revision(), encode(reply),
                                         result, error),
            "Unknown terrain ID accepted");
    test_map_editor_handoffs();
}
}
void draw_map_blender_bridge()
{
    auto &b = bridge;
    try
    {
        if (b.active && now() - b.heartbeat > 2)
            descriptor();
        if (ImGui::CollapsingHeader("Edit terrain in Blender", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::TextWrapped(
                "Send the terrain of this map to Blender, change it there and get it back. Brushes and entities stay "
                "as they are.");
            ImGui::TextUnformatted("Shared folder");
            ImGui::BeginDisabled(b.active);
            ImGui::SetNextItemWidth(-1);
            ImGui::InputText("##bridge-folder", &b.directory);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Choose the same folder in the Blender add-on");
            ImGui::EndDisabled();
            if (!b.active)
            {
                if (ImGui::Button("Connect"))
                    start();
            }
            else
            {
                if (ImGui::Button("Disconnect"))
                    stop();
                ImGui::SameLine();
                if (ImGui::Button("Send terrain"))
                    send();
                ImGui::SameLine();
                ImGui::BeginDisabled(b.request.empty());
                bool clicked = ImGui::Button("Get changes");
                ImGui::EndDisabled();
                if (b.request.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Click Send terrain first");
                if (clicked)
                    receive();
            }
            ImGui::TextWrapped("%s", b.status.c_str());
        }
    }
    catch (const std::exception &e)
    {
        b.status = e.what();
    }
}
void shutdown_map_blender_bridge()
{
    stop();
}
}
