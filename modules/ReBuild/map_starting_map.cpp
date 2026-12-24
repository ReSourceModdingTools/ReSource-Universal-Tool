// The remembered starting map (see map_starting_map.hpp).
#include "modules/ReBuild/map_starting_map.hpp"
#include "modules/ReBuild/map_recent_projects.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include <array>
#include <map>
#include <stdexcept>
namespace rsr::map
{
namespace
{
constexpr const char *section_name = "ReSourceStartingMap";
constexpr std::array<std::pair<StartMap, std::string_view>, 3> kinds{{{StartMap::Empty, "empty"},
                                                                      {StartMap::Reference, "reference"},
                                                                      {StartMap::File, "file"}}};
struct Stored : StartingMap
{
    bool offered{};
};
std::map<ImGuiContext *, Stored> stored;
Stored &value()
{
    auto *context = ImGui::GetCurrentContext();
    auto &v = stored[context];
    if (!ImGui::FindSettingsHandler(section_name))
    {
        v = {};
        ImGuiSettingsHandler h;
        h.TypeName = section_name;
        h.TypeHash = ImHashStr(h.TypeName);
        h.UserData = &v;
        h.ClearAllFn = [](ImGuiContext *, ImGuiSettingsHandler *h) { *static_cast<Stored *>(h->UserData) = {}; };
        h.ReadOpenFn = [](ImGuiContext *, ImGuiSettingsHandler *h, const char *name) -> void * {
            return std::string_view(name) == "Start" ? h->UserData : nullptr;
        };
        h.ReadLineFn = [](ImGuiContext *, ImGuiSettingsHandler *, void *entry, const char *line) {
            auto &v = *static_cast<Stored *>(entry);
            const std::string_view text(line);
            if (text.starts_with("Kind="))
                for (const auto &[kind, name] : kinds)
                    if (text.substr(5) == name)
                        v.kind = kind;
            if (text.starts_with("File="))
                v.file = decode_path_setting(text.substr(5));
            if (text.starts_with("ReferenceOffered="))
                v.offered = text.substr(17) == "1";
        };
        h.WriteAllFn = [](ImGuiContext *, ImGuiSettingsHandler *h, ImGuiTextBuffer *out) {
            const auto &v = *static_cast<Stored *>(h->UserData);
            out->appendf("[%s][Start]\n", section_name);
            for (const auto &[kind, name] : kinds)
                if (v.kind == kind)
                    out->appendf("Kind=%s\n", name.data());
            if (!v.file.empty())
                out->appendf("File=%s\n", encode_path_setting(v.file).c_str());
            out->appendf("ReferenceOffered=%d\n\n", v.offered ? 1 : 0);
        };
        ImGui::AddSettingsHandler(&h);
    }
    return v;
}
}
void initialize_starting_map()
{
    if (ImGui::GetCurrentContext())
        value();
}
const StartingMap &starting_map() { return value(); }
void choose_starting_map(StartMap kind, const fs::path &file)
{
    auto &v = value();
    if (!file.empty())
    {
        std::error_code ec;
        const auto absolute = fs::absolute(file, ec);
        v.file = (ec ? file : absolute).lexically_normal();
    }
    v.kind = kind;
    ImGui::MarkIniSettingsDirty();
}
bool reference_map_offer_due() { return ImGui::GetIO().IniFilename && !value().offered; }
void reference_map_offered()
{
    value().offered = true;
    ImGui::MarkIniSettingsDirty();
}
void test_starting_map()
{
    const auto require = [](bool pass, const char *why) {
        if (!pass)
            throw std::runtime_error(std::string("Starting map: ") + why);
    };
    struct Context // 1 run of the application: its own ImGui context, its settings only in memory
    {
        ImGuiContext *previous = ImGui::GetCurrentContext(), *own = ImGui::CreateContext();
        Context()
        {
            ImGui::SetCurrentContext(own);
            ImGui::GetIO().IniFilename = nullptr;
            initialize_starting_map();
        }
        ~Context()
        {
            ImGui::DestroyContext(own);
            stored.erase(own);
            ImGui::SetCurrentContext(previous);
        }
    };
    const auto next_run = [](const std::string &settings, auto &&run) {
        Context context;
        ImGui::LoadIniSettingsFromMemory(settings.data(), settings.size());
        run();
        return std::string(ImGui::SaveIniSettingsToMemory());
    };
    const fs::path file = fs::temp_directory_path() / fs::path(u8"caf\u00e9 [1]=2.rmap");
    auto settings = next_run("", [&] {
        require(starting_map().kind == StartMap::Empty && starting_map().file.empty(), "the first start is not empty");
        choose_starting_map(StartMap::File, file);
    });
    settings = next_run(settings, [&] {
        require(starting_map().kind == StartMap::File && starting_map().file == file.lexically_normal(),
                "a chosen file was not remembered");
        choose_starting_map(StartMap::Reference);
    });
    settings = next_run(settings, [&] {
        require(starting_map().kind == StartMap::Reference && !starting_map().file.empty(),
                "the reference map was not remembered, or it dropped the file");
        ImGui::GetIO().IniFilename = "starting-map-self-test.ini"; // only read by the check; no frame runs
        require(reference_map_offer_due(), "the reference map is not offered");
        reference_map_offered();
        require(!reference_map_offer_due(), "the reference map is offered twice");
        ImGui::GetIO().IniFilename = nullptr;
    });
    next_run(settings, [&] {
        ImGui::GetIO().IniFilename = "starting-map-self-test.ini";
        require(!reference_map_offer_due(), "the reference map is offered again after a restart");
        ImGui::GetIO().IniFilename = nullptr;
        require(!reference_map_offer_due(), "a run without settings offers the reference map every time");
    });
}
}
