#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "modules/ReBuild/map_view_memory.hpp"
#include "modules/ReBuild/map_recent_projects.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include <array>
#include <charconv>
#include <cmath>
#include <map>
#include <vector>
namespace rsr::map
{
namespace
{
struct PathOrder
{
    bool operator()(const fs::path &a, const fs::path &b) const
    {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};
struct Entry
{
    std::optional<SavedMapView> view; // none when the INI entry could not be read
    bool session{}; // set since the app started: newer than anything read from the INI
};
std::map<fs::path, Entry, PathOrder> views;
void (*capture_view)() = nullptr;
} // namespace
std::string encode_map_view(const SavedMapView &v)
{
    std::vector<double> numbers{v.eye.x, v.eye.y, v.eye.z, v.yaw, v.pitch};
    if (v.custom)
        for (const Vec3 &a : {v.forward, v.right, v.up})
            numbers.insert(numbers.end(), {a.x, a.y, a.z});
    std::string text;
    for (const double n : numbers)
    {
        std::array<char, 64> digits;
        const auto r = std::to_chars(digits.data(), digits.data() + digits.size(), n);
        text += (text.empty() ? "" : " ") + std::string(digits.data(), r.ptr);
    }
    return text;
}
std::optional<SavedMapView> decode_map_view(std::string_view text)
{
    std::vector<double> n;
    for (const char *p = text.data(), *end = p + text.size(); p != end;)
    {
        if (*p == ' ')
        {
            ++p;
            continue;
        }
        double value = 0;
        const auto r = std::from_chars(p, end, value);
        if (r.ec != std::errc{} || !std::isfinite(value))
            return std::nullopt;
        n.push_back(value);
        p = r.ptr;
    }
    if (n.size() != 5 && n.size() != 14)
        return std::nullopt;
    SavedMapView v;
    v.eye = {n[0], n[1], n[2]};
    v.yaw = n[3];
    v.pitch = n[4];
    if (n.size() == 14)
    {
        v.custom = true;
        v.forward = {n[5], n[6], n[7]};
        v.right = {n[8], n[9], n[10]};
        v.up = {n[11], n[12], n[13]};
        // Axes that are not 3 unit directions would show nothing.
        for (const Vec3 &a : {v.forward, v.right, v.up})
            if (std::abs(length(a) - 1) > 1e-3)
                return std::nullopt;
    }
    return v;
}
void initialize_map_view_memory(void (*capture)())
{
    capture_view = capture;
    if (!ImGui::GetCurrentContext() || ImGui::FindSettingsHandler("ReSourceMapView"))
        return;
    ImGuiSettingsHandler h;
    h.TypeName = "ReSourceMapView";
    h.TypeHash = ImHashStr(h.TypeName);
    h.ClearAllFn = [](ImGuiContext *, ImGuiSettingsHandler *) {
        std::erase_if(views, [](const auto &v) { return !v.second.session; });
    };
    // [ReSourceMapView][<project path>], the path written the way the recent projects write it.
    h.ReadOpenFn = [](ImGuiContext *, ImGuiSettingsHandler *, const char *name) -> void * {
        const auto path = decode_map_project_path(name);
        if (path.empty())
            return nullptr;
        auto &entry = views[path];
        return entry.session ? nullptr : &entry;
    };
    h.ReadLineFn = [](ImGuiContext *, ImGuiSettingsHandler *, void *entry, const char *line) {
        const std::string_view text(line);
        if (text.starts_with("View="))
            static_cast<Entry *>(entry)->view = decode_map_view(text.substr(5));
    };
    h.WriteAllFn = [](ImGuiContext *, ImGuiSettingsHandler *, ImGuiTextBuffer *out) {
        if (capture_view)
            capture_view();
        for (const auto &[path, entry] : views)
            if (entry.view)
                out->appendf("[ReSourceMapView][%s]\nView=%s\n\n", encode_map_project_path(path).c_str(),
                             encode_map_view(*entry.view).c_str());
    };
    ImGui::AddSettingsHandler(&h);
}
bool map_views_loaded()
{
    return ImGui::GetCurrentContext() && ImGui::GetCurrentContext()->SettingsLoaded;
}
void remember_map_view(const fs::path &project, const SavedMapView &view)
{
    if (const auto path = map_project_key(project); !path.empty())
        views[path] = {view, true};
}
std::optional<SavedMapView> saved_map_view(const fs::path &project)
{
    const auto found = views.find(map_project_key(project));
    return found == views.end() ? std::nullopt : found->second.view;
}
} // namespace rsr::map
