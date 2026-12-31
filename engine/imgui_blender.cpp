// ReSearch Blender panel: send models, weapon viewmodels and animations to Blender.
// The host supplies decoded assets; transfers run on an owned worker thread.
#include <array>
#include <utility>
#include "formats/imgui_blender.hpp"
#include "foundation/dialogs.hpp"
#include "foundation/job_log.hpp"
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include <shobjidl.h>
#include <thread>
#include <atomic>
#include <chrono>
#include <regex>
#include <set>
#include <sstream>
#include <algorithm>
#include "engine/gui_actions.hpp"
#include "engine/ui_kit.hpp"
#include "engine/ui_panes.hpp"
#include "formats/animation_preview.hpp"
namespace rsr
{
namespace
{
fs::path executable_dialog()
{
    std::array<wchar_t, 32768> file{};
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.hwndOwner = static_cast<HWND>(ImGui::GetMainViewport()->PlatformHandleRaw);
    dialog.lpstrFilter = L"Blender executable (*.exe)\0*.exe\0\0";
    dialog.lpstrFile = file.data();
    dialog.nMaxFile = static_cast<DWORD>(file.size());
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    return rsr::dialogs::open_file(&dialog) ? fs::path(file.data()) : fs::path{};
}
fs::path folder_dialog()
{
    IFileOpenDialog *dialog = nullptr;
    if (FAILED(rsr::dialogs::create_open(&dialog)))
        throw Error("Windows could not open its folder window. Try again.");
    struct Release
    {
        IFileOpenDialog *value;
        ~Release() { value->Release(); }
    } release{dialog};
    dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
    if (dialog->Show(static_cast<HWND>(ImGui::GetMainViewport()->PlatformHandleRaw)) != S_OK)
        return {};
    IShellItem *item = nullptr;
    if (FAILED(dialog->GetResult(&item)))
        throw Error("Windows did not give the chosen folder. Try again.");
    PWSTR path = nullptr;
    const auto result = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
    item->Release();
    if (FAILED(result))
        throw Error("The chosen folder is not on a disk. Choose another one.");
    fs::path selected(path);
    CoTaskMemFree(path);
    return selected;
}
void save_path(const fs::path &file, std::string_view value)
{
    fs::create_directories(file.parent_path());
    auto pending = file;
    pending += "." + std::to_string(GetCurrentProcessId()) + ".tmp";
    // The name is unique to this process, so a leftover from a crashed process with a recycled id is overwritten.
    auto h = CreateFileW(pending.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        throw Error("The Blender settings could not be saved. Check that the disk is not full.");
    DWORD written = 0;
    const bool okay = value.size() < 131072 &&
                      WriteFile(h, value.data(), static_cast<DWORD>(value.size()), &written, nullptr) &&
                      written == value.size();
    CloseHandle(h);
    if (!okay || !MoveFileExW(pending.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        DeleteFileW(pending.c_str());
        throw Error("The Blender settings could not be saved. Check that the disk is not full.");
    }
}
fs::path valid_executable(std::string value)
{
    auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
        throw Error("Choose your Blender executable");
    value = value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
        value = value.substr(1, value.size() - 2);
    const auto path = fs::absolute(path_utf8(value));
    if (lower(path.extension().string()) != ".exe" || !fs::is_regular_file(path))
        throw Error("Select an existing Blender .exe");
    return path;
}
std::string result_file(const fs::path &file)
{
    if (fs::file_size(file) > 65536)
        throw Error("Blender result exceeds 64 KiB");
    auto bytes = read_file(file);
    return std::string(bytes.begin(), bytes.end());
}
void wait_probe(const BlenderTransfer &probe, std::uint32_t pid, const std::atomic_bool &cancel)
{
    auto process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, pid);
    struct Close
    {
        HANDLE h;
        ~Close()
        {
            if (h)
                CloseHandle(h);
        }
    } close{process};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    for (;;)
    {
        const auto status = probe.directory / "probe-result.json";
        if (fs::is_regular_file(status))
        {
            auto text = result_file(status);
            if (std::regex_search(text, std::regex("\\\"ok\\\"\\s*:\\s*true")))
                return;
            throw Error("The Blender add-on did not pass the test: " + text);
        }
        if (cancel)
        {
            if (process)
                TerminateProcess(process, 23);
            throw Error("The add-on test was cancelled");
        }
        if (std::chrono::steady_clock::now() > deadline)
        {
            if (process)
                TerminateProcess(process, 23);
            throw Error("Blender did not answer in time. Start it once by hand, then test again.");
        }
        if (process && WaitForSingleObject(process, 0) == WAIT_OBJECT_0)
        {
            if (fs::is_regular_file(status))
                continue;
            throw Error("Blender closed before the test was done. Check that Program is a working blender.exe.");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}
struct Disabled
{
    explicit Disabled(bool disabled) { ImGui::BeginDisabled(disabled); }
    ~Disabled() { ImGui::EndDisabled(); }
};
void help(const char *text)
{
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("%s", text);
}
std::string leaf(const std::string &name)
{
    auto slash = name.find_last_of("/\\");
    return slash == std::string::npos ? name : name.substr(slash + 1);
}
// Section heading: a rule across the column, the title, and an optional right-aligned note.
void heading(const char *text, const std::string &note = {}, ImU32 note_color = 0, bool rule = true)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    auto *draw = ImGui::GetWindowDrawList();
    if (rule)
    {
        const float y = ImGui::GetCursorScreenPos().y + m.space_xs;
        const float x = ImGui::GetWindowPos().x;
        draw->AddLine({x, y}, {x + ImGui::GetWindowWidth(), y}, t.line, 1);
        ImGui::Dummy({0, m.space_s + m.space_xs});
    }
    ui::push_font_semibold();
    ImGui::TextUnformatted(text);
    ui::pop_font();
    if (!note.empty())
    {
        const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
        ui::push_font_small();
        const ImVec2 size = ImGui::CalcTextSize(note.c_str());
        const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        ui::text_fit(draw, {std::max(hi.x + m.space_s, right - size.x), lo.y + (hi.y - lo.y - size.y) * .5f}, right,
                     note_color ? note_color : t.dim, note.c_str());
        ui::pop_font();
    }
    ImGui::Dummy({0, m.space_xs});
}
// Dim label in a column proportional to the available width, then the next item fills the row.
void row_label(const char *label)
{
    const auto &m = ui::met();
    const float x = ImGui::GetCursorPosX(),
                width = std::max(std::min(m.label_w, ImGui::GetContentRegionAvail().x * .4f),
                                 ImGui::CalcTextSize(label).x + m.space_s);
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(ui::tok().dim));
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    ImGui::SameLine(x + width);
    ImGui::SetNextItemWidth(-FLT_MIN);
}
const char *const mode_names[]{"Model only", "Weapon viewmodel", "Animations only"};
const char *const mode_notes[]{"Mesh with its own rig", "Strip and merge into arms", "Rig and motion, no mesh"};
const char *const merge_label = "Merge into arms rig, strip shared bones";
float word_width(const char *text)
{
    float widest = 0;
    for (const char *p = text; *p;)
    {
        const char *e = p;
        while (*e && *e != ' ')
            ++e;
        widest = std::max(widest, ImGui::CalcTextSize(p, e).x);
        p = *e ? e + 1 : e;
    }
    return widest;
}
float text_semibold(const char *text)
{
    ui::push_font_semibold();
    const float w = ImGui::CalcTextSize(text).x;
    ui::pop_font();
    return w;
}
float text_small(const char *text)
{
    ui::push_font_small();
    const float w = ImGui::CalcTextSize(text).x;
    ui::pop_font();
    return w;
}
// Checkbox whose label wraps inside the column; the text toggles it too.
bool wrapped_checkbox(const char *id, const char *label, bool &on)
{
    bool changed = ImGui::Checkbox(id, &on);
    ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::AlignTextToFramePadding();
    ImGui::TextWrapped("%s", label);
    if (ImGui::IsItemClicked())
    {
        on = !on;
        changed = true;
    }
    return changed;
}
}
struct ImGuiBlenderPanel::Impl
{
    bool busy = false, rotate = false, merge = true, bake = false, refresh = false, blender_tab = false, dock = false;
    int format = 0, connection = -1, frame = -1;
    std::optional<int> chosen_mode; // explicit Send as choice; otherwise derived from the model
    BlenderLayout layout = BlenderLayout::panel;
    fs::path settings;
    std::string executable, output, status, error;
    BlenderPanelContext context;
    std::set<std::string> checked;
    std::string base_key;
    std::optional<std::string> preview;
    std::optional<unsigned> lod, skin;
    bool shown_bodies = true, model_row = true;
    struct Group
    {
        std::string name;
        std::shared_ptr<const ModelPreview> model;
        unsigned lod = 0, skin = 0;
        std::map<unsigned, unsigned> bodies;
        bool model_row = true;
        struct Clip
        {
            BlenderAnimationEntry entry;
            bool include = true;
        };
        std::vector<Clip> clips;
        std::optional<BlenderAnimationEntry> base;
    };
    std::vector<Group> pinned;
    struct Job
    {
        std::atomic_bool done{false}, cancel{false};
        std::atomic_int connection{-1};
        std::string status, error;
    };
    std::shared_ptr<Job> job;
    std::thread worker;
    ~Impl()
    {
        if (job)
            job->cancel = true;
        if (worker.joinable())
            worker.join();
    }
    template <class Action> void run(std::string what, Action action)
    {
        if (busy)
            return;
        auto work = std::make_shared<Job>();
        job = work;
        busy = true;
        error.clear();
        try
        {
            worker = std::thread([work, what = std::move(what), action = std::move(action)] {
                rsr::job_log::Job log("blender", what, &work->cancel);
                try
                {
                    work->status = action(*work);
                }
                catch (const std::exception &e)
                {
                    work->error = e.what();
                    log.fail(work->error);
                }
                work->done.store(true, std::memory_order_release);
            });
        }
        catch (...)
        {
            busy = false;
            job.reset();
            throw;
        }
    }
    std::optional<std::string> collect()
    {
        if (!job || !job->done.load(std::memory_order_acquire))
            return {};
        if (worker.joinable())
            worker.join();
        busy = false;
        status = std::move(job->status);
        error = std::move(job->error);
        if (job->connection >= 0)
            connection = job->connection;
        job.reset();
        return error.empty() ? std::optional<std::string>(status) : std::optional<std::string>("Blender: " + error);
    }
    fs::path bridge() const { return settings / "blender-bridge"; }
    fs::path parent() const
    {
        if (output.empty())
            throw Error("Choose a Blender transfer output folder");
        return fs::absolute(path_utf8(output));
    }
    fs::path fresh(const char *prefix) const
    {
        return parent() /
               (std::string(prefix) + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    }
    template <class F> void guard(F f)
    {
        try
        {
            f();
        }
        catch (const std::exception &e)
        {
            error = e.what();
        }
    }
    void persist()
    {
        auto exe = valid_executable(executable);
        if (settings.empty())
            throw Error("Blender settings storage is not configured");
        executable = path_text(exe, false);
        save_path(settings / "blender-executable.txt", executable);
        status = "Blender program saved";
        error.clear();
    }
    void persist_output()
    {
        if (settings.empty())
            throw Error("Blender settings storage is not configured");
        save_path(settings / "blender-transfer.txt", output);
        status = "Transfer folder saved";
        error.clear();
    }
    void save_preferences()
    {
        if (settings.empty())
            return;
        std::ostringstream out;
        out << "layout=" << int(layout) << "\ntab=" << blender_tab << "\nformat=" << format << "\nrotate=" << rotate
            << "\nbake=" << bake << "\nmerge=" << merge << '\n';
        guard([&] { save_path(settings / "blender-panel.ini", out.str()); });
    }
    void load_preferences()
    {
        const auto file = settings / "blender-panel.ini";
        if (!fs::is_regular_file(file) || fs::file_size(file) > 4096)
            return;
        const auto bytes = read_file(file);
        std::istringstream in(std::string(bytes.begin(), bytes.end()));
        std::string line;
        while (std::getline(in, line))
        {
            const auto eq = line.find('=');
            if (eq == std::string::npos)
                continue;
            const auto key = line.substr(0, eq);
            const int value = std::atoi(line.c_str() + eq + 1);
            if (key == "layout" && value >= 0 && value <= 2)
                layout = BlenderLayout(value);
            else if (key == "tab")
                blender_tab = value != 0;
            else if (key == "format")
                format = value ? 1 : 0;
            else if (key == "rotate")
                rotate = value != 0;
            else if (key == "bake")
                bake = value != 0;
            else if (key == "merge")
                merge = value != 0;
        }
    }

    int mode() const { return chosen_mode.value_or(context.viewmodel ? 1 : 0); }
    const std::vector<BlenderAnimationEntry> &entries() const
    {
        static const std::vector<BlenderAnimationEntry> none;
        return context.animations ? *context.animations : none;
    }
    const BlenderAnimationEntry *find(const std::string &key) const
    {
        for (const auto &e : entries())
            if (e.key == key)
                return &e;
        return nullptr;
    }
    bool is_pinned() const
    {
        return std::any_of(pinned.begin(), pinned.end(), [&](const Group &g) { return g.model == context.model; });
    }
    unsigned view_lod() const { return lod.value_or(context.lod); }
    unsigned view_skin() const { return skin.value_or(context.skin); }
    Group current() const
    {
        Group g;
        if (!context.model)
            return g;
        g.model = context.model;
        g.name = leaf(g.model->name);
        g.lod = view_lod();
        g.skin = view_skin();
        if (shown_bodies)
            g.bodies = context.bodies;
        g.model_row = model_row;
        if (!checked.empty())
            for (const auto &e : entries())
                if (checked.contains(e.key))
                {
                    auto copy = e;
                    if (e.key == context.animation_key && context.animation)
                    {
                        auto clip = context.animation;
                        copy.load = [clip] {
                            return clip;
                        };
                    }
                    g.clips.push_back({std::move(copy), true});
                }
        if (const auto *b = find(base_key))
            g.base = *b;
        else if (context.base_animation)
        {
            auto clip = context.base_animation;
            g.base = BlenderAnimationEntry{"preview", "As previewed", {}, false, [clip] {
                                               return clip;
                                           }};
        }
        return g;
    }
    std::vector<Group> groups() const
    {
        std::vector<Group> out;
        if (layout != BlenderLayout::side)
            out = pinned;
        if (current_listed())
            out.push_back(current());
        return out;
    }
    // Same membership as groups(), counted in place: runs every frame, so no group or clip copies.
    bool current_listed() const { return context.model && (layout == BlenderLayout::side || !is_pinned()); }
    bool any_group() const { return (layout != BlenderLayout::side && !pinned.empty()) || current_listed(); }
    std::pair<std::size_t, std::size_t> counts() const
    {
        std::size_t models = 0, clips = 0;
        const int what = mode();
        if (layout != BlenderLayout::side)
            for (const auto &g : pinned)
            {
                models += what != 2 && g.model_row;
                if (what != 0)
                    for (const auto &c : g.clips)
                        clips += c.include;
            }
        if (current_listed())
        {
            models += what != 2 && model_row;
            if (what != 0 && !checked.empty())
                for (const auto &e : entries())
                    clips += checked.contains(e.key);
        }
        return {models, clips};
    }
    bool can_send() const
    {
        auto [m, a] = counts();
        return !busy && (mode() == 2 ? a > 0 : m > 0);
    }

    void transfer(bool send, bool probeOnly)
    {
        const int what = mode();
        auto list = probeOnly ? std::vector<Group>{} : groups();
        if (!probeOnly && !can_send())
            throw Error(what == 2 ? "Check at least one animation" : "Select a model in ReSearch first");
        BlenderTransferOptions options;
        options.rotate_x_90 = rotate;
        options.merge_weapon = what != 2 && merge;
        options.bake_delta_reference = bake;
        options.format = format ? BlenderFormat::cast : BlenderFormat::smd;
        const auto base = parent();
        fs::create_directories(base);
        const auto workdir = fresh(probeOnly ? "Blender-Probe-" : "Blender-Transfer-");
        const auto executablePath = send || probeOnly ? valid_executable(executable) : fs::path{};
        const auto pipe = bridge();
        run(probeOnly ? "test the Blender add-on" : send ? "send to Blender" : "export for Blender",
            [list = std::move(list), options, workdir, executablePath, pipe, send, probeOnly, what](Job &work) {
            if (send || probeOnly)
            {
                auto probe = prepare_blender_probe(workdir.string() + "-probe", options.format);
                auto pid = launch_blender_transfer(executablePath, probe, true);
                wait_probe(probe, pid, work.cancel);
                if (probeOnly)
                    return std::string("The Blender add-on works for ") +
                           (options.format == BlenderFormat::cast ? "CAST" : "SMD");
            }
            std::vector<BlenderTransferAsset> assets;
            for (const auto &g : list)
            {
                if (what != 2 && g.model_row)
                    assets.push_back({g.name, g.model, {}, {}, g.bodies, g.lod, g.skin});
                if (what == 0)
                    continue;
                std::shared_ptr<const AnimationClip> pose;
                for (const auto &c : g.clips)
                {
                    if (!c.include)
                        continue;
                    if (work.cancel)
                        throw Error("Blender transfer cancelled before export");
                    auto clip = c.entry.load();
                    if (!clip)
                        throw Error("Animation " + c.entry.name + " could not be loaded");
                    std::shared_ptr<const AnimationClip> under;
                    if (animation_info(*clip).delta && g.base)
                    {
                        if (!pose)
                            pose = g.base->load();
                        under = pose;
                    }
                    assets.push_back({leaf(c.entry.name), g.model, clip, under, g.bodies, g.lod, g.skin});
                }
            }
            if (work.cancel)
                throw Error("Blender transfer cancelled before export");
            BlenderConnectionStatus connected;
            if (send)
            {
                connected = ensure_blender_connection(executablePath, pipe);
                work.connection = connected.open ? 1 : 0;
            }
            auto transfer = prepare_blender_transfer(workdir, assets, options);
            if (send)
            {
                if (work.cancel)
                    throw Error("Blender transfer exported; import cancelled. Files: " + path_text(workdir));
                if (!connected.inbox.empty())
                    queue_blender_transfer(connected.inbox, transfer);
                else if (connected.open)
                    throw Error("Blender is open but its receiver did not connect. Exported files: " +
                                path_text(workdir));
                else
                    launch_blender_transfer(executablePath, transfer, false, pipe);
            }
            std::string result = (send ? "Requested Blender import; observe import-result.json. Files: "
                                       : "Exported Blender transfer: ") +
                                 path_text(workdir);
            for (const auto &warning : transfer.warnings)
                result += '\n' + warning;
            return result;
        });
    }
    void refresh_connection()
    {
        auto exe = valid_executable(executable), pipe = bridge();
        run("look for Blender", [exe, pipe](Job &work) {
            auto connected = ensure_blender_connection(exe, pipe);
            work.connection = connected.open ? 1 : 0;
            return connected.open ? std::string("Blender is connected.")
                                  : std::string("No open Blender project. Sending launches a connected Blender.");
        });
    }
    void launch()
    {
        auto exe = valid_executable(executable), pipe = bridge();
        run("start Blender", [exe, pipe](Job &) {
            auto now = blender_connection_status(exe, pipe);
            if (now.open)
                throw Error("Blender is already open; refresh its connection instead");
            launch_blender_connection(exe, pipe);
            return std::string("Launched Blender with the receiver; wait for its window before sending.");
        });
    }
    bool visible() const { return layout == BlenderLayout::dock ? dock : blender_tab; }
    bool settings_open = false, settings_focus = false;
    void pending_refresh()
    {
        if (refresh && !busy)
        {
            refresh = false;
            if (!executable.empty() && !settings.empty())
                guard([&] { refresh_connection(); });
        }
    }
    // Once per frame, whichever surface draws first.
    void begin()
    {
        if (ImGui::GetFrameCount() == frame)
            return;
        frame = ImGui::GetFrameCount();
        pending_refresh();
        if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Enter) && can_send())
            guard([&] { transfer(true, false); });
    }

    void send_as(bool stacked)
    {
        heading("Send as", {}, 0, false);
        const auto &names = mode_names;
        const auto &notes = mode_notes;
        const auto &m = ui::met();
        const auto &t = ui::tok();
        const float gap = m.space_s, pad = m.space_m;
        // Stack the cards when any word would have to break inside a side-by-side card.
        for (int i = 0; i < 3 && !stacked; ++i)
        {
            ui::push_font_semibold();
            float widest = word_width(names[i]);
            ui::pop_font();
            ui::push_font_small();
            widest = std::max(widest, word_width(notes[i]));
            ui::pop_font();
            stacked = widest > (ImGui::GetContentRegionAvail().x - 2 * gap) / 3 - 2 * pad;
        }
        const float w = stacked ? ImGui::GetContentRegionAvail().x : (ImGui::GetContentRegionAvail().x - 2 * gap) / 3,
                    wrap = w - 2 * pad;
        float h = 0;
        for (int i = 0; i < 3; ++i)
        {
            ui::push_font_semibold();
            const float a = ImGui::CalcTextSize(names[i], nullptr, false, wrap).y;
            ui::pop_font();
            ui::push_font_small();
            const float b = ImGui::CalcTextSize(notes[i], nullptr, false, wrap).y;
            ui::pop_font();
            h = std::max(h, a + b + m.space_xs + 2 * pad * .75f);
        }
        const int now = mode();
        for (int i = 0; i < 3; ++i)
        {
            ImGui::PushID(i);
            if (i && !stacked)
                ImGui::SameLine(0, gap);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("mode", {w, h}))
                chosen_mode = i;
            const bool over = ImGui::IsItemHovered(), on = now == i;
            auto *draw = ImGui::GetWindowDrawList();
            const ImVec2 end{at.x + w, at.y + h};
            draw->AddRectFilled(at, end, on ? t.accent_soft : over ? t.hover : t.raised, m.radius_s);
            if (on)
                draw->AddRect(at, end, t.accent, m.radius_s, 0, m.scale);
            ui::push_font_semibold();
            const float used = ImGui::CalcTextSize(names[i], nullptr, false, wrap).y;
            draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {at.x + pad, at.y + pad * .75f}, t.text, names[i],
                          nullptr, wrap);
            ui::pop_font();
            ui::push_font_small();
            draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {at.x + pad, at.y + pad * .75f + used + m.space_xs},
                          on ? t.text : t.dim, notes[i], nullptr, wrap);
            ui::pop_font();
            if (stacked && i < 2)
                ImGui::Dummy({0, gap - ImGui::GetStyle().ItemSpacing.y});
            ImGui::PopID();
        }
    }
    void model_section(bool rule = true)
    {
        heading("Model", {}, 0, rule);
        if (!context.model)
        {
            ImGui::TextDisabled("Select a model in ReSearch");
            return;
        }
        Disabled off(mode() == 2);
        const auto &model = *context.model;
        std::set<unsigned> lods;
        for (const auto &mesh : model.submeshes)
            lods.insert(mesh.lod);
        if (lods.empty())
            lods.insert(0);
        row_label("LOD");
        if (ImGui::BeginCombo("##blender-lod", ("LOD " + std::to_string(view_lod())).c_str()))
        {
            for (auto value : lods)
                if (ImGui::Selectable(("LOD " + std::to_string(value)).c_str(), value == view_lod()))
                    lod = value;
            ImGui::EndCombo();
        }
        auto skinName = [&](unsigned value) {
            return value < model.skin_names.size() && !model.skin_names[value].empty() ? model.skin_names[value]
                   : value                                                             ? "Skin " + std::to_string(value)
                                                                                       : std::string("Default");
        };
        const unsigned skins = unsigned(std::max<std::size_t>(1, model.skin_families.size()));
        row_label("Skin");
        if (ImGui::BeginCombo("##blender-skin", skinName(view_skin()).c_str()))
        {
            for (unsigned value = 0; value < skins; ++value)
            {
                ImGui::PushID(int(value));
                if (ImGui::Selectable(skinName(value).c_str(), value == view_skin()))
                    skin = value;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        const char *bodies[]{"Default", "As shown in preview"};
        int shown = shown_bodies;
        row_label("Bodygroups");
        if (ImGui::Combo("##blender-bodies", &shown, bodies, 2))
            shown_bodies = shown != 0;
        help("Default exports body model 0 of every bodygroup.");
    }
    void merge_section()
    {
        heading("Weapon merge");
        Disabled off(mode() == 2);
        if (wrapped_checkbox("##merge", merge_label, merge))
            save_preferences();
        help("ReSource Weapon Rig Tools strips the bones the arms rig already has and merges the weapon into it.");
    }
    void base_pose(bool compact)
    {
        const auto *base = find(base_key);
        const std::string label = base                     ? leaf(base->name)
                                  : context.base_animation ? leaf(animation_info(*context.base_animation).name)
                                                           : "Rig reference pose";
        if (compact)
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("Base pose");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
        }
        else
            row_label("Base pose");
        if (ImGui::BeginCombo("##blender-base", label.c_str()))
        {
            if (ImGui::Selectable("As previewed", base_key.empty()))
                base_key.clear();
            std::vector<const BlenderAnimationEntry *> bases;
            for (const auto &e : entries())
                if (!e.delta && e.blocker.empty())
                    bases.push_back(&e);
            ImGuiListClipper clip;
            clip.Begin(int(bases.size()));
            while (clip.Step())
                for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
                {
                    ImGui::PushID(bases[i]->key.c_str());
                    if (ImGui::Selectable(leaf(bases[i]->name).c_str(), bases[i]->key == base_key))
                        base_key = bases[i]->key;
                    ImGui::PopID();
                }
            ImGui::EndCombo();
        }
        help("Additive animations are baked on top of this pose.");
    }
    void animation_section()
    {
        heading("Animations",
                entries().empty() ? std::string("No sequences") : std::to_string(checked.size()) + " checked below");
        Disabled off(mode() == 0);
        base_pose(false);
    }
    void animation_column()
    {
        heading("Animations", std::to_string(checked.size()) + " of " + std::to_string(entries().size()), 0, false);
        Disabled off(mode() == 0);
        const auto &m = ui::met();
        const float below = 2 * ImGui::GetFrameHeightWithSpacing() + m.space_xs;
        if (ImGui::BeginChild(
                "##blender-clips",
                {0, std::max(4 * ImGui::GetFrameHeightWithSpacing(), ImGui::GetContentRegionAvail().y - below)},
                ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar))
        {
            if (entries().empty())
                ImGui::TextDisabled("No sequences for this model");
            ImGuiListClipper clip;
            clip.Begin(int(entries().size()));
            while (clip.Step())
                for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
                {
                    const auto &e = entries()[i];
                    ImGui::PushID(e.key.c_str());
                    Disabled blocked(!e.blocker.empty());
                    bool on = checked.contains(e.key);
                    if (ImGui::Checkbox("##on", &on))
                    {
                        if (on)
                            checked.insert(e.key);
                        else
                            checked.erase(e.key);
                    }
                    help("Send to Blender");
                    ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
                    ImGui::AlignTextToFramePadding();
                    const std::string name = leaf(e.name);
                    if (ImGui::Selectable(
                            name.c_str(), e.key == context.animation_key, 0,
                            {std::max(ImGui::CalcTextSize(name.c_str()).x, ImGui::GetContentRegionAvail().x), 0}))
                        preview = e.key;
                    help(e.blocker.empty() ? e.name.c_str() : e.blocker.c_str());
                    ImGui::PopID();
                }
        }
        ImGui::EndChild();
        ImGui::Dummy({0, m.space_xs});
        if (ui::link_button("Select all"))
        {
            checked.clear();
            for (const auto &e : entries())
                if (e.blocker.empty())
                    checked.insert(e.key);
        }
        ImGui::SameLine();
        if (ui::link_button("Clear checks"))
            checked.clear();
        base_pose(true);
    }
    void export_section(bool rule)
    {
        heading("Export", {}, 0, rule);
        const char *formats[]{"SMD", "CAST"};
        row_label("Format");
        if (ui::segmented("blender-format", &format, formats, 2))
            save_preferences();
        help("SMD needs Blender Source Tools. CAST needs the CAST add-on.");
        const bool merging = mode() != 2 && merge;
        if (ImGui::Checkbox(merging ? "Rotate unmerged models +90 degrees X###rotate"
                                    : "Rotate +90 degrees X and apply###rotate",
                            &rotate))
            save_preferences();
        help(
            merging
                ? "Merged weapons follow the arms rig and are not rotated. Only models that stay unmerged rotate once "
                  "after import."
                : "Turns the model upright once after import.");
        if (ImGui::Checkbox("Bake delta reference", &bake))
            save_preferences();
        help("Lets additive animations export without a base pose.");
    }
    void path_row(const char *label, const char *id, const char *hint, std::string &value, bool folder)
    {
        const auto &m = ui::met();
        ImGui::PushID(id);
        row_label(label);
        ui::push_font_semibold();
        const float browse = ImGui::CalcTextSize("Browse").x + 2 * m.space_l;
        ui::pop_font();
        ImGui::SetNextItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x - browse - m.space_s));
        const bool enter = ui::path_input("##path", hint, &value, ImGuiInputTextFlags_EnterReturnsTrue);
        const bool edited = ImGui::IsItemDeactivatedAfterEdit();
        help(folder ? "The files for Blender are written here, each time in a new folder."
                    : "The Blender installation that has the importer add-on.");
        if (enter || edited)
            guard([&] { folder ? persist_output() : persist(); });
        ImGui::SameLine(0, m.space_s);
        if (ui::secondary_button("Browse", ui::Icon::None, {browse, ImGui::GetFrameHeight()}))
            guard([&] {
                if (folder)
                {
                    auto path = folder_dialog();
                    if (!path.empty())
                    {
                        value = path_text(path, false);
                        persist_output();
                    }
                }
                else
                {
                    auto path = executable_dialog();
                    if (!path.empty())
                    {
                        value = path_text(path, false);
                        persist();
                    }
                }
            });
        ImGui::PopID();
    }
    void blender_section(bool compact)
    {
        const ui::Tone tone = connection < 0 ? ui::Tone::Warn : connection ? ui::Tone::Ok : ui::Tone::Dim;
        heading("Blender",
                connection < 0 ? "Not checked"
                : connection   ? "Connected"
                               : "No open project",
                ui::tone_color(tone));
        Disabled off(busy);
        path_row("Program", "blender-executable", "Path to blender.exe", executable, false);
        path_row("Transfer", "blender-transfer", "Transfer folder", output, true);
        const float gap = ui::met().space_s;
        const char *launchLabel = compact ? "Launch" : "Launch Blender";
        // Buttons flow onto the next line when the panel is too narrow for them.
        auto next = [&](const char *label) {
            if (ImGui::GetItemRectMax().x + gap + text_semibold(label) + 2 * ui::met().space_l <=
                ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x)
                ImGui::SameLine(0, gap);
        };
        if (ui::secondary_button("Test add-on"))
            guard([&] { transfer(false, true); });
        help("Starts Blender in the background to see if its importer add-on works.");
        next("Refresh");
        if (ui::secondary_button("Refresh"))
            guard([&] { refresh_connection(); });
        help("Looks for a Blender window that was opened with \"Launch Blender\".");
        next(launchLabel);
        if (ui::secondary_button(launchLabel))
            guard([&] { launch(); });
        help("Opens Blender, ready to receive models.");
    }
    void list_section(bool rule)
    {
        const auto [models, clips] = counts();
        heading("Ready to send",
                std::to_string(models) + (models == 1 ? " model, " : " models, ") + std::to_string(clips) +
                    (clips == 1 ? " animation" : " animations"),
                0, rule);
        const int what = mode();
        const auto &m = ui::met();
        auto row = [&](const std::string &name, const char *kind, ui::Tone tone, bool &on) {
            const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {ImGui::GetStyle().FramePadding.x, m.space_xs});
            const bool changed = wrapped_checkbox(("##" + name).c_str(), name.c_str(), on);
            ImGui::PopStyleVar();
            ui::push_font_small();
            const float chip = ImGui::CalcTextSize(kind).x + 2 * m.space_s;
            ui::pop_font();
            ImGui::SameLine();
            if (ImGui::GetCursorPosX() + chip <= right + .5f)
                ImGui::SetCursorPosX(right - chip);
            else
            {
                ImGui::NewLine();
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetFrameHeight() +
                                     ImGui::GetStyle().ItemInnerSpacing.x);
            }
            ui::chip(kind, tone);
            return changed;
        };
        if (!any_group())
            ImGui::TextDisabled("Select a model in ReSearch, then add it here");
        int id = 0;
        for (auto &g : pinned)
        {
            ImGui::PushID(id++);
            if (what != 2)
                row(g.name, what == 1 ? "Weapon" : "Model", ui::Tone::Accent, g.model_row);
            if (what != 0)
                for (auto &c : g.clips)
                {
                    ImGui::PushID(c.entry.key.c_str());
                    row(leaf(c.entry.name), "Animation", ui::Tone::Neutral, c.include);
                    ImGui::PopID();
                }
            ImGui::PopID();
        }
        if (context.model && !is_pinned())
        {
            ImGui::PushID("current");
            const auto g = current();
            if (what != 2)
                row(g.name, what == 1 ? "Weapon" : "Model", ui::Tone::Accent, model_row);
            if (what != 0)
                for (const auto &c : g.clips)
                {
                    ImGui::PushID(c.entry.key.c_str());
                    bool on = true;
                    if (row(leaf(c.entry.name), "Animation", ui::Tone::Neutral, on))
                        checked.erase(c.entry.key);
                    ImGui::PopID();
                }
            ImGui::PopID();
        }
        ImGui::Dummy({0, m.space_xs});
        if (ui::secondary_button("Add selected asset", ui::Icon::None, {0, 0}, context.model && !is_pinned()))
        {
            auto g = current();
            pinned.push_back(std::move(g));
        }
        help("Keeps this asset and its checked animations in the list while you select another.");
        ImGui::SameLine(0, m.space_s);
        if (ui::secondary_button("Clear", ui::Icon::None, {0, 0}, !pinned.empty() || !checked.empty() || !model_row))
        {
            pinned.clear();
            checked.clear();
            model_row = true;
        }
    }
    struct NameWidth
    {
        // Held, not a raw address: a freed list reallocated at the same address must not hit the cache.
        std::shared_ptr<const std::vector<BlenderAnimationEntry>> list;
        float font = -1, frame = -1, width = 0;
    };
    mutable NameWidth names_measured;
    // Narrowest width at which each dock column shows its content without clipping.
    std::array<float, 4> dock_minimums() const
    {
        const auto &m = ui::met();
        const auto &s = ImGui::GetStyle();
        const float pad = 2 * m.space_m, box = ImGui::GetFrameHeight();
        std::array<float, 4> w{};
        for (int i = 0; i < 3; ++i)
            w[0] = std::max({w[0], text_semibold(mode_names[i]) + pad, text_small(mode_notes[i]) + pad});
        w[1] = std::max(ImGui::CalcTextSize("Bodygroups").x + m.space_s + ImGui::CalcTextSize("As shown in preview").x +
                            box + 2 * s.FramePadding.x,
                        box + s.ItemInnerSpacing.x + word_width(merge_label));
        // The animation list is immutable per context; measure its names once per list and font size.
        if (names_measured.list != context.animations || names_measured.font != ImGui::GetFontSize() ||
            names_measured.frame != box + s.ItemInnerSpacing.x)
        {
            float name = ImGui::CalcTextSize("No sequences for this model").x;
            for (const auto &e : entries())
                name = std::max(name, box + s.ItemInnerSpacing.x + ImGui::CalcTextSize(leaf(e.name).c_str()).x);
            names_measured = {context.animations, ImGui::GetFontSize(), box + s.ItemInnerSpacing.x, name};
        }
        w[2] = names_measured.width + s.ScrollbarSize;
        w[3] = std::max(text_semibold("Test add-on") + text_semibold("Refresh") + text_semibold("Launch") +
                            6 * m.space_l + 2 * m.space_s,
                        box + s.ItemInnerSpacing.x +
                            std::max(ImGui::CalcTextSize("Rotate +90 degrees X and apply").x,
                                     ImGui::CalcTextSize("Rotate unmerged models +90 degrees X").x)) +
               s.ScrollbarSize;
        for (auto &value : w)
            value += pad;
        return w;
    }
    // Long results (paths, importer notes) scroll in place so they never push controls out of the panel.
    static float message_height(const std::string &s, float wrap)
    {
        return ImGui::CalcTextSize(s.c_str(), nullptr, false, wrap).y;
    }
    static void message(const std::string &s, ImU32 color)
    {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(color));
        if (ImGui::BeginChild("##blender-message", {0, message_height(s, ImGui::GetContentRegionAvail().x)}, 0,
                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
            ImGui::TextWrapped("%s", s.c_str());
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
    }
    float footer_height(float width) const
    {
        const auto &m = ui::met();
        float h = m.button_h * 1.25f + m.button_h + m.space_s + 2 * m.space_m;
        const float wrap = width - 2 * m.pad;
        auto text = [&](const std::string &s) {
            if (!s.empty())
                h += message_height(s, wrap) + m.space_xs;
        };
        if (busy)
            h += ImGui::GetFrameHeight() + m.space_xs;
        else
        {
            text(error);
            if (error.empty())
                text(status);
        }
        return h;
    }
    // Running work with its Cancel link, otherwise the last error or status.
    void activity()
    {
        const auto &t = ui::tok();
        if (busy)
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("Working");
            ImGui::SameLine();
            if (ui::link_button("Cancel") && job)
                job->cancel = true;
            help("Stops this transfer. Your open Blender projects stay open.");
        }
        else if (!error.empty())
            message(error, t.err);
        else if (!status.empty())
            message(status, t.dim);
    }
    void footer()
    {
        const auto &m = ui::met();
        activity();
        if (ui::primary_button("Send to Blender", ui::Icon::None, {-FLT_MIN, m.button_h * 1.25f}, can_send()))
            guard([&] { transfer(true, false); });
        help("Ctrl+Enter");
        ImGui::Dummy({0, m.space_s - ImGui::GetStyle().ItemSpacing.y});
        ui::push_font_semibold();
        const float w = ImGui::CalcTextSize("Export files only").x + 2 * m.space_l;
        ui::pop_font();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, (ImGui::GetContentRegionAvail().x - w) * .5f));
        if (ui::secondary_button("Export files only", ui::Icon::None, {0, 0},
                                 !busy && counts() != std::pair<std::size_t, std::size_t>{0, 0}))
            guard([&] { transfer(false, false); });
        help("Writes the transfer files without opening Blender.");
    }
};
ImGuiBlenderPanel::ImGuiBlenderPanel() : impl_(std::make_unique<Impl>()) {}
ImGuiBlenderPanel::~ImGuiBlenderPanel() = default;
void ImGuiBlenderPanel::configure(const fs::path &directory)
{
    auto &s = *impl_;
    if (s.busy)
        throw Error("Cannot change Blender settings during transfer");
    s.settings = fs::absolute(directory);
    auto file = s.settings / "blender-executable.txt";
    if (fs::is_regular_file(file))
    {
        if (fs::file_size(file) > 131072)
            throw Error("Blender executable preference is excessive");
        auto value = read_file(file);
        s.executable.assign(value.begin(), value.end());
    }
    s.load_preferences();
    const auto folder = s.settings / "blender-transfer.txt";
    if (fs::is_regular_file(folder))
    {
        if (fs::file_size(folder) > 131072)
            throw Error("Blender transfer folder preference is excessive");
        auto value = read_file(folder);
        s.output.assign(value.begin(), value.end());
    }
    if (s.output.empty())
        s.output = path_text(s.settings / "blender-transfers", false);
}
void ImGuiBlenderPanel::set_context(BlenderPanelContext context)
{
    auto &s = *impl_;
    if (context.model != s.context.model)
    {
        s.checked.clear();
        s.base_key.clear();
        s.lod.reset();
        s.skin.reset();
        s.model_row = true;
    }
    s.context = std::move(context);
}
const BlenderPanelContext &ImGuiBlenderPanel::context() const
{
    return impl_->context;
}
void ImGuiBlenderPanel::show()
{
    auto &s = *impl_;
    s.refresh = true;
    if (s.layout == BlenderLayout::dock)
        s.dock = true;
    else if (!s.blender_tab)
    {
        s.blender_tab = true;
        s.save_preferences();
    }
}
void ImGuiBlenderPanel::show_settings()
{
    auto &s = *impl_;
    s.settings_open = s.settings_focus = s.refresh = true;
}
void ImGuiBlenderPanel::draw_settings()
{
    auto &s = *impl_;
    if (!s.settings_open)
        return;
    s.pending_refresh();
    const auto *viewport = ImGui::GetMainViewport();
    const float width = std::min(ImGui::GetFontSize() * 32, viewport->WorkSize.x);
    ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Appearing, {.5f, .5f});
    ImGui::SetNextWindowSizeConstraints({width, 0}, {width, viewport->WorkSize.y});
    if (s.settings_focus)
        ImGui::SetNextWindowFocus();
    s.settings_focus = false;
    if (ImGui::Begin("Blender connection and transfer###blender-settings", &s.settings_open,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse |
                         ImGuiWindowFlags_NoSavedSettings))
    {
        s.blender_section(false);
        s.export_section(true);
        s.merge_section();
        s.activity();
    }
    ImGui::End();
}
BlenderLayout ImGuiBlenderPanel::layout() const
{
    return impl_->layout;
}
void ImGuiBlenderPanel::set_layout(BlenderLayout layout, bool persist)
{
    auto &s = *impl_;
    if (s.layout == layout)
        return;
    const bool was = s.visible();
    s.layout = layout;
    if (layout == BlenderLayout::dock)
        s.dock = was;
    else
        s.blender_tab = s.blender_tab || was;
    if (persist)
        s.save_preferences();
}
bool ImGuiBlenderPanel::tab() const
{
    return impl_->blender_tab;
}
void ImGuiBlenderPanel::set_tab(bool blender, bool persist)
{
    auto &s = *impl_;
    if (s.blender_tab == blender)
        return;
    s.blender_tab = blender;
    if (blender)
        s.refresh = true;
    if (persist)
        s.save_preferences();
}
bool ImGuiBlenderPanel::dock_open() const
{
    return impl_->dock;
}
void ImGuiBlenderPanel::set_dock_open(bool open)
{
    auto &s = *impl_;
    if (open && !s.dock)
        s.refresh = true;
    s.dock = open;
}
bool ImGuiBlenderPanel::visible() const
{
    return impl_->visible();
}
bool ImGuiBlenderPanel::busy() const
{
    return impl_->busy;
}
const std::string &ImGuiBlenderPanel::executable() const
{
    return impl_->executable;
}
bool ImGuiBlenderPanel::checked(const std::string &key) const
{
    return impl_->checked.contains(key);
}
void ImGuiBlenderPanel::set_checked(const std::string &key, bool on)
{
    if (on)
        impl_->checked.insert(key);
    else
        impl_->checked.erase(key);
}
std::size_t ImGuiBlenderPanel::checked_count() const
{
    return impl_->checked.size();
}
void ImGuiBlenderPanel::check_all(bool on)
{
    impl_->checked.clear();
    if (on)
        for (const auto &e : impl_->entries())
            if (e.blocker.empty())
                impl_->checked.insert(e.key);
}
void ImGuiBlenderPanel::draw_side()
{
    auto &s = *impl_;
    s.begin();
    const auto &m = ui::met();
    ImGui::PushID("blender");
    const float footer = s.footer_height(ImGui::GetContentRegionAvail().x);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.pad, m.space_m});
    if (ImGui::BeginChild("##blender-body", {0, -footer}, ImGuiChildFlags_AlwaysUseWindowPadding))
    {
        // The layout choice lives in the panel itself in every layout.
        {
            heading("Layout", {}, 0, false);
            static const char *const layouts[]{"Side panel with send list", "Side panel", "Bottom dock"};
            const int current = int(s.layout);
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##blender-layout", layouts[current]))
            {
                for (int i = 0; i < 3; ++i)
                    if (ImGui::Selectable(layouts[i], i == current) && i != current)
                    {
                        set_layout(BlenderLayout(i));
                        if (BlenderLayout(i) == BlenderLayout::dock)
                            set_dock_open(true);
                    }
                ImGui::EndCombo();
            }
            help(
                "Side panel with send list: everything in this panel. Side panel: the same without the send list. "
                "Bottom dock: options under the preview, the send list here.");
        }
        if (s.layout == BlenderLayout::dock)
            s.list_section(true);
        else
        {
            s.blender_section(false);
            s.send_as(false);
            s.model_section();
            s.merge_section();
            s.animation_section();
            s.export_section(true);
            if (s.layout == BlenderLayout::panel)
                s.list_section(true);
        }
    }
    ImGui::EndChild();
    if (ImGui::BeginChild("##blender-footer", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar))
        s.footer();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopID();
}
void ImGuiBlenderPanel::draw_dock()
{
    auto &s = *impl_;
    s.begin();
    const auto &m = ui::met();
    const auto &t = ui::tok();
    ImGui::PushID("blender-dock");
    auto *draw = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos(), size = ImGui::GetContentRegionAvail();
    draw->AddRectFilled(at, {at.x + size.x, at.y + size.y}, t.panel);
    draw->AddRectFilled(at, {at.x + size.x, at.y + m.strip_h}, t.accent);
    // Approved dock proportions, raised to each column's content minimum. Narrower docks stack sections
    // into fewer full-height columns.
    const auto least = s.dock_minimums();
    const float share[]{.21f, .25f, .17f, .37f};
    struct Column
    {
        std::vector<int> sections;
        float least = 0, share = 0, width = 0;
        bool fixed = false;
    };
    std::vector<Column> columns;
    const std::vector<std::vector<std::vector<int>>> arrangements{
        {{0}, {1}, {2}, {3}}, {{0, 1}, {2}, {3}}, {{0, 1, 3}, {2}}};
    for (const auto &arrangement : arrangements)
    {
        columns.clear();
        float total = 0;
        for (const auto &sections : arrangement)
        {
            Column c{sections};
            for (int i : sections)
            {
                c.least = std::max(c.least, least[i]);
                c.share += share[i];
            }
            total += c.least;
            columns.push_back(std::move(c));
        }
        if (total <= size.x)
            break;
    }
    float total = 0;
    for (const auto &c : columns)
        total += c.least;
    if (total > size.x)
        for (auto &c : columns)
            c.width = size.x * c.least / total;
    else
        for (bool again = true; again;)
        {
            again = false;
            float space = size.x, weight = 0;
            for (const auto &c : columns)
                if (c.fixed)
                    space -= c.least;
                else
                    weight += c.share;
            for (auto &c : columns)
            {
                c.width = c.fixed ? c.least : space * c.share / weight;
                if (!c.fixed && c.width < c.least)
                {
                    c.fixed = true;
                    again = true;
                }
            }
        }
    const float height = size.y - m.strip_h;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, m.space_m});
    float x = at.x;
    const float y = at.y + m.strip_h;
    // Every column but the last can be dragged wider or narrower; the last takes what is left.
    float later = std::min(total, size.x);
    const float fit = total > size.x ? size.x / total : 1.f;
    for (std::size_t n = 0; n < columns.size(); ++n)
    {
        auto &c = columns[n];
        const float room = at.x + size.x - x;
        later -= c.least * fit;
        const std::string pane = "blender.dock." + std::to_string(columns.size()) + "." + std::to_string(n);
        c.width = n + 1 < columns.size() ? ui::pane_edge(pane.c_str(), ui::PaneSide::Left, {x, y}, {room, height},
                                                         c.width, c.least * fit, room - later)
                                         : room;
        x += c.width;
    }
    x = at.x;
    for (std::size_t n = 0; n < columns.size(); ++n)
    {
        const auto &c = columns[n];
        ImGui::SetCursorScreenPos({x, y});
        ImGui::PushID(int(n));
        if (ImGui::BeginChild("column", {c.width, height}, ImGuiChildFlags_AlwaysUseWindowPadding,
                              ImGuiWindowFlags_NoBackground))
            for (int section : c.sections)
            {
                if (section == 0)
                    s.send_as(true);
                else if (section == 1)
                {
                    s.model_section(false);
                    s.merge_section();
                }
                else if (section == 2)
                    s.animation_column();
                else
                {
                    s.export_section(false);
                    s.blender_section(true);
                }
                if (section != c.sections.back())
                    ImGui::Dummy({0, m.space_m});
            }
        ImGui::EndChild();
        ImGui::PopID();
        x += c.width;
        if (n + 1 < columns.size())
            draw->AddLine({x, y}, {x, y + height}, t.line, 1);
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
}
std::optional<std::string> ImGuiBlenderPanel::take_preview()
{
    return std::exchange(impl_->preview, std::nullopt);
}
std::optional<std::string> ImGuiBlenderPanel::update()
{
    return impl_->collect();
}
}
