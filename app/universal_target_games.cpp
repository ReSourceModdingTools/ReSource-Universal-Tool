// The choice of the game that is built for: in the menu bar and on the Settings page.
#include "app/universal_internal.hpp"
#include "foundation/background.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "foundation/target_game.hpp"
namespace rsr
{
namespace
{
namespace fs = std::filesystem;
struct Row
{
    const target_games::Target *game = nullptr;
    std::string folder; // empty: not found on this PC
};
constexpr const char *kRows = "target games";
// The games and where they are. Looking for one that is not there goes through the places of its data, so that is done
// twice a minute and not every second.
std::vector<Row> look()
{
    static std::mutex mutex;
    static std::map<std::string, std::pair<std::chrono::steady_clock::time_point, std::string>> looked;
    const std::scoped_lock lock(mutex);
    std::vector<Row> rows;
    const auto saved = target_games::saved_folders();
    const auto now = std::chrono::steady_clock::now();
    for (const auto &game : target_games::all())
    {
        Row row{&game, {}};
        if (const auto at = saved.find(game.id); at != saved.end())
            if (target_games::recognise(map::normalize_game_install(path_utf8(at->second))) == &game)
                row.folder = at->second;
        if (row.folder.empty())
        {
            auto &[when, folder] = looked[game.id];
            if (when.time_since_epoch().count() == 0 || now - when > std::chrono::seconds(30))
            {
                folder = universal_find_game(game);
                when = now;
            }
            row.folder = folder;
        }
        rows.push_back(std::move(row));
    }
    return rows;
}
std::vector<Row> rows()
{
    std::vector<Row> meanwhile;
    for (const auto &game : target_games::all())
        meanwhile.push_back({&game, {}});
    return background::fact(kRows, std::move(meanwhile), look);
}
struct Now
{
    const target_games::Target *game = nullptr;
    std::string label, folder;
    bool there = false;
};
Now now()
{
    return background::fact("target game", Now{nullptr, {}, {}, true}, [] {
        const auto choice = target_games::current();
        std::error_code ec;
        return Now{choice.game, universal_game_label(), path_text(choice.folder, false),
                   !choice.folder.empty() && fs::is_directory(choice.folder, ec)};
    });
}
void chosen()
{
    const auto choice = target_games::current();
    std::error_code ec;
    background::set("target game", Now{choice.game, universal_game_label(), path_text(choice.folder, false),
                                       !choice.folder.empty() && fs::is_directory(choice.folder, ec)});
    background::set(kRows, look());
}
void choose(const Row &row)
{
    universal_choose_game(row.game->id);
    chosen();
}
std::string problem; // why the folder picked last was not taken
// Takes a folder the user picked; `wanted`: for this game only.
void take(const std::string &folder, const target_games::Target *wanted)
{
    problem.clear();
    if (folder.empty())
        return;
    const auto root = map::normalize_game_install(path_utf8(folder));
    const auto *found = target_games::recognise(root);
    if (wanted && found && found != wanted)
        problem = folder + " holds " + found->label + ", not " + wanted->label + ".";
    else if (wanted && !found)
        problem = folder + " does not hold " + wanted->label + ".";
    else if (!found && !map::rb_entity_game_in_s3(root))
        problem = "No Apex Season 3 game is in " + folder + ".";
    else
        universal_save_game_install(folder);
    chosen();
}
std::string shown_label(const Now &at)
{
    return at.label.empty() ? "Choose game" : at.label;
}
}
float universal_game_choice_width()
{
    const auto &m = ui::met();
    return ImGui::CalcTextSize(shown_label(now()).c_str()).x + m.space_m * 2 + ImGui::GetFontSize();
}
bool universal_game_choice()
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const auto at = now();
    const auto label = shown_label(at);
    const float width = universal_game_choice_width(), h = ImGui::GetFrameHeight() - m.space_xs * 1.5f;
    auto p = ImGui::GetCursorScreenPos();
    p.y += (ImGui::GetFrameHeight() - h) * .5f;
    ImGui::PushID("target-game");
    // Opened by the press, as the menus beside it.
    const bool open = ImGui::InvisibleButton("##choice", {width, ImGui::GetFrameHeight()}, ImGuiButtonFlags_PressedOnClick);
    RSR_TUT_CONTROL("shell.game");
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 below{p.x, p.y + h + m.space_xs};
    auto *draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(p, {p.x + width, p.y + h}, hovered ? t.hover : t.raised, m.radius_m);
    draw->AddText({p.x + m.space_m, p.y + (h - ImGui::GetFontSize()) * .5f}, at.there ? t.text : t.warn, label.c_str());
    ui::draw_icon(draw, ui::Icon::ChevronDown, {p.x + width - m.space_m - ImGui::GetFontSize() * .3f, p.y + h * .5f},
                  ImGui::GetFontSize() * .7f, t.dim);
    if (hovered)
        ImGui::SetTooltip("%s", at.there ? ("RUT builds for this game. Every module uses it.\n" + at.folder).c_str()
                                         : "This game was not found on this PC. Click to choose.");
    if (open)
        ImGui::OpenPopup("games");
    bool folders = false;
    ImGui::SetNextWindowPos(below);
    if (ImGui::BeginPopup("games"))
    {
        ImGui::TextDisabled("Build for");
        for (const auto &row : rows())
        {
            ImGui::PushID(row.game->id.c_str());
            if (ImGui::MenuItem(row.game->label.c_str(), nullptr, row.game == at.game))
                choose(row);
            RSR_TUT_CONTROL_N("shell.game.", row.game->id);
            ui::push_font_small();
            ImGui::Indent(m.space_m);
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 24);
            ImGui::TextDisabled("%s", row.folder.empty() ? "Not found on this PC" : row.folder.c_str());
            ImGui::PopTextWrapPos();
            ImGui::Unindent(m.space_m);
            ui::pop_font();
            ImGui::PopID();
        }
        if (!at.game && !at.folder.empty())
        {
            ImGui::MenuItem(label.c_str(), nullptr, true);
            ImGui::TextDisabled("%s", at.folder.c_str());
        }
        ImGui::Separator();
        folders = ImGui::MenuItem("Choose folders");
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return folders;
}
void universal_ask_game_of(const fs::path &file, const char *what, const std::function<void()> &changed)
{
    static fs::path of;
    static fs::file_time_type written;
    static const target_games::Target *made = nullptr;
    static std::tuple<fs::path, const target_games::Target *, const target_games::Target *> answered;
    static std::string note;
    static double looked = -10;
    const auto at = now();
    if (file != of || ImGui::GetTime() - looked > 1)
    {
        looked = ImGui::GetTime();
        std::error_code ec;
        const auto time = fs::last_write_time(file, ec);
        if (ec)
        {
            of.clear();
            made = nullptr;
            return; // not saved yet, or nothing in it belongs to a game
        }
        if (file != of || time != written)
        {
            of = file;
            written = time;
            made = target_games::made_for(file);
            if (!made && at.game)
                try
                {
                    target_games::mark(file, *(made = at.game)); // from before: RUT had only this game
                }
                catch (const std::exception &)
                {
                    made = nullptr; // a file that cannot be written is asked about by nobody
                }
        }
    }
    const char *title = "Made for another game";
    const auto question = std::tuple{of, made, at.game};
    if (note.empty() && (!made || !at.game || made == at.game || answered == question))
        return;
    const auto &m = ui::met();
    if (!ImGui::IsPopupOpen(title))
        ImGui::OpenPopup(title);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {.5f, .5f});
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        return;
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 30);
    if (!note.empty())
        ImGui::TextUnformatted(note.c_str());
    else
        ImGui::TextUnformatted(("This " + std::string(what) + " was made for " + made->label + ". RUT builds for " + at.game->label +
                                " now.\nSwitch RUT to " + made->label + ", or change the " + what + " to " + at.game->label +
                                ": it then uses the game files of " + at.game->label + ".")
                                   .c_str());
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (!note.empty())
    {
        if (ui::primary_button("Close"))
        {
            note.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
        return;
    }
    if (ui::primary_button(("Switch to " + made->label).c_str()))
    {
        universal_choose_game(made->id);
        chosen();
        ImGui::CloseCurrentPopup();
    }
    RSR_TUT_CONTROL("game.question.switch");
    ImGui::SameLine(0, m.space_s);
    if (ImGui::Button(("Change the " + std::string(what) + " to " + at.game->label).c_str()))
    {
        try
        {
            if (const auto missing = target_games::mark(file, *at.game))
                note = std::to_string(missing) + (missing == 1 ? " game package" : " game packages") + " of this " + what +
                       (missing == 1 ? " is" : " are") + " not in " + at.game->label + ". What came from there shows as missing.";
            made = at.game;
            changed();
        }
        catch (const std::exception &e)
        {
            note = e.what();
            answered = question;
        }
        if (note.empty())
            ImGui::CloseCurrentPopup();
    }
    RSR_TUT_CONTROL("game.question.change");
    ImGui::SameLine(0, m.space_s);
    if (ImGui::Button("Not now"))
    {
        answered = question;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}
void universal_game_settings(const std::function<std::string()> &pick_folder)
{
    const auto &m = ui::met();
    const auto at = now();
    const float chipw = 92 * m.scale;
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("RUT builds for the marked game: every module reads its files and installs into it. Each game keeps its own "
                        "folder, which RUT finds by itself when it can.");
    ImGui::PopTextWrapPos();
    const auto line = [&](const char *label, const std::string &folder, bool used, bool there, const std::function<void()> &use,
                          const std::function<void()> &browse) {
        ui::prop_label(label);
        if (ImGui::RadioButton("##use", used) && !used)
            use();
        ui::item_tooltip("Build for this game");
        ImGui::SameLine(0, m.space_s);
        ImGui::SetNextItemWidth(-chipw - m.icon_button - m.space_s * 2);
        auto text = folder;
        ImGui::InputTextWithHint("##v", "Not found on this PC", &text, ImGuiInputTextFlags_ReadOnly);
        if (used)
            RSR_TUT_TARGET("settings.path.Game folder");
        if (!folder.empty())
            ui::item_tooltip(folder.c_str());
        ImGui::SameLine(0, m.space_xs);
        if (ui::icon_button("browse", ui::Icon::Folder, "Browse"))
            browse();
        ImGui::SameLine(0, m.space_s);
        ui::chip(there ? "Found" : "Missing", there ? ui::Tone::Ok : used ? ui::Tone::Err : ui::Tone::Dim);
    };
    for (const auto &row : rows())
    {
        ImGui::PushID(row.game->id.c_str());
        line(row.game->label.c_str(), row.folder, row.game == at.game, !row.folder.empty(), [&] { choose(row); },
             [&] { take(pick_folder(), row.game); });
        ImGui::PopID();
    }
    if (!at.game && !at.folder.empty())
    {
        ImGui::PushID("other");
        line(at.label.empty() ? "Other folder" : at.label.c_str(), at.folder, true, at.there, [] {}, [&] { take(pick_folder(), nullptr); });
        ImGui::PopID();
    }
    ui::prop_label("");
    if (ui::link_button("Use another Season 3 folder", ui::Icon::Folder))
        take(pick_folder(), nullptr);
    if (!problem.empty())
    {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::tok().warn), "%s", problem.c_str());
        ImGui::PopTextWrapPos();
    }
}
}
