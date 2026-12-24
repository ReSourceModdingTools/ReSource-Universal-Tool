// Original small editor document history, saved with existing layout preferences.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "modules/ReBuild/map_recent_projects.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include <map>
#include <vector>
namespace rsr::map
{
std::string encode_path_setting(const fs::path &path)
{
    auto utf = path.u8string();
    constexpr char hex[] = "0123456789abcdef";
    std::string text;
    text.reserve(utf.size() * 2);
    for (auto c : utf)
    {
        text.push_back(hex[static_cast<unsigned char>(c) >> 4]);
        text.push_back(hex[static_cast<unsigned char>(c) & 15]);
    }
    return text;
}
fs::path decode_path_setting(std::string_view text)
{
    if (text.empty() || text.size() > 65536 || (text.size() & 1))
        return {};
    auto digit = [](char c) {
        return c >= '0' && c <= '9'   ? c - '0'
               : c >= 'a' && c <= 'f' ? c - 'a' + 10
               : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                      : -1;
    };
    std::u8string utf;
    utf.reserve(text.size() / 2);
    for (std::size_t i = 0; i < text.size(); i += 2)
    {
        int a = digit(text[i]), b = digit(text[i + 1]);
        if (a < 0 || b < 0 || (a == 0 && b == 0))
            return {};
        utf.push_back(static_cast<char8_t>((a << 4) | b));
    }
    try
    {
        fs::path path(utf);
        if (!path.is_absolute())
            return {};
        return path.lexically_normal();
    }
    catch (...)
    {
        return {};
    }
}
namespace
{
constexpr std::size_t limit = 20;
struct History
{
    std::vector<fs::path> paths;
};
std::map<ImGuiContext *, History> histories;
std::vector<fs::path> pending;
bool same(const fs::path &a, const fs::path &b)
{
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}
bool supported(const fs::path &path)
{
    auto ext = path.extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](wchar_t c) { return c >= L'A' && c <= L'Z' ? c + L'a' - L'A' : c; });
    return ext == L".rmap" || ext == L".map" || ext == L".bsp";
}
fs::path normalized(const fs::path &path)
{
    if (path.empty() || !supported(path))
        return {};
    std::error_code ec;
    auto absolute = fs::absolute(path, ec);
    if (ec)
        return {};
    auto canonical = fs::weakly_canonical(absolute, ec);
    return (ec ? absolute : canonical).lexically_normal();
}
void remember(History &history, const fs::path &path)
{
    history.paths.erase(
        std::remove_if(history.paths.begin(), history.paths.end(), [&](const auto &old) { return same(old, path); }),
        history.paths.end());
    history.paths.insert(history.paths.begin(), path);
    if (history.paths.size() > limit)
        history.paths.resize(limit);
}
void merge_pending(History &history)
{
    if (pending.empty())
        return;
    for (const auto &path : pending)
        remember(history, path);
    pending.clear();
    ImGui::MarkIniSettingsDirty();
}
History &history()
{
    auto *context = ImGui::GetCurrentContext();
    auto &value = histories[context];
    if (!ImGui::FindSettingsHandler("ReSourceMapRecentProjects"))
    {
        value = {};
        ImGuiSettingsHandler h;
        h.TypeName = "ReSourceMapRecentProjects";
        h.TypeHash = ImHashStr(h.TypeName);
        h.UserData = &value;
        h.ClearAllFn = [](ImGuiContext *, ImGuiSettingsHandler *h) {
            static_cast<History *>(h->UserData)->paths.clear();
        };
        h.ReadOpenFn = [](ImGuiContext *, ImGuiSettingsHandler *h, const char *name) -> void * {
            return std::string_view(name) == "Documents" ? h->UserData : nullptr;
        };
        h.ReadLineFn = [](ImGuiContext *, ImGuiSettingsHandler *, void *entry, const char *line) {
            std::string_view text(line);
            if (!text.starts_with("Path="))
                return;
            auto path = decode_path_setting(text.substr(5));
            auto &h = *static_cast<History *>(entry);
            if (path.empty() || !supported(path) || h.paths.size() >= limit)
                return;
            for (const auto &old : h.paths)
                if (same(old, path))
                    return;
            h.paths.push_back(std::move(path));
        };
        h.ApplyAllFn = [](ImGuiContext *, ImGuiSettingsHandler *h) {
            merge_pending(*static_cast<History *>(h->UserData));
        };
        h.WriteAllFn = [](ImGuiContext *, ImGuiSettingsHandler *h, ImGuiTextBuffer *out) {
            auto &history = *static_cast<History *>(h->UserData);
            merge_pending(history);
            out->append("[ReSourceMapRecentProjects][Documents]\n");
            for (const auto &path : history.paths)
                out->appendf("Path=%s\n", encode_path_setting(path).c_str());
            out->append("\n");
        };
        ImGui::AddSettingsHandler(&h);
    }
    if (context->SettingsLoaded)
        merge_pending(value);
    return value;
}
}
void initialize_map_recent_projects()
{
    if (ImGui::GetCurrentContext())
        history();
}
void remember_map_recent_project(const fs::path &path)
{
    auto clean = normalized(path);
    if (clean.empty())
        return;
    // Startup loads can precede both context creation and INI restoration.
    pending.erase(std::remove_if(pending.begin(), pending.end(), [&](const auto &p) { return same(p, clean); }),
                  pending.end());
    pending.push_back(std::move(clean));
    if (pending.size() > limit)
        pending.erase(pending.begin());
    if (ImGui::GetCurrentContext())
        history();
}
std::optional<fs::path> draw_map_recent_projects()
{
    auto &h = history();
    std::optional<fs::path> chosen;
    int remove = -1;
    if (h.paths.empty())
        ImGui::TextDisabled("No recent projects");
    for (std::size_t i = 0; i < h.paths.size(); ++i)
    {
        auto &path = h.paths[i];
        std::error_code ec;
        bool exists = fs::is_regular_file(path, ec);
        auto name = path_text(path.filename());
        if (!exists)
            name += "  [missing]";
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::MenuItem(name.c_str(), nullptr, false, exists))
            chosen = path;
        const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
        if (hovered)
        {
            ImGui::SetTooltip("%s\n%s", path_text(path).c_str(),
                              exists ? "Right-click to remove from history"
                                     : "File is missing. Right-click to remove from history");
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                ImGui::OpenPopup("Recent project options");
        }
        if (ImGui::BeginPopup("Recent project options"))
        {
            ImGui::TextWrapped("%s", path_text(path).c_str());
            if (ImGui::MenuItem("Remove from history"))
                remove = static_cast<int>(i);
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if (remove >= 0)
    {
        h.paths.erase(h.paths.begin() + remove);
        ImGui::MarkIniSettingsDirty();
    }
    if (!h.paths.empty())
    {
        ImGui::Separator();
        if (ImGui::MenuItem("Clear history"))
        {
            h.paths.clear();
            pending.clear();
            ImGui::MarkIniSettingsDirty();
        }
    }
    return chosen;
}
fs::path map_project_key(const fs::path &path)
{
    return normalized(path);
}
std::string encode_map_project_path(const fs::path &path)
{
    return encode(path);
}
fs::path decode_map_project_path(std::string_view text)
{
    return decode(text);
}
}
