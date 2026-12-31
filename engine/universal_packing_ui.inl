// Reuses the original authored Asset Packing Tool frontend from modules/packing/main.cpp.
// Only the standalone window/device loop is removed; widgets and workflow are retained.
}
}
#include "engine/ui_thumbnails.hpp"
#include "engine/package_saving.hpp"
#include "foundation/runtime_settings.hpp"
#include "foundation/spawn.hpp"
#include "engine/ui_job_log.hpp"
#include "engine/ui_texture_inspector.hpp"
#include "engine/ui_command_palette.hpp"
#include "foundation/thumbnail_view.hpp"
#include "formats/contextual_export.hpp"
#include "formats/material_texture_slots.hpp"
#include <atomic>
#include <cctype>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <numbers>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
namespace rsr
{
namespace universal_internal
{
#include "foundation/plate_ui.inl"
namespace PackingOriginal
{
PackingJson::Preview jsonSyntaxPreview;
namespace fs = std::filesystem;
using namespace rapidjson;
Document state;
fs::path app, stateFile, requestFile;
HANDLE worker = nullptr, workerJob = nullptr;
DWORD workerId = 0;
/* A process and all it starts belong to 1 job, so none of them outlives RUT, also when RUT crashes. */
bool pk_start(std::wstring &command, HANDLE &process, HANDLE &job, DWORD *id = nullptr)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    job = CreateJobObjectW(nullptr, nullptr);
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits) ||
        !spawn_process(nullptr, command.data(), CREATE_NO_WINDOW, app.c_str(), si, pi, job))
    {
        if (job)
            CloseHandle(job);
        job = nullptr;
        return false;
    }
    CloseHandle(pi.hThread);
    process = pi.hProcess;
    if (id)
        *id = pi.dwProcessId;
    return true;
}
/* Closes both handles; what still runs ends. */
void pk_end(HANDLE &process, HANDLE &job)
{
    if (job)
    {
        TerminateJobObject(job, ::rsr::ui::job_log::kCancelled);
        CloseHandle(job);
    }
    if (process)
        CloseHandle(process);
    process = job = nullptr;
}
std::string workerAction, savedBefore;
/* The build looks for this file: it then stops the packer and puts the output folder back as it was. */
fs::path buildCancelFile()
{
    return stateFile.parent_path() / "cancel-build";
}
bool buildCancelling = false;
/* Both run the packer, so they are in the job list and can be cancelled. */
bool pk_packs()
{
    return workerAction == "build" || workerAction == "change";
}
constexpr char kBuildCancelled[] = "Build cancelled";
void pk_cancel_build()
{
    if (!worker || !pk_packs() || buildCancelling)
        return;
    write(buildCancelFile(), "");
    buildCancelling = true;
}
/* what waits until the list is saved: "new", or "open" with its path */
std::string afterSave, afterSavePath;
bool workerEdit = false;
std::vector<std::string> workerGraphInputs, workerGraphOutputs;
std::map<std::string, std::pair<std::uintmax_t, fs::file_time_type>> workerGraphBefore;
std::string graph_path_key(const std::string &path)
{
    return lower(path_text(fs::absolute(path_utf8(path)).lexically_normal(), false));
}
bool graph_output_changed(const std::string &path)
{
    if (!fs::is_regular_file(path_utf8(path)))
        return false;
    const auto found = workerGraphBefore.find(graph_path_key(path));
    return found == workerGraphBefore.end() ||
           found->second != std::pair{fs::file_size(path_utf8(path)), fs::last_write_time(path_utf8(path))};
}
HANDLE validationProcess = nullptr, validationJob = nullptr;
unsigned long long projectRevision = 0, checkedRevision = 0;
double validationDue = -1;
fs::path validationState, validationRequest;
double seconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
void edited()
{
    ++projectRevision;
    validationDue = seconds() + 0.25;
    if (state.IsObject() && state.HasMember("contents"))
        state["contents"].SetString(""); /* of the list before this edit; the check that is due finds the new one */
}
/* RePackage UI: structRev changes when entries, inspection or package data change (rebuilds derived views). */
std::vector<std::string> pendingAdd; /* adds that arrived while the engine was busy (drops, ReSearch Pack) */
unsigned long long structRev = 1;
double buildStarted = 0;
void pk_on_worker_done(bool build, bool passed);
void pk_on_package_changed(bool passed);
void pk_sync_session();
bool pk_is_manifest(const std::string &path);
bool pk_tutorial_active();

std::vector<std::string> dropped;
int selected = -1;
std::set<unsigned long long> selectedRows;
unsigned long long nextRowId = 1, selectionAnchor = 0;
void ensureRowIds();

int textSize = 19;
float jsonPreviewHeight = 180;
bool jsonHeightDirty = false;
std::string layoutSettingsPath;
bool layoutTest = false;
int layoutChecks = 0;
std::vector<std::string> layoutErrors;
ImVec4 accent(.34f, .57f, .61f, 1), background(.12f, .14f, .17f, 1), panel(.18f, .20f, .24f, 1),
    foreground(.90f, .92f, .94f, 1);
float pk_font_size()
{
    const auto &m = ::rsr::ui::met();
    return textSize <= 15 ? m.type_title : textSize <= 17 ? m.type_small : m.type_body;
}
bool pk_font_picker()
{
    int index = textSize <= 15 ? 0 : textSize <= 17 ? 1 : 2;
    static const char *const sizes[] = {"15", "16", "19"};
    if (!ImGui::Combo("##Text size", &index, sizes, 3))
        return false;
    textSize = index == 0 ? 15 : index == 1 ? 16 : 19;
    return true;
}
void appearance();
std::string status, editFields;
std::string utf8(const std::wstring &w)
{
    if (w.empty())
        return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
std::wstring wide(const std::string &s)
{
    if (s.empty())
        return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}
std::string json(const Value &v)
{
    StringBuffer b;
    PrettyWriter<StringBuffer> w(b);
    v.Accept(w);
    return b.GetString();
}
void write(const fs::path &p, const std::string &s)
{
    std::ofstream f(p, std::ios::binary);
    f << s;
}
void load()
{
    std::ifstream f(stateFile, std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(f)), {});
    Document d;
    d.Parse(s.c_str());
    if (!d.HasParseError() && d.IsObject())
        state.Swap(d);
}
std::string get(const Value &v, const char *k)
{
    return v.HasMember(k) && v[k].IsString() ? v[k].GetString() : "";
}
void set(Value &v, const char *k, const std::string &s)
{
    if (v.HasMember(k) && v[k].IsString() && s == v[k].GetString())
        return;
    edited();
    auto &a = state.GetAllocator();
    if (!v.HasMember(k))
        v.AddMember(Value(k, a), Value(s.c_str(), a), a);
    else
        v[k].SetString(s.c_str(), a);
}
unsigned long long rowId(int index)
{
    return state["entries"][index]["ui_id"].GetUint64();
}
void clearSelection()
{
    selectedRows.clear();
    selectionAnchor = 0;
    selected = -1;
    editFields.clear();
}
void ensureRowIds()
{
    if (!state.HasMember("entries"))
    {
        clearSelection();
        return;
    }
    std::set<unsigned long long> live;
    for (auto &e : state["entries"].GetArray())
        if (e.HasMember("ui_id") && e["ui_id"].IsUint64())
            nextRowId = std::max(nextRowId, e["ui_id"].GetUint64() + 1);
    for (auto &e : state["entries"].GetArray())
    {
        if (!e.HasMember("ui_id"))
            e.AddMember("ui_id", nextRowId++, state.GetAllocator());
        live.insert(e["ui_id"].GetUint64());
    }
    for (auto it = selectedRows.begin(); it != selectedRows.end();)
        if (!live.contains(*it))
            it = selectedRows.erase(it);
        else
            ++it;
    if (!live.contains(selectionAnchor))
        selectionAnchor = 0;
    if (selected < 0 || selected >= int(state["entries"].Size()) || !selectedRows.contains(rowId(selected)))
    {
        selected = -1;
        for (int i = 0; i < int(state["entries"].Size()); ++i)
            if (selectedRows.contains(rowId(i)))
            {
                selected = i;
                break;
            }
    }
}
// Entries from older or hand-written manifests may omit "fields"; show an empty object instead of asserting.
std::string entryFieldsJson(int index)
{
    const auto &e = state["entries"][index];
    return e.HasMember("fields") ? json(e["fields"]) : std::string("{}");
}
/* shown: the entries on the screen in their order there. A range and Select all take only those, because what is taken
   out of the list later must be what the user saw selected. Without it every entry counts. */
void selectRow(int index, bool ctrl, bool shift, const std::vector<int> *shown = nullptr)
{
    ensureRowIds();
    if (index < 0 || index >= int(state["entries"].Size()))
        return;
    auto id = rowId(index);
    int anchor = -1, end = -1;
    const auto entry = [&](int at) { return shown ? (*shown)[at] : at; };
    if (shift && selectionAnchor)
        for (int i = 0; i < (shown ? int(shown->size()) : int(state["entries"].Size())); ++i)
        {
            if (rowId(entry(i)) == selectionAnchor)
                anchor = i;
            if (entry(i) == index)
                end = i;
        }
    if (anchor >= 0 && end >= 0)
    {
        if (!ctrl)
            selectedRows.clear();
        for (int i = std::min(anchor, end); i <= std::max(anchor, end); ++i)
            selectedRows.insert(rowId(entry(i)));
    }
    else
    {
        if (!ctrl)
            selectedRows.clear();
        if (ctrl && selectedRows.contains(id))
            selectedRows.erase(id);
        else
            selectedRows.insert(id);
        selectionAnchor = id;
    }
    selected = index;
    ensureRowIds();
    if (selected >= 0)
        editFields = entryFieldsJson(selected);
    else
        editFields.clear();
}
void selectAllRows(const std::vector<int> *shown = nullptr)
{
    clearSelection();
    ensureRowIds();
    const int count = shown ? int(shown->size()) : int(state["entries"].Size());
    for (int i = 0; i < count; ++i)
        selectedRows.insert(rowId(shown ? (*shown)[i] : i));
    if (count)
    {
        selected = shown ? shown->front() : 0;
        selectionAnchor = rowId(selected);
        editFields = entryFieldsJson(selected);
    }
}
void removeSelectedRows()
{
    ensureRowIds();
    auto &entries = state["entries"];
    for (int i = int(entries.Size()) - 1; i >= 0; --i)
        if (selectedRows.contains(rowId(i)))
            entries.Erase(entries.Begin() + i);
    clearSelection();
    edited();
    ++structRev;
}
void checkControl(const char *);
void tip(const char *s)
{
    checkControl(s);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28);
        ImGui::TextUnformatted(s);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}
void checkControl(const char *name)
{
    if (!layoutTest)
        return;
    ++layoutChecks;
    const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax(), p = ImGui::GetWindowPos();
    float right = p.x + ImGui::GetWindowContentRegionMax().x;
    if (a.x < p.x - 1 || b.x > right + 1)
        layoutErrors.push_back(name);
}
void nextButton(const char *label)
{
    float width = ImGui::CalcTextSize(label).x + 2 * ImGui::GetStyle().FramePadding.x;
    float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= right)
        ImGui::SameLine();
}
bool edit(Value &v, const char *key, float width, const char *hint = "")
{
    // Growable buffer: no fixed 32 KiB copy per frame and no silent truncation of long values.
    std::string b = get(v, key);
    ImGui::SetNextItemWidth(width);
    bool changed = ImGui::InputTextWithHint((std::string("##") + key).c_str(), hint, &b);
    checkControl(key);
    if (changed)
        set(v, key, b);
    return changed;
}
bool input(const char *label, Value &v, const char *key)
{
    ImGui::TextUnformatted(label);
    return edit(v, key, -FLT_MIN);
}
void theme()
{
    auto &st = ImGui::GetStyle();
    auto c = st.Colors;
    auto mix = [](ImVec4 a, ImVec4 b, float t) {
        return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, 1);
    };
    c[ImGuiCol_Text] = foreground;
    c[ImGuiCol_TextDisabled] = mix(background, foreground, .65f);
    c[ImGuiCol_WindowBg] = background;
    c[ImGuiCol_ChildBg] = panel;
    c[ImGuiCol_PopupBg] = panel;
    c[ImGuiCol_FrameBg] = panel;
    c[ImGuiCol_FrameBgHovered] = mix(panel, accent, .30f);
    c[ImGuiCol_FrameBgActive] = mix(panel, accent, .5f);
    for (auto i : {ImGuiCol_Button, ImGuiCol_Header, ImGuiCol_Tab, ImGuiCol_TitleBgActive})
        c[i] = mix(panel, accent, .22f);
    for (auto i : {ImGuiCol_ButtonHovered, ImGuiCol_HeaderHovered, ImGuiCol_TabHovered})
        c[i] = mix(panel, accent, .5f);
    for (auto i : {ImGuiCol_ButtonActive, ImGuiCol_HeaderActive, ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive,
                   ImGuiCol_CheckMark, ImGuiCol_ResizeGripActive})
        c[i] = accent;
    c[ImGuiCol_Border] = mix(panel, foreground, .18f);
    c[ImGuiCol_Separator] = c[ImGuiCol_Border];
    c[ImGuiCol_TableHeaderBg] = panel;
    c[ImGuiCol_TableBorderStrong] = mix(panel, foreground, .35f);
    c[ImGuiCol_TableBorderLight] = mix(panel, foreground, .2f);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(foreground.x, foreground.y, foreground.z, .035f);
    c[ImGuiCol_ScrollbarBg] = background;
    c[ImGuiCol_ScrollbarGrab] = mix(panel, foreground, .22f);
    c[ImGuiCol_ScrollbarGrabHovered] = mix(panel, accent, .5f);
    c[ImGuiCol_TextSelectedBg] = mix(panel, accent, .45f);
    st.WindowPadding = ImVec2(14, 12);
    st.ItemSpacing = ImVec2(8, 7);
    st.FramePadding = ImVec2(8, 5);
    st.FrameRounding = 4;
    st.GrabRounding = 4;
    st.ScrollbarRounding = 4;
}
float luminance(ImVec4 c)
{
    auto linear = [](float v) {
        return v <= .04045f ? v / 12.92f : std::pow((v + .055f) / 1.055f, 2.4f);
    };
    return .2126f * linear(c.x) + .7152f * linear(c.y) + .0722f * linear(c.z);
}
ImVec4 selectionBackground()
{
    return ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive);
}
ImVec4 selectionText(ImVec4 bg)
{
    return luminance(bg) > .179f ? ImVec4(.03f, .03f, .03f, 1) : ImVec4(1, 1, 1, 1);
}
void saveAppearance()
{
    Document d(kObjectType);
    d.AddMember("text_size", textSize, d.GetAllocator());
    d.AddMember("json_preview_height", jsonPreviewHeight, d.GetAllocator());
    for (auto pair : {std::pair{"accent", &accent}, std::pair{"background", &background}, std::pair{"panel", &panel},
                      std::pair{"text", &foreground}})
    {
        Value a(kArrayType);
        for (int i = 0; i < 3; ++i)
            a.PushBack((&pair.second->x)[i], d.GetAllocator());
        d.AddMember(Value(pair.first, d.GetAllocator()), a, d.GetAllocator());
    }
    write(app / L"appearance.json", json(d));
}
void loadAppearance()
{
    std::ifstream f(app / L"appearance.json");
    if (!f)
        return;
    std::string s((std::istreambuf_iterator<char>(f)), {});
    Document d;
    d.Parse(s.c_str());
    if (!d.IsObject())
        return;
    if (d.HasMember("json_preview_height") && d["json_preview_height"].IsNumber())
        jsonPreviewHeight = std::clamp(d["json_preview_height"].GetFloat(), 100.f, 1600.f);
    if (d.HasMember("text_size") && d["text_size"].IsInt())
        textSize = std::clamp(d["text_size"].GetInt(), 14, 32);
    for (auto pair : {std::pair{"accent", &accent}, std::pair{"background", &background}, std::pair{"panel", &panel},
                      std::pair{"text", &foreground}})
        if (d.HasMember(pair.first) && d[pair.first].IsArray() && d[pair.first].Size() == 3)
        {
            auto &a = d[pair.first];
            for (int i = 0; i < 3; ++i)
                if (a[i].IsNumber())
                    (&pair.second->x)[i] = std::clamp(a[i].GetFloat(), 0.f, 1.f);
        }
}
void appearance()
{
    if (layoutTest)
        ImGui::SetNextItemOpen(true, ImGuiCond_Always);
    if (!ImGui::CollapsingHeader("Appearance"))
        return;
    bool changed = false;
    ImGui::TextUnformatted("Text size");
    ImGui::SetNextItemWidth(-FLT_MIN);
    changed |= pk_font_picker();
    if (rsr::aligned_button("Reset text size"))
    {
        textSize = 19;
        changed = true;
    }
    if (changed)
        saveAppearance();
}
std::vector<std::string> pick(bool folder = false, bool save = false, bool multiple = false,
                              const wchar_t *extension = nullptr)
{
    std::vector<std::string> result;
    IFileDialog *dialog = nullptr;
    HRESULT hr = save ? rsr::dialogs::create_save(&dialog)
                      : rsr::dialogs::create_open(&dialog);
    if (FAILED(hr))
        return result;
    DWORD flags;
    dialog->GetOptions(&flags);
    flags |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR;
    if (folder)
        flags |= FOS_PICKFOLDERS;
    else if (!save)
        flags |= FOS_FILEMUSTEXIST;
    if (multiple)
        flags |= FOS_ALLOWMULTISELECT;
    if (save)
        flags |= FOS_OVERWRITEPROMPT;
    dialog->SetOptions(flags);
    if (extension)
    {
        COMDLG_FILTERSPEC filter{extension, extension};
        dialog->SetFileTypes(1, &filter);
        if (save)
            dialog->SetDefaultExtension(L"json");
    }
    if (SUCCEEDED(dialog->Show(nullptr)))
    {
        if (multiple && !save)
        {
            IFileOpenDialog *open = nullptr;
            dialog->QueryInterface(IID_PPV_ARGS(&open));
            IShellItemArray *items = nullptr;
            if (open && SUCCEEDED(open->GetResults(&items)))
            {
                DWORD count;
                items->GetCount(&count);
                for (DWORD i = 0; i < count; ++i)
                {
                    IShellItem *item = nullptr;
                    PWSTR p = nullptr;
                    if (SUCCEEDED(items->GetItemAt(i, &item)))
                    {
                        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)))
                        {
                            result.push_back(utf8(p));
                            CoTaskMemFree(p);
                        }
                        item->Release();
                    }
                }
                items->Release();
            }
            if (open)
                open->Release();
        }
        else
        {
            IShellItem *item = nullptr;
            PWSTR p = nullptr;
            if (SUCCEEDED(dialog->GetResult(&item)))
            {
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)))
                {
                    result.push_back(utf8(p));
                    CoTaskMemFree(p);
                }
                item->Release();
            }
        }
    }
    dialog->Release();
    return result;
}
std::wstring pythonCommand()
{
    return L"\"" + wide(::rsr::python_in_use()) + L"\"";
}
/* The packing code, which the command line uses too. */
fs::path packingScript()
{
    return ::rsr::root() / "modules" / "RePackage" / "packing" / "manifest_core.py";
}
bool pk_tutorial_keep(const char *action, const std::vector<std::string> &paths, const std::string &path);
bool pk_leave_list(const std::string &action, const std::string &path);
void pk_forget_removed();
/* more: puts what only this action needs into the request. */
bool run_with(const std::function<void(Document &)> &more, const char *action, const std::vector<std::string> &paths,
              const std::string &path, bool edit, const char *type, int row);
bool run(const char *action, const std::vector<std::string> &paths = {}, const std::string &path = "",
         bool edit = false, const char *type = nullptr, int row = -1)
{
    return run_with({}, action, paths, path, edit, type, row);
}
bool run_with(const std::function<void(Document &)> &more, const char *action, const std::vector<std::string> &paths,
              const std::string &path, bool edit, const char *type, int row)
{
    if (pk_tutorial_keep(action, paths, path))
        return false;
    if (worker)
    {
        if (!std::strcmp(action, "add"))
            pendingAdd.insert(pendingAdd.end(), paths.begin(), paths.end());
        return false;
    }
    if (!std::strcmp(action, "add") && paths.size() == 1 && path.empty() && pk_is_manifest(paths[0]))
        return run("open", {}, paths[0]);
    if (!std::strcmp(action, "build") && (get(state, "outputDir").empty() || get(state, "name").empty()))
    {
        status = "Enter the package name and choose the output folder in Properties.";
        return false;
    }
    if ((!std::strcmp(action, "new") || (!std::strcmp(action, "open") && !edit)) && !pk_leave_list(action, path))
        return false;
    if (!std::strcmp(action, "new") || (!std::strcmp(action, "open") && !edit))
        pk_forget_removed();
    ++projectRevision;
    validationDue = -1;
    Document request(kObjectType);
    auto &a = request.GetAllocator();
    request.AddMember("action", Value(action, a), a);
    if (edit)
        request.AddMember("edit", true, a);
    if (more)
        more(request);
    if (!std::strcmp(action, "build") || !std::strcmp(action, "change"))
    {
        request.AddMember("packer", Value(effective_pack_tool(::rsr::state()).c_str(), a), a);
        std::error_code ec;
        fs::remove(buildCancelFile(), ec);
        buildCancelling = false;
        request.AddMember("cancel", Value(path_text(buildCancelFile(), false).c_str(), a), a);
    }
    workerAction = action;
    workerEdit = edit;
    savedBefore = get(state, "savedContents");
    if (workerAction == "build")
        buildStarted = seconds();
    workerGraphInputs.clear();
    workerGraphOutputs.clear();
    workerGraphBefore.clear();
    if (workerAction == "build")
    {
        if (state.HasMember("entries") && state["entries"].IsArray())
            for (const auto &entry : state["entries"].GetArray())
            {
                const auto source = get(entry, "source");
                if (!source.empty())
                    workerGraphInputs.push_back(source);
                if (entry.HasMember("companions") && entry["companions"].IsArray())
                    for (const auto &companion : entry["companions"].GetArray())
                        if (companion.IsString())
                            workerGraphInputs.push_back(companion.GetString());
            }
        const auto folder = fs::absolute(path_utf8(get(state, "outputDir")));
        const auto name = get(state, "name");
        for (const auto &extension : {".rpak", ".starmap"})
            workerGraphOutputs.push_back(path_text(folder / path_utf8(name + extension), false));
        for (const auto *key : {"streamFileMandatory", "streamFileOptional"})
        {
            auto reference = get(state, key);
            if (!reference.empty())
            {
                std::replace(reference.begin(), reference.end(), '\\', '/');
                workerGraphOutputs.push_back(path_text(folder / path_utf8(reference).filename(), false));
            }
        }
        for (const auto &output : workerGraphOutputs)
            if (fs::is_regular_file(path_utf8(output)))
                workerGraphBefore.emplace(graph_path_key(output), std::pair{fs::file_size(path_utf8(output)),
                                                                            fs::last_write_time(path_utf8(output))});
        std::sort(workerGraphInputs.begin(), workerGraphInputs.end());
        workerGraphInputs.erase(std::unique(workerGraphInputs.begin(), workerGraphInputs.end()),
                                workerGraphInputs.end());
    }
    if (!paths.empty())
    {
        Value array(kArrayType);
        for (auto &p : paths)
            array.PushBack(Value(p.c_str(), a), a);
        request.AddMember("paths", array, a);
    }
    if (!path.empty())
        request.AddMember("path", Value(path.c_str(), a), a);
    if (type)
        request.AddMember("type", Value(type, a), a);
    if (row >= 0)
        request.AddMember("row", row, a);
    write(stateFile, json(state));
    write(requestFile, json(request));
    std::wstring cmd = pythonCommand() + L" \"" + packingScript().wstring() + L"\" \"" +
                       stateFile.wstring() + L"\" \"" + requestFile.wstring() + L"\"";
    if (!pk_start(cmd, worker, workerJob, &workerId))
    {
        status = "Could not start. Check Python in Settings, then try again.";
        workerAction.clear();
        return false;
    }
    if (pk_packs())
        ::rsr::ui::job_log::started(workerId);
    status = workerAction == "change" ? "Saving the changed package..." : std::string(action) == "build" ? "Building RPAK with RePackage..." : "Updating...";
    return true;
}
void poll()
{
    if (worker && WaitForSingleObject(worker, 0) == WAIT_OBJECT_0)
    {
        DWORD code = 0;
        GetExitCodeProcess(worker, &code);
        pk_end(worker, workerJob);
        const bool cancelled = pk_packs() && code == ::rsr::ui::job_log::kCancelled;
        if (pk_packs())
            ::rsr::ui::job_log::ended(workerId, code);
        if (!code)
            load();
        ensureRowIds();
        /* before the session follows it: a failed action must not count as a new manifest */
        status = cancelled ? kBuildCancelled : code ? "Could not finish. Your list is unchanged." : get(state, "status");
        pk_sync_session();
        ++projectRevision;
        ++structRev;
        if (workerAction == "build" && !cancelled)
        {
            const auto package = get(state, "builtRpak");
            const bool passed = !code && status.starts_with("Built ") && !package.empty() &&
                                graph_output_changed(package) &&
                                (!state.HasMember("errors") || (state["errors"].IsArray() && state["errors"].Empty()));
            std::vector<std::string> outputs;
            if (passed)
            {
                for (const auto &output : workerGraphOutputs)
                    if (graph_output_changed(output))
                        outputs.push_back(output);
                const auto log = get(state, "buildLogPath");
                if (!log.empty())
                {
                    const auto manifest = path_utf8(log).parent_path() / "build.json";
                    if (fs::is_regular_file(manifest))
                        outputs.push_back(path_text(manifest, false));
                }
            }
            universal_record_outputs("packing", "build", workerGraphInputs, outputs, passed ? 0 : 2);
            pk_on_worker_done(true, passed);
        }
        if (workerAction == "change" && !cancelled)
            pk_on_package_changed(!code && !status.starts_with("Error"));
        const bool finished = !code && !status.starts_with("Error");
        if (workerAction == "build" && !cancelled)
            RSR_TUT_EVENT("repackage.build_finished"); /* passed or failed; the next step explains both */
        if (finished && workerAction == "validate")
            RSR_TUT_EVENT("repackage.validated");
        if (finished && workerAction == "discover")
            RSR_TUT_EVENT("repackage.discovered");
        if (finished && workerAction == "save")
            RSR_TUT_EVENT("repackage.saved");
        const bool savedList = finished && workerAction == "save";
        workerAction.clear();
        workerGraphInputs.clear();
        workerGraphOutputs.clear();
        workerGraphBefore.clear();
        if (code)
            validationDue = seconds(); /* the list was not read back, so what is known about it may be old */
        const auto next = std::exchange(afterSave, {}), path = std::exchange(afterSavePath, {});
        if (savedList && !next.empty())
            run(next.c_str(), {}, path);
    }
}
// Dedicated validation snapshots: never reload editable state from a background result.
bool mergeValidation(const Document &result, unsigned long long revision)
{
    if (revision != projectRevision || worker || !result.IsObject())
        return false;
    for (const char *key : {"errors", "issues", "preview", "contents"})
        if (result.HasMember(key))
        {
            if (!state.HasMember(key))
                state.AddMember(Value(key, state.GetAllocator()), Value(), state.GetAllocator());
            state[key].CopyFrom(result[key], state.GetAllocator());
        }
    ++structRev;
    if (result.HasMember("entries") && state.HasMember("entries") &&
        result["entries"].Size() == state["entries"].Size())
        for (SizeType i = 0; i < state["entries"].Size(); ++i)
        {
            auto &current = state["entries"][i];
            auto &validated = result["entries"][i];
            if (get(current, "_path") == get(validated, "_path") && validated.HasMember("inspection"))
            {
                if (validated.HasMember("source"))
                    current["source"].CopyFrom(validated["source"], state.GetAllocator());
                if (!current.HasMember("inspection"))
                    current.AddMember("inspection", Value(), state.GetAllocator());
                current["inspection"].CopyFrom(validated["inspection"], state.GetAllocator());
            }
        }
    return true;
}
void pollValidation()
{
    if (validationProcess && WaitForSingleObject(validationProcess, 0) == WAIT_OBJECT_0)
    {
        DWORD code = 0;
        GetExitCodeProcess(validationProcess, &code);
        pk_end(validationProcess, validationJob);
        bool read = false;
        if (code == 0)
        {
            std::ifstream f(validationState, std::ios::binary);
            std::string text((std::istreambuf_iterator<char>(f)), {});
            Document result;
            result.Parse(text.c_str());
            read = !result.HasParseError();
            if (read)
                mergeValidation(result, checkedRevision);
        }
        if (!read)
            status = "Could not check the package. Press Check to try again.";
    }
    if (worker || validationProcess || validationDue < 0 || seconds() < validationDue || !state.HasMember("entries"))
        return;
    checkedRevision = projectRevision;
    validationDue = -1;
    write(validationState, json(state));
    write(validationRequest, "{\"action\":\"validate\"}");
    std::wstring cmd = pythonCommand() + L" \"" + packingScript().wstring() + L"\" \"" +
                       validationState.wstring() + L"\" \"" + validationRequest.wstring() + L"\"";
    if (!pk_start(cmd, validationProcess, validationJob))
        status = "Could not check the package. Check Python in Settings, then try again.";
}
int selectionSelfTest()
{
    state.SetObject();
    Value entries(kArrayType);
    auto &a = state.GetAllocator();
    for (int i = 0; i < 8; ++i)
    {
        Value e(kObjectType);
        std::string name = "asset" + std::to_string(i);
        e.AddMember("source", Value(name.c_str(), a), a);
        e.AddMember("_path", Value(name.c_str(), a), a);
        e.AddMember("fields", Value(kObjectType), a);
        entries.PushBack(e, a);
    }
    state.AddMember("entries", entries, a);
    int checks = 0;
    auto require = [&](bool ok) {
        ++checks;
        if (!ok)
            throw std::runtime_error("Selection regression failed");
    };
    try
    {
        ensureRowIds();
        selectRow(1, false, false);
        require(selectedRows.size() == 1 && selected == 1);
        selectRow(3, true, false);
        require(selectedRows.size() == 2);
        selectRow(6, false, true);
        require(selectedRows.size() == 4 && selected == 6);
        selectRow(1, true, true);
        require(selectedRows.size() == 6);
        selectRow(3, true, false);
        require(selectedRows.size() == 5 && !selectedRows.contains(rowId(3)));
        selectRow(2, false, false);
        require(selectedRows.size() == 1 && selected == 2);
        selectAllRows();
        require(selectedRows.size() == 8);
        const std::vector<int> shown{6, 1, 4};
        selectAllRows(&shown);
        require(selectedRows == std::set{rowId(1), rowId(4), rowId(6)} && selected == 6);
        selectRow(6, false, false, &shown);
        selectRow(1, false, true, &shown);
        require(selectedRows == std::set{rowId(1), rowId(6)});
        clearSelection();
        require(selectedRows.empty() && selected == -1);
        selectRow(1, false, false);
        selectRow(3, true, false);
        std::string snapshot = json(state);
        state.Parse(snapshot.c_str());
        ensureRowIds();
        require(selectedRows.size() == 2);
        removeSelectedRows();
        require(state["entries"].Size() == 6 && selectedRows.empty());
        require(get(state["entries"][0], "_path") == "asset0" && get(state["entries"][1], "_path") == "asset2");
        selectAllRows();
        removeSelectedRows();
        require(state["entries"].Empty());
        selectAllRows();
        require(selectedRows.empty());
        write(
            app / L"selection-test.json",
            std::string("{\"passed\":true,\"checks\":") + std::to_string(checks) +
                ",\"scope\":\"Single/Ctrl/Shift/Ctrl+Shift, deselection, all/clear, stable IDs across reload, "
                "selective/all removal; no source-file operations\"}");
        return 0;
    }
    catch (const std::exception &e)
    {
        write(app / L"selection-test.json", std::string("{\"passed\":false,\"error\":\"") + e.what() + "\"}");
        return 4;
    }
}
int validationSelfTest()
{
    std::ifstream f(app / L"validation-fixture.json");
    std::string text((std::istreambuf_iterator<char>(f)), {});
    state.Parse(text.c_str());
    if (!state.IsObject())
        return 3;
    validationState = app / L"validation-selftest-state.json";
    validationRequest = app / L"validation-selftest-request.json";
    int checks = 0;
    auto require = [&](bool ok) {
        ++checks;
        if (!ok)
            throw std::runtime_error("Validation regression failed");
    };
    auto finish = [&]() {
        const double deadline = seconds() + 10;
        while (validationProcess && seconds() < deadline)
        {
            Sleep(10);
            pollValidation();
        }
        require(!validationProcess);
    };
    auto validate = [&]() {
        validationDue = seconds() - 1;
        pollValidation();
        require(validationProcess != nullptr);
        finish();
    };
    try
    {
        set(state, "name", "invalid name");
        validate();
        require(!state["errors"].Empty());
        set(state, "name", "fixed_name");
        validationDue = seconds() - 1;
        pollValidation();
        require(validationProcess != nullptr);
        set(state, "name", "new invalid name");
        finish();
        require(get(state, "name") == "new invalid name");
        require(!state["errors"].Empty());
        set(state, "name", "fixed_name");
        validate();
        require(state["errors"].Empty());
        const auto root = get(state, "assetsDir");
        set(state, "assetsDir", root + "/missing");
        validate();
        require(!state["errors"].Empty());
        set(state, "assetsDir", root);
        validate();
        require(state["errors"].Empty());
        write(
            app / L"live-validation-test.json",
            std::string("{\"passed\":true,\"checks\":") + std::to_string(checks) +
                ",\"scope\":\"Real background Python process; invalid name/root corrections clear warnings; "
                "stale result rejected and edits retained\"}");
        return 0;
    }
    catch (const std::exception &e)
    {
        write(app / L"live-validation-test.json", std::string("{\"passed\":false,\"error\":\"") + e.what() + "\"}");
        return 4;
    }
}
void pathField(const char *label, const char *key, const char *help, bool folder)
{
    ImGui::PushID(key);
    ImGui::TextUnformatted(label);
    tip(help);
    float reserve = 32.f + ImGui::GetStyle().ItemSpacing.x;
    edit(state, key, std::max(30.f, ImGui::GetContentRegionAvail().x - reserve), folder ? "" : "Default RePackage");
    tip(help);
    ImGui::SameLine();
    bool clicked = rsr::browse_icon(folder);
    checkControl(key);
    if (clicked)
    {
        auto p = pick(folder, false, false, folder ? nullptr : L"*.exe");
        if (!p.empty())
        {
            set(state, key, p[0]);
            run("validate");
        }
    }
    tip(folder ? "Select a folder without moving or copying assets."
               : "Choose RePackage.exe. Leave this empty to use the one that comes with RUT.");
    ImGui::PopID();
}
void folderField(const char *label, const char *key, const char *help)
{
    pathField(label, key, help, true);
}
ImU32 packingAssetColor(const std::string &type);
// Exact packed-type RGB values from ReSource ReSearch game/asset.h; unknown types use theme text.
ImU32 packingAssetColor(const std::string &type)
{
    struct Entry
    {
        const char *type;
        int r, g, b;
    };
    static constexpr Entry entries[] = {{"mdl_", 240, 60, 50},   {"arig", 220, 75, 10},   {"aseq", 220, 75, 109},
                                        {"anir", 200, 100, 130}, {"matl", 26, 122, 138},  {"txtr", 0, 106, 255},
                                        {"txan", 100, 175, 200}, {"txls", 75, 140, 240},  {"uimg", 114, 142, 230},
                                        {"shds", 130, 111, 151}, {"shdr", 168, 142, 171}, {"ui", 25, 180, 25},
                                        {"dtbl", 220, 196, 0},   {"stgs", 255, 196, 0},   {"stlt", 255, 127, 0},
                                        {"wrap", 255, 165, 0},   {"wepn", 255, 122, 204}, {"impa", 255, 50, 220}};
    for (auto &e : entries)
        if (type == e.type)
            return IM_COL32(e.r, e.g, e.b, 255);
    return ImGui::GetColorU32(ImGuiCol_Text);
}

/* ---------------------------------------------------------------- RePackage (ui3 M4, design 4.2, mockup repackage_d)
   Three regions plus the rail: folder tree, visual centre (the case or a table, a texture preview above it, the last build), one right column that
   switches between Properties and Manifest JSON. Derived views are rebuilt only when structRev, the folder or the
   filter changes, so steady frames do not allocate. */
namespace pui = ::rsr::ui;
const char *pk_str(const Value &v, const char *k)
{
    if (!v.IsObject())
        return "";
    auto it = v.FindMember(k);
    return it != v.MemberEnd() && it->value.IsString() ? it->value.GetString() : "";
}
/* How an asset stands in the case: models lead, what is attached to them stands at their side, images are square and
   everything else lies in low rows. */
enum class PkShelf
{
    Lead,
    Side,
    Square,
    Strip
};
struct PkType
{
    const char *code;
    const char *label;
    const char *plural;
    pui::Icon icon;
    PkShelf shelf;
};
/* In the order the case shows them. */
static const PkType pk_types[] = {
    {"mdl_", "Model", "Models", pui::Icon::Cube, PkShelf::Lead},
    {"matl", "Material", "Materials", pui::Icon::Material, PkShelf::Side},
    {"mt4a", "Material 4A", "Materials 4A", pui::Icon::Material, PkShelf::Side},
    {"arig", "Anim rig", "Anim rigs", pui::Icon::Graph, PkShelf::Strip},
    {"shds", "Shader set", "Shader sets", pui::Icon::Code, PkShelf::Strip},
    {"shdr", "Shader", "Shaders", pui::Icon::Code, PkShelf::Strip},
    {"txtr", "Texture", "Textures", pui::Icon::Texture, PkShelf::Square},
    {"uimg", "UI image", "UI images", pui::Icon::Image, PkShelf::Square},
    {"txan", "Texture anim", "Texture anims", pui::Icon::Texture, PkShelf::Strip},
    {"txls", "Texture list", "Texture lists", pui::Icon::Layers, PkShelf::Strip},
    {"aseq", "Anim sequence", "Anim sequences", pui::Icon::Sequence, PkShelf::Strip},
    {"anir", "Anim recording", "Anim recordings", pui::Icon::Sequence, PkShelf::Strip},
    {"ui", "RUI", "RUIs", pui::Icon::ReInterface, PkShelf::Strip},
    {"dtbl", "Datatable", "Datatables", pui::Icon::List, PkShelf::Strip},
    {"stgs", "Settings", "Settings", pui::Icon::Sliders, PkShelf::Strip},
    {"stlt", "Settings layout", "Settings layouts", pui::Icon::Sliders, PkShelf::Strip},
    {"rlcd", "LCD screen", "LCD screens", pui::Icon::Image, PkShelf::Strip},
    {"Ptch", "Patch", "Patches", pui::Icon::Edit, PkShelf::Strip},
    {"wrap", "Wrap", "Wraps", pui::Icon::File, PkShelf::Strip},
    {"rson", "RSON", "RSON files", pui::Icon::Code, PkShelf::Strip},
    {"hsys", "Highlights", "Highlights", pui::Icon::Layers, PkShelf::Strip},
    {"subt", "Subtitles", "Subtitles", pui::Icon::List, PkShelf::Strip},
    {"font", "Font", "Fonts", pui::Icon::File, PkShelf::Strip},
    {"wepn", "Weapon", "Weapons", pui::Icon::File, PkShelf::Strip},
    {"impa", "Impact", "Impacts", pui::Icon::File, PkShelf::Strip}};
const PkType &pk_type(const char *t)
{
    static const PkType unknown{"", "Not recognised", "Not recognised", pui::Icon::Warning, PkShelf::Strip};
    for (auto &e : pk_types)
        if (t && !std::strcmp(e.code, t))
            return e;
    return unknown;
}
int pk_order(const PkType *type)
{
    return *type->code ? int(type - pk_types) : int(std::size(pk_types));
}
/* What an asset refers to: another row, or something that is not in the manifest (row -1). */
struct PkLink
{
    int row = -1;
};
/* A linked asset the package does not have; users are the rows that link to it. */
struct PkGap
{
    const PkType *type = nullptr;
    ImU32 color = 0;
    std::string name, path;
    bool onDisk = false;
    std::vector<int> users;
};
/* One card of the resolve list. The wrapped text is kept for the width it was made for. */
struct PkCard
{
    enum Kind
    {
        Blocks,
        Link,
        Note
    };
    Kind kind = Note;
    int row = -1;
    std::vector<int> users;
    std::string title, body, hint;
    float width = 0, scale = 0;
    std::vector<std::string> lines, hintLines;
};
struct PkCell
{
    enum Kind
    {
        Heading,
        Asset,
        Missing
    };
    Kind kind = Heading;
    int index = 0, count = 0;
    const PkType *type = nullptr;
    ImU32 color = 0;
    bool lead = false;
    ImVec2 at, size;
};
struct PkCase
{
    float width = 0, scale = 0, height = 0;
    unsigned long long rev = 0;
    const PkType *only = nullptr;
    std::vector<PkCell> cells;
};
/* The newest build and the files it left on disk. */
struct PkOutput
{
    const char *kind, *note;
    std::string name, path;
    std::uintmax_t bytes = 0;
};
struct PkBuild
{
    std::string name, folder;
    int assets = 0, version = 0, exitCode = 0;
    std::vector<PkOutput> files;
};
struct PkRow
{
    int index = 0;
    std::string name, folder, source, path;
    const PkType *type = nullptr;
    ImU32 color = 0;
    pui::Tone tone = pui::Tone::Ok;
    char format[24]{}, sizeText[32]{};
    bool exists = false, texture = false;
    mutable bool keyed = false;
    mutable pui::ThumbKey key = 0;
    std::vector<PkLink> links;
    std::vector<int> uses, usedBy;
    std::vector<std::string> facts;
    std::uintmax_t bytes = 0;
};
struct PkFolder
{
    std::string path;
    int count = 0;
    pui::Tone tone = pui::Tone::Ok;
    bool shown = true;
};
struct PkScan
{
    std::string root;
    std::atomic<bool> done{false};
    std::vector<std::string> files;
};
struct PkTypeCount
{
    const PkType *type;
    ImU32 color;
    int count;
};
struct PkUi
{
    std::vector<std::pair<int, std::string>> removed; /* the assets of the last Remove and their places, to bring back */
    unsigned long long builtRev = 0, visibleRev = 0;
    int visibleFolder = -2;
    char filter[128]{};
    char visibleFilter[128]{};
    std::vector<PkRow> rows;
    std::vector<PkFolder> folders;
    std::vector<int> visible, visibleGaps;
    unsigned long long visibleSerial = 0;
    std::vector<PkTypeCount> typeCounts;
    std::vector<PkGap> gaps, outside;
    std::vector<PkCard> cards;
    PkCase caseMain, caseStrip;
    PkBuild build;
    bool checksOpen = true, outsideOpen = false, lastBuildOpen = false;
    int caseShown = -1, lastBuildAt = -1;
    const char *saved = ""; /* "saved" or "unsaved"; empty while that is not known */
    int folder = -1;
    std::string folderPath;
    int view = 0, rightTab = 0, jsonMode = 0;
    bool logOpen = false, missingOpen = false, guideOpen = false, creditsOpen = false, lastBuildPassed = false;
    std::uintmax_t totalBytes = 0;
    char size[32]{};
    char logLabel[160]{};
    pui::Tone logTone = pui::Tone::Dim;
    char gridCount[48]{};
    std::shared_ptr<PkScan> scan;
    std::string scanRoot;
    std::vector<std::string> disk, missing, missingLabel;
    int hlBegin = -1, hlEnd = -1, hlFor = -2;
    unsigned long long hlRev = 0;
    bool scrollToHl = false;
    std::string editText, jsonError;
    std::string footer;
    std::string fName, fRoot, fOut, fExe, fMand, fOpt, fPath;
    double buildSeconds = -1;
    bool packerFound = true;
    int errors = 0;
    float barRightW = 0, targetW = 0;
    pui::TextureView tex;
    int texFor = -1;
    unsigned long long texRev = 0;
    std::string texName;
    bool registered = false, removeAfterList = false;
};
PkUi &pk()
{
    static PkUi u;
    return u;
}
bool pk_is_manifest(const std::string &path)
{
    auto p = path_utf8(path);
    std::error_code ec;
    std::wstring ext = p.extension().wstring();
    for (auto &c : ext)
        c = wchar_t(towlower(c));
    if (ext != L".json" || !fs::is_regular_file(p, ec))
        return false;
    std::ifstream f(p, std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(f)), {});
    Document d;
    d.Parse(s.c_str());
    return !d.HasParseError() && d.IsObject() && d.HasMember("files") && d["files"].IsArray() && !d.HasMember("_type");
}
bool pk_icontains(const char *hay, const char *needle)
{
    if (!*needle)
        return true;
    for (; *hay; ++hay)
    {
        const char *h = hay;
        const char *n = needle;
        while (*h && *n && std::tolower((unsigned char)*h) == std::tolower((unsigned char)*n))
        {
            ++h;
            ++n;
        }
        if (!*n)
            return true;
    }
    return false;
}
std::string pk_norm(std::string s)
{
    for (auto &c : s)
    {
        if (c == '/')
            c = '\\';
        c = char(std::tolower((unsigned char)c));
    }
    return s;
}
void pk_bytes(char *out, size_t n, std::uintmax_t b)
{
    if (b >= 1024ull * 1024 * 1024)
        std::snprintf(out, n, "%.1f GB", double(b) / (1024.0 * 1024 * 1024));
    else if (b >= 1024ull * 1024)
        std::snprintf(out, n, "%.1f MB", double(b) / (1024.0 * 1024));
    else if (b >= 1024)
        std::snprintf(out, n, "%.0f KB", double(b) / 1024.0);
    else
        std::snprintf(out, n, "%llu B", (unsigned long long)b);
}
int pk_version()
{
    return state.HasMember("version") && state["version"].IsInt() ? state["version"].GetInt() : 8;
}
void pk_set_version(int v)
{
    if (pk_version() == v && state.HasMember("version"))
        return;
    if (!state.HasMember("version"))
        state.AddMember("version", v, state.GetAllocator());
    else
        state["version"].SetInt(v);
    edited();
    ++structRev;
}
/* Older sessions stored the override under repakExe. */
const char *pk_exe_key()
{
    return *pk_str(state, "repackageExe") || !*pk_str(state, "repakExe") ? "repackageExe" : "repakExe";
}

/* ---- disk scan for "In the folder, not added" (worker thread) */
// Extensions and sidecar rules come from the shared RePackage profile (formats/profiles/formats/rpak-repackage.json),
// the same file modules/RePackage/packing/manifest_core.py reads.
struct PkScanRules
{
    std::set<std::wstring> exts, companions;
    std::map<std::wstring, std::vector<std::wstring>> sidecarOf;
    std::string rawType; /* takes any file without reading it */
    std::set<int> rawVersions;
    std::vector<std::string> types; /* everything RePackage packs, in the order of the shelves */
};
PkScanRules pk_scan_rules()
{
    PkScanRules r;
    auto low = [](std::string s) {
        std::wstring w = path_utf8(s).wstring();
        for (auto &c : w)
            c = wchar_t(towlower(c));
        return w;
    };
    std::ifstream f(root() / "formats/profiles/formats/rpak-repackage.json", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(f)), {});
    Document d;
    d.Parse(text.c_str(), text.size());
    if (d.HasParseError() || !d.IsObject())
        return r;
    if (d.HasMember("types") && d["types"].IsArray())
        for (auto &t : d["types"].GetArray())
        {
            if (!t.IsObject())
                continue;
            r.types.push_back(pk_str(t, "type"));
            if (t.HasMember("raw_file") && t["raw_file"].IsBool() && t["raw_file"].GetBool() && !*pk_str(t, "ext"))
            {
                r.rawType = pk_str(t, "type");
                if (t.HasMember("versions") && t["versions"].IsArray())
                    for (auto &v : t["versions"].GetArray())
                        if (v.IsInt())
                            r.rawVersions.insert(v.GetInt());
            }
            if (t.HasMember("ext") && t["ext"].IsString() && t["ext"].GetStringLength())
                r.exts.insert(low(t["ext"].GetString()));
            if (t.HasMember("companions") && t["companions"].IsArray())
                for (auto &c : t["companions"].GetArray())
                    if (c.IsString())
                        r.companions.insert(low(c.GetString()));
        }
    std::stable_sort(r.types.begin(), r.types.end(), [](const std::string &a, const std::string &b) {
        return pk_order(&pk_type(a.c_str())) < pk_order(&pk_type(b.c_str()));
    });
    if (d.HasMember("scan") && d["scan"].IsObject() && d["scan"].HasMember("sidecar_of") &&
        d["scan"]["sidecar_of"].IsObject())
        for (auto it = d["scan"]["sidecar_of"].MemberBegin(); it != d["scan"]["sidecar_of"].MemberEnd(); ++it)
            if (it->value.IsArray())
                for (auto &x : it->value.GetArray())
                    if (x.IsString())
                        r.sidecarOf[low(it->name.GetString())].push_back(low(x.GetString()));
    return r;
}
/* The shared profile, read once. */
const PkScanRules &pk_rules()
{
    static const PkScanRules rules = pk_scan_rules();
    return rules;
}
const char *pk_raw_type()
{
    return pk_rules().rawType.c_str();
}
bool pk_raw_fits()
{
    return pk_rules().rawVersions.contains(pk_version());
}
void pk_scan_run(PkScan &job)
{
    const auto rules = pk_scan_rules();
    std::error_code e;
    for (fs::recursive_directory_iterator it(path_utf8(job.root), fs::directory_options::skip_permission_denied, e),
         end;
         it != end && !e; it.increment(e))
    {
        std::error_code s;
        if (!it->is_regular_file(s))
            continue;
        const auto &p = it->path();
        std::wstring ext = p.extension().wstring();
        for (auto &c : ext)
            c = wchar_t(towlower(c));
        if (!rules.exts.contains(ext))
            continue;
        std::wstring inner = p.stem().extension().wstring();
        for (auto &c : inner)
            c = wchar_t(towlower(c));
        if (!inner.empty() && rules.companions.contains(inner))
            continue;
        bool sidecar = false;
        if (auto found = rules.sidecarOf.find(ext); found != rules.sidecarOf.end())
            for (const auto &owner : found->second)
            {
                // Same stem, or the stem without its inner suffix (name.references.json describes name.rmdl).
                auto sib = p, inner = p.parent_path() / p.stem();
                if (fs::exists(sib.replace_extension(owner), s) ||
                    (inner.has_extension() && fs::exists(inner.replace_extension(owner), s)))
                {
                    sidecar = true;
                    break;
                }
            }
        if (sidecar)
            continue;
        job.files.push_back(path_text(p, false));
    }
    job.done = true;
}
void pk_scan_start(const std::string &root, bool sync)
{
    auto &u = pk();
    u.scanRoot = root;
    u.disk.clear();
    u.missing.clear();
    u.missingLabel.clear();
    u.scan.reset();
    std::error_code ec;
    if (root.empty() || !fs::is_directory(path_utf8(root), ec))
        return;
    auto job = std::make_shared<PkScan>();
    job->root = root;
    u.scan = job;
    if (sync)
        pk_scan_run(*job);
    else
        std::thread([job] {
            const rsr::job_log::Job log("packing", "find the files in " + job->root);
            pk_scan_run(*job);
        }).detach();
}
void pk_missing()
{
    auto &u = pk();
    u.missing.clear();
    u.missingLabel.clear();
    if (u.disk.empty())
        return;
    std::unordered_set<std::string> have;
    have.reserve(u.rows.size() * 2 + 1);
    for (auto &r : u.rows)
        have.insert(pk_norm(r.source));
    auto root = pk_norm(u.scanRoot);
    while (!root.empty() && root.back() == '\\')
        root.pop_back();
    for (auto &f : u.disk)
    {
        auto key = pk_norm(f);
        if (have.contains(key))
            continue;
        std::string label = f;
        // Strip the root only at a path boundary so "C:\a" never trims "C:\ab\x".
        if (!root.empty() && key.starts_with(root) && (key.size() == root.size() || key[root.size()] == '\\'))
        {
            label = f.substr(std::min(f.size(), root.size()));
            while (!label.empty() && (label[0] == '\\' || label[0] == '/'))
                label.erase(0, 1);
        }
        std::replace(label.begin(), label.end(), '\\', '/');
        u.missing.push_back(f);
        u.missingLabel.push_back(std::move(label));
    }
}
std::string pk_target_name(int version)
{
    return version == 7 ? "TF|2" : "Apex Season 3";
}
std::pair<std::string, std::string> pk_stream_names(const std::string &name)
{
    return {"paks/Win64/" + name + ".starpak", "paks/Win64/" + name + ".opt.starpak"};
}
/* "A", "A and B", "A, B and 3 more" */
std::string pk_users(const std::vector<int> &rows)
{
    auto &u = pk();
    if (rows.empty())
        return "";
    std::string s = u.rows[rows[0]].name;
    if (rows.size() == 2)
        s += " and " + u.rows[rows[1]].name;
    else if (rows.size() > 2)
        s += ", " + u.rows[rows[1]].name + " and " + std::to_string(rows.size() - 2) + " more";
    return s;
}
/* The last action failed, not validation, so it may simply be tried again. The engine marks the issue; the next
   validation replaces it. */
bool pk_action_failed()
{
    if (!state.HasMember("issues") || !state["issues"].IsArray() || state["issues"].Empty())
        return false;
    const auto &issue = state["issues"][0];
    return issue.IsObject() && issue.HasMember("failed") && issue["failed"].IsBool() && issue["failed"].GetBool();
}
/* Links between the rows, and those that lead out of the manifest. Entries carry them from discovery. */
void pk_build_links()
{
    auto &u = pk();
    u.gaps.clear();
    u.outside.clear();
    std::unordered_map<std::string, int> bySource, byPath;
    for (int i = 0; i < int(u.rows.size()); ++i)
    {
        bySource.emplace(pk_norm(u.rows[i].source), i);
        byPath.emplace(std::string(u.rows[i].type->code) + '\n' + pk_norm(u.rows[i].path), i);
    }
    std::unordered_map<std::string, int> known[2];
    for (int i = 0; i < int(u.rows.size()); ++i)
    {
        const auto &e = state["entries"][i];
        if (!e.HasMember("links") || !e["links"].IsArray())
            continue;
        for (const auto &link : e["links"].GetArray())
        {
            const char *type = pk_str(link, "type"), *path = pk_str(link, "path"), *source = pk_str(link, "source");
            const bool external = !std::strcmp(pk_str(link, "state"), "external");
            const auto key = std::string(type) + '\n' + pk_norm(path);
            int row = -1;
            if (const auto it = byPath.find(key); it != byPath.end())
                row = it->second;
            else if (*source)
                if (const auto at = bySource.find(pk_norm(source)); at != bySource.end())
                    row = at->second;
            if (row >= 0)
            {
                auto &uses = u.rows[i].uses;
                if (row != i && std::find(uses.begin(), uses.end(), row) == uses.end())
                {
                    uses.push_back(row);
                    u.rows[row].usedBy.push_back(i);
                }
            }
            else
            {
                auto &list = external ? u.outside : u.gaps;
                const auto [it, added] = known[external].emplace(key, int(list.size()));
                if (added)
                {
                    PkGap g;
                    g.type = &pk_type(type);
                    g.color = *type ? packingAssetColor(type) : pui::tok().dim;
                    g.path = path;
                    g.name = path_text(path_utf8(path).filename().stem(), false);
                    std::error_code ec;
                    g.onDisk = *source && fs::is_regular_file(path_utf8(source), ec);
                    list.push_back(std::move(g));
                }
                auto &users = list[it->second].users;
                if (users.empty() || users.back() != i)
                    users.push_back(i);
            }
            u.rows[i].links.push_back({row});
        }
    }
}
/* A warning that the link rows and cards already say. */
bool pk_link_warning(const Value &e, const std::string &warning)
{
    if (e.HasMember("links") && e["links"].IsArray())
        for (const auto &link : e["links"].GetArray())
        {
            const std::string path = pk_str(link, "path");
            if (warning == "External GUID reference: " + path || warning == "Unresolved " + get(link, "type") + ": " + path)
                return true;
        }
    return false;
}
/* Cards for what blocks a build and what deserves a look, all from the validation and discovery results. */
void pk_build_cards()
{
    auto &u = pk();
    u.cards.clear();
    const bool failed = pk_action_failed(), build = failed && u.buildSeconds >= 0 && !u.lastBuildPassed;
    const auto block = [&](int row, const std::string &message) {
        PkCard c;
        c.kind = PkCard::Blocks;
        c.row = row;
        c.body = message;
        c.title = row >= 0 ? u.rows[row].name : build ? "Build" : failed ? "Last action" : "Package";
        c.hint = row < 0 ? (build    ? "Correct it, then build again. The full log is under Advanced."
                            : failed ? "Correct it, then try again."
                                     : "Check the package settings below.")
                 : !u.rows[row].exists
                     ? "The file is no longer on disk. Put it back or remove the asset."
                     : "Correct the source file or the asset's properties. It is checked again by itself.";
        if (row >= 0)
            u.rows[row].tone = pui::Tone::Err;
        u.cards.push_back(std::move(c));
    };
    if (state.HasMember("issues") && state["issues"].IsArray() && !state["issues"].Empty() && u.errors)
        for (const auto &issue : state["issues"].GetArray())
        {
            const int row = issue.IsObject() && issue.HasMember("row") && issue["row"].IsInt() ? issue["row"].GetInt() : -1;
            block(row < int(u.rows.size()) ? row : -1, pk_str(issue, "message"));
        }
    else if (u.errors) /* a session from before issues named their row */
        for (const auto &message : state["errors"].GetArray())
            if (message.IsString())
                block(-1, message.GetString());
    for (const auto &g : u.gaps)
    {
        PkCard c;
        c.kind = PkCard::Link;
        c.title = g.onDisk ? "Linked, not added" : "Linked file not found";
        c.body = g.path;
        c.hint = "Linked by " + pk_users(g.users) + ". " +
                 (g.onDisk ? "It is in the asset folder: Find linked files adds it."
                           : "It is not in the asset folder. Put it there, then click Find linked files.");
        c.users = g.users;
        u.cards.push_back(std::move(c));
    }
    for (int i = 0; i < int(u.rows.size()); ++i)
    {
        const auto &e = state["entries"][i];
        std::string notes;
        if (e.HasMember("warnings") && e["warnings"].IsArray())
            for (const auto &w : e["warnings"].GetArray())
                if (w.IsString() && !pk_link_warning(e, w.GetString()))
                    notes += (notes.empty() ? "" : "\n") + std::string(w.GetString());
        if (e.HasMember("inspection") && e["inspection"].IsObject() && *pk_str(e["inspection"], "error"))
            notes += (notes.empty() ? "" : "\n") + get(e["inspection"], "error");
        if (notes.empty())
            continue;
        PkCard c;
        c.row = i;
        c.title = u.rows[i].name;
        c.body = std::move(notes);
        c.hint = "RePackage checks it again when it builds.";
        u.cards.push_back(std::move(c));
    }
}
/* Reads the newest build back from its run folder, so the page is the same after a restart. Only files written by
   that build count: the packer's input is written first, so older files are from an earlier one. */
void pk_load_build()
{
    auto &u = pk();
    u.build = {};
    const auto log = get(state, "buildLogPath"), package = get(state, "builtRpak");
    if (log.empty() || package.empty())
        return;
    std::error_code ec;
    const auto manifest = path_utf8(log).parent_path() / "build.json";
    const auto started = fs::last_write_time(manifest, ec);
    if (ec)
        return;
    Document d;
    {
        std::ifstream f(manifest, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(f)), {});
        d.Parse(text.c_str());
    }
    if (d.HasParseError() || !d.IsObject())
        return;
    u.build.name = get(d, "name");
    u.build.version = d.HasMember("version") && d["version"].IsInt() ? d["version"].GetInt() : 0;
    u.build.assets = d.HasMember("files") && d["files"].IsArray() ? int(d["files"].Size()) : 0;
    u.build.exitCode = state.HasMember("buildExitCode") && state["buildExitCode"].IsInt() ? state["buildExitCode"].GetInt() : 0;
    const auto folder = path_utf8(package).parent_path();
    u.build.folder = path_text(folder, false);
    const auto add = [&](const char *kind, const char *note, const fs::path &file) {
        std::error_code failed;
        const auto name = path_text(file.filename(), false), path = path_text(file, false);
        for (const auto &have : u.build.files)
            if (pk_norm(have.path) == pk_norm(path))
                return;
        if (!fs::is_regular_file(file, failed) || fs::last_write_time(file, failed) < started || failed)
            return;
        u.build.files.push_back({kind, note, name, path, fs::file_size(file, failed)});
    };
    const auto stream = [&](const char *key) {
        auto reference = get(d, key);
        std::replace(reference.begin(), reference.end(), '\\', '/');
        return path_utf8(reference).filename();
    };
    add("RPAK", "The assets", path_utf8(package));
    const auto mandatory = stream("streamFileMandatory"), optional = stream("streamFileOptional");
    if (!mandatory.empty())
        add("STARPAK", "Large textures, keep it with the RPAK", folder / mandatory);
    if (!optional.empty())
        add("Optional STARPAK", "Largest textures, keep it with the RPAK", folder / optional);
    add("STARMAP", "Index of the large textures", fs::path(path_utf8(package)).replace_extension(".starmap"));
    if (!mandatory.empty())
        add("STARMAP", "Index of the large textures", (folder / mandatory).replace_extension(".starmap"));
}
void pk_highlight()
{
    auto &u = pk();
    u.hlBegin = u.hlEnd = -1;
    u.hlFor = selected;
    u.hlRev = structRev;
    if (selected < 0 || !state.HasMember("entries") || selected >= int(state["entries"].Size()))
        return;
    const char *path = pk_str(state["entries"][selected], "_path");
    if (!*path)
        return;
    std::string needle = "\"_path\": \"";
    for (const char *c = path; *c; ++c)
    {
        if (*c == '\\' || *c == '"')
            needle += '\\';
        needle += *c;
    }
    needle += '"';
    auto &P = jsonSyntaxPreview;
    for (int i = 0; i < int(P.lines.size()); ++i)
    {
        std::string_view line(P.text.data() + P.lines[i].begin, P.lines[i].end - P.lines[i].begin);
        if (line.find(needle) == std::string_view::npos)
            continue;
        int b = i, e = i;
        auto trimmed = [&](int k) {
            std::string_view l(P.text.data() + P.lines[k].begin, P.lines[k].end - P.lines[k].begin);
            while (!l.empty() && l.front() == ' ')
                l.remove_prefix(1);
            return l;
        };
        while (b > 0 && !trimmed(b).starts_with("{"))
            --b;
        while (e + 1 < int(P.lines.size()) && !trimmed(e).starts_with("}"))
            ++e;
        u.hlBegin = b;
        u.hlEnd = e;
        u.scrollToHl = true;
        return;
    }
}
void pk_rebuild()
{
    auto &u = pk();
    u.builtRev = structRev;
    ensureRowIds();
    u.rows.clear();
    u.folders.clear();
    u.typeCounts.clear();
    u.totalBytes = 0;
    u.visibleRev = 0;
    std::map<std::string, int> folderIndex;
    if (state.HasMember("entries") && state["entries"].IsArray())
    {
        auto &entries = state["entries"];
        u.rows.reserve(entries.Size());
        for (SizeType i = 0; i < entries.Size(); ++i)
        {
            const auto &e = entries[i];
            PkRow r;
            r.index = int(i);
            r.source = pk_str(e, "source");
            r.path = pk_str(e, "_path");
            const char *t = pk_str(e, "_type");
            r.type = &pk_type(t);
            r.color = *t ? packingAssetColor(t) : pui::tok().dim;
            std::string leaf = r.path.empty() ? r.source : r.path;
            std::replace(leaf.begin(), leaf.end(), '\\', '/');
            const auto slash = leaf.find_last_of('/');
            r.name = slash == std::string::npos ? leaf : leaf.substr(slash + 1);
            if (auto dot = r.name.find_last_of('.'); dot != std::string::npos && dot > 0)
                r.name.resize(dot);
            if (r.path.empty())
                r.folder = "Outside the asset folder";
            else
            {
                auto p = r.path;
                std::replace(p.begin(), p.end(), '\\', '/');
                const auto s = p.find_last_of('/');
                r.folder = s == std::string::npos ? "Asset folder" : p.substr(0, s);
            }
            std::error_code ec;
            const auto src = path_utf8(r.source);
            // One attribute query per row: directory_entry caches type and size.
            const fs::directory_entry entry = r.source.empty() ? fs::directory_entry{} : fs::directory_entry(src, ec);
            const bool exists = !r.source.empty() && entry.is_regular_file(ec);
            r.exists = exists;
            r.bytes = exists ? entry.file_size(ec) : 0;
            if (ec)
                r.bytes = 0;
            u.totalBytes += r.bytes;
            bool verified = *t != 0 && e.HasMember("inspection");
            if (e.HasMember("inspection") && e["inspection"].IsObject() && e["inspection"].HasMember("verified") &&
                e["inspection"]["verified"].IsBool())
                verified = verified && e["inspection"]["verified"].GetBool();
            pk_bytes(r.sizeText, sizeof r.sizeText, r.bytes);
            r.tone = !exists                         ? pui::Tone::Err
                     : (!verified || r.path.empty()) ? pui::Tone::Warn
                                                     : pui::Tone::Ok;
            if (e.HasMember("inspection") && e["inspection"].IsObject())
            {
                const auto fact = [&](const char *words, const char *value) {
                    if (*value)
                        r.facts.push_back(std::string(words) + value);
                };
                fact("", pk_str(e["inspection"], "file_format"));
                fact("", r.sizeText);
            }
            if (e.HasMember("companions") && e["companions"].IsArray() && !e["companions"].Empty())
                r.facts.push_back(std::to_string(e["companions"].Size()) +
                                  (e["companions"].Size() == 1 ? " file with it" : " files with it"));
            {
                const char *ff = e.HasMember("inspection") && e["inspection"].IsObject()
                                     ? pk_str(e["inspection"], "file_format")
                                     : "";
                if (*ff && std::strcmp(ff, "Unverified"))
                    std::snprintf(r.format, sizeof r.format, "%s", ff);
                else
                {
                    auto x = src.extension().string();
                    if (!x.empty())
                        x.erase(0, 1);
                    for (auto &c : x)
                        c = char(std::toupper((unsigned char)c));
                    std::snprintf(r.format, sizeof r.format, "%s", x.c_str());
                }
            }
            std::wstring ext = src.extension().wstring();
            for (auto &c : ext)
                c = wchar_t(towlower(c));
            r.texture = exists && ext == L".dds";
            ++folderIndex[r.folder];
            bool counted = false;
            for (auto &tc : u.typeCounts)
                if (tc.type == r.type)
                {
                    ++tc.count;
                    counted = true;
                    break;
                }
            if (!counted)
                u.typeCounts.push_back({r.type, r.color, 1});
            u.rows.push_back(std::move(r));
        }
    }
    u.errors = state.HasMember("errors") && state["errors"].IsArray() ? int(state["errors"].Size()) : 0;
    pk_build_links();
    pk_build_cards();
    for (const auto &c : u.cards)
    {
        const auto warn = [&](int row) {
            if (u.rows[row].tone == pui::Tone::Ok)
                u.rows[row].tone = pui::Tone::Warn;
        };
        if (c.kind == PkCard::Note)
            warn(c.row);
        else if (c.kind == PkCard::Link)
            for (const int row : c.users)
                warn(row);
    }
    std::stable_sort(u.typeCounts.begin(), u.typeCounts.end(), [](const PkTypeCount &a, const PkTypeCount &b) {
        return pk_order(a.type) < pk_order(b.type);
    });
    for (auto &[p, c] : folderIndex)
    {
        PkFolder f;
        f.path = p;
        f.count = c;
        c = int(u.folders.size()); // the map now holds each folder's index
        u.folders.push_back(std::move(f));
    }
    for (auto &r : u.rows)
    {
        auto &f = u.folders[folderIndex.at(r.folder)];
        if (r.tone == pui::Tone::Err || (r.tone == pui::Tone::Warn && f.tone != pui::Tone::Err))
            f.tone = r.tone;
    }
    u.folder = -1;
    for (int i = 0; i < int(u.folders.size()); ++i)
        if (u.folders[i].path == u.folderPath)
            u.folder = i;
    pk_bytes(u.size, sizeof u.size, u.totalBytes);
    const auto unchecked =
        std::count_if(u.rows.begin(), u.rows.end(), [](const auto &r) { return r.tone != pui::Tone::Ok; });
    u.footer = pk_str(state, "manifestPath");
    if (!u.footer.empty())
        u.footer = path_text(path_utf8(u.footer).filename(), false) + "    ";
    u.footer += std::to_string(u.rows.size()) + (u.rows.size() == 1 ? " asset, " : " assets, ") +
                std::to_string(unchecked) + " to check";
    {
        const auto saved = get(state, "savedContents");
        u.saved = saved.empty() || !*pk_str(state, "manifestPath") ? ""
                  : saved == get(state, "contents")                ? "saved"
                                                                   : "unsaved";
    }
    pk_load_build();
    {
        std::error_code ec;
        const char *exe = pk_str(state, pk_exe_key());
        u.packerFound = *exe ? fs::is_regular_file(path_utf8(exe), ec)
                             : fs::is_regular_file(path_utf8(effective_pack_tool(::rsr::state())), ec);
    }
    jsonSyntaxPreview.update(std::string(pk_str(state, "preview")));
    u.hlFor = -2;
    if (u.scanRoot != pk_str(state, "assetsDir"))
        pk_scan_start(pk_str(state, "assetsDir"), false);
    pk_missing();
}
void pk_rebuild_visible()
{
    auto &u = pk();
    const bool narrowed = u.visibleFolder != u.folder || std::strcmp(u.visibleFilter, u.filter);
    u.visibleRev = structRev;
    u.visibleFolder = u.folder;
    std::memcpy(u.visibleFilter, u.filter, sizeof u.filter);
    u.visible.clear();
    const char *folder = u.folder >= 0 && u.folder < int(u.folders.size()) ? u.folders[u.folder].path.c_str() : nullptr;
    // Folder lookup by path keeps filtering linear in rows instead of rows x folders.
    std::unordered_map<std::string_view, PkFolder *> folderByPath;
    for (auto &f : u.folders)
    {
        f.shown = !*u.filter || pk_icontains(f.path.c_str(), u.filter);
        if (*u.filter)
            folderByPath.emplace(f.path, &f);
    }
    for (int i = 0; i < int(u.rows.size()); ++i)
    {
        auto &r = u.rows[i];
        const bool match =
            !*u.filter || pk_icontains(r.name.c_str(), u.filter) || pk_icontains(r.path.c_str(), u.filter);
        if (match && *u.filter)
            if (auto found = folderByPath.find(r.folder); found != folderByPath.end())
                found->second->shown = true;
        if (folder && r.folder != folder)
            continue;
        if (match)
            u.visible.push_back(i);
    }
    if (narrowed && selectedRows.size() > 1) /* the asset in Properties stays, what is out of sight does not */
    {
        std::set<unsigned long long> kept;
        for (const int i : u.visible)
            if (selectedRows.contains(rowId(u.rows[i].index)))
                kept.insert(rowId(u.rows[i].index));
        if (selected >= 0)
            kept.insert(rowId(selected));
        selectedRows = std::move(kept);
    }
    u.visibleGaps.clear();
    for (int i = 0; i < int(u.gaps.size()); ++i)
    {
        const auto &g = u.gaps[i];
        const bool here = !folder || std::any_of(g.users.begin(), g.users.end(),
                                                 [&](int row) { return u.rows[row].folder == folder; });
        if (here && (!*u.filter || pk_icontains(g.path.c_str(), u.filter)))
            u.visibleGaps.push_back(i);
    }
    ++u.visibleSerial;
    std::snprintf(u.gridCount, sizeof u.gridCount, u.visible.size() == 1 ? "%d asset" : "%d assets", int(u.visible.size()));
}
/* The entries on the screen: the case shows them by type, the table in the order of the list. */
std::vector<int> pk_shown_entries()
{
    auto &u = pk();
    auto rows = u.visible;
    if (u.view == 0)
        std::stable_sort(rows.begin(), rows.end(),
                         [&](int a, int b) { return pk_order(u.rows[a].type) < pk_order(u.rows[b].type); });
    for (int &row : rows)
        row = u.rows[row].index;
    return rows;
}

/* ---- actions (header, menus, palette and keys share these) */
void pk_open_output()
{
    const char *built = pk_str(state, "builtRpak");
    std::error_code ec;
    if (*built && fs::is_regular_file(path_utf8(built), ec))
    {
        std::wstring args = L"/select,\"" + path_utf8(built).wstring() + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        return;
    }
    const char *out = pk_str(state, "outputDir");
    if (*out && fs::is_directory(path_utf8(out), ec))
        ShellExecuteW(nullptr, L"open", path_utf8(out).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    else
        status = "The output folder does not exist yet. Build once or choose an Output folder.";
}
void pk_reveal(const std::string &file)
{
    std::wstring args = L"/select,\"" + path_utf8(file).wstring() + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}
void pk_new()
{
    if (worker)
        return;
    run("new");
}
void pk_open()
{
    if (worker)
        return;
    auto p = pick(false, false, false, L"*.json");
    if (!p.empty())
        run("open", {}, p[0]);
}
void pk_save()
{
    if (worker)
        return;
    auto p = pick(false, true, false, L"*.json");
    if (!p.empty())
        run("save", {}, p[0]);
}
/* "contents" is empty from an edit until its check, also in the session of the next start, so that counts. */
bool pk_unsaved()
{
    const auto saved = get(state, "savedContents");
    if (saved.empty()) /* never saved or opened */
        return state.HasMember("entries") && state["entries"].IsArray() && !state["entries"].Empty();
    return saved != get(state, "contents");
}
/* Every way to replace the list comes through here. True when it may go now; after Save it goes on by itself. */
bool pk_leave_list(const std::string &action, const std::string &path)
{
    if (pk_tutorial_active() || !pk_unsaved())
        return true;
    const int answer = rsr::dialogs::ask_unsaved(GetActiveWindow(), L"This package list has unsaved changes. Save them?",
                                                 L"RePackage");
    if (answer == IDNO)
        return true;
    if (answer != IDYES)
        return false;
    auto file = get(state, "manifestPath");
    if (file.empty())
        if (const auto p = pick(false, true, false, L"*.json"); !p.empty())
            file = p[0];
    if (!file.empty() && run("save", {}, file))
    {
        afterSave = action;
        afterSavePath = path;
    }
    return false;
}
void pk_build()
{
    if (worker)
        return;
    if (!pk().packerFound)
    {
        pk().rightTab = 0;
        status = "RePackage.exe is missing. Choose it in Properties.";
        return;
    }
    run("build");
}
void pk_add()
{
    if (worker)
        return;
    auto p = pick(false, false, true);
    if (!p.empty())
        run("add", p);
}
/* Any file, packed unchanged under its own name. */
void pk_add_unchanged()
{
    if (worker)
        return;
    auto p = pick(false, false, true);
    if (!p.empty())
        run("add", p, "", false, pk_raw_type());
}
void pk_discover()
{
    if (!worker)
        run("discover");
}
void pk_validate()
{
    if (!worker)
        run("validate");
}
void pk_remove()
{
    if (worker || selectedRows.empty())
        return;
    ensureRowIds();
    auto &removed = pk().removed;
    removed.clear();
    const auto &entries = state["entries"];
    for (int i = 0; i < int(entries.Size()); ++i)
        if (selectedRows.contains(rowId(i)))
            removed.emplace_back(i, json(entries[SizeType(i)]));
    removeSelectedRows();
    run("validate");
}
void pk_forget_removed()
{
    pk().removed.clear();
}
void pk_restore()
{
    auto &removed = pk().removed;
    if (worker || removed.empty())
        return;
    auto &a = state.GetAllocator();
    auto &entries = state["entries"];
    for (const auto &[place, text] : removed)
    {
        Document entry;
        entry.Parse(text.c_str());
        const auto source = get(entry, "source");
        if (entry.HasParseError() || std::any_of(entries.Begin(), entries.End(), [&](const Value &e) {
                return !source.empty() && get(e, "source") == source; /* added again since */
            }))
            continue;
        entries.PushBack(Value(entry, a), a);
        for (int i = int(entries.Size()) - 1; i > place; --i)
            entries[SizeType(i)].Swap(entries[SizeType(i - 1)]);
    }
    removed.clear();
    clearSelection();
    ensureRowIds();
    edited();
    ++structRev;
    run("validate");
}
void pk_select_all()
{
    if (worker)
        return;
    const auto shown = pk_shown_entries();
    selectAllRows(&shown);
}
void pk_clear()
{
    clearSelection();
}
void pk_rescan()
{
    pk_scan_start(pk_str(state, "assetsDir"), false);
}
void pk_sync_session()
{
    auto &u = pk();
    if (workerAction != "build")
        u.lastBuildOpen = false;
    else if (status == kBuildCancelled)
        u.buildSeconds = -1;
    if (status.starts_with("Error") || status.starts_with("Could not"))
    {
        if (workerAction == "open" && u.jsonMode == 1)
            u.jsonError = status;
        return;
    }
    if (workerAction == "save" || workerAction == "open" || workerAction == "new")
    {
        /* what the file on disk holds; an edit applied from the JSON view is not on disk yet */
        const auto mark = workerAction == "open" && workerEdit ? savedBefore : get(state, "contents");
        /* not an edit of the package, so nothing has to be validated again */
        if (!mark.empty())
        {
            auto &a = state.GetAllocator();
            state.RemoveMember("savedContents");
            state.AddMember("savedContents", Value(mark.c_str(), a), a);
            write(stateFile, json(state)); /* the program wrote the session without it */
        }
    }
    if (workerAction == "open" || workerAction == "new")
    {
        clearSelection();
        u.folder = -1;
        u.folderPath.clear();
        u.filter[0] = 0;
        u.jsonMode = 0;
        u.logOpen = false;
        u.buildSeconds = -1;
    }
    if (selected >= 0 && workerAction == "discover")
        editFields = entryFieldsJson(selected);
}
void pk_on_worker_done(bool build, bool passed)
{
    auto &u = pk();
    if (!build)
        return;
    u.lastBuildPassed = passed;
    u.buildSeconds = seconds() - buildStarted;
    u.lastBuildOpen = passed;
    u.lastBuildAt = selected;
    if (passed)
    {
        char d[192];
        std::snprintf(d, sizeof d, "%s.rpak in %.1f s", pk_str(state, "name"), u.buildSeconds);
        pui::notify(pui::NotifyKind::Ok, "RPAK built", d, "Show", [](void *) { pk_open_output(); });
    }
    else
    {
        pui::notify(pui::NotifyKind::Err, "RPAK build failed", "Properties says why", "Details",
                    [](void *) {
                        pk().rightTab = 0;
                        pk_clear();
                    });
        u.rightTab = 0;
        clearSelection();
    }
}
void pk_on_package_changed(bool passed)
{
    if (passed)
        pui::notify(pui::NotifyKind::Ok, "RPAK saved", pk_str(state, "changedRpak"), "Show",
                    [](void *) { pk_reveal(pk_str(state, "changedRpak")); });
    else
    {
        pui::notify(pui::NotifyKind::Err, "The RPAK was not saved", "Properties says why", "Details", [](void *) {
            pk().rightTab = 0;
            pk_clear();
        });
        pk().rightTab = 0;
        clearSelection();
    }
}
/* The assets of the list go into a package that exists, or the selected ones are taken out of it. */
void pk_change_package(bool take, ::rsr::PackageSave how)
{
    const auto chosen = pick(false, false, false, L"*.rpak");
    if (chosen.empty())
        return;
    const auto place = ::rsr::ask_package_save(GetActiveWindow(), how, path_utf8(chosen[0]));
    if (!place)
        return;
    const auto more = [&](Document &request) {
        auto &a = request.GetAllocator();
        const char *names[] = {"copy", "next_patch", "overwrite"};
        request.AddMember("how", Value(names[int(place->how)], a), a);
        request.AddMember("folder", Value(path_text(place->folder, false).c_str(), a), a);
        request.AddMember("program", Value(path_text(executable(), false).c_str(), a), a);
        if (!take)
            return;
        Value rows(kArrayType);
        const auto &entries = state["entries"];
        for (SizeType i = 0; i < entries.Size(); ++i)
            if (selectedRows.contains(rowId(int(i))))
                rows.PushBack(i, a);
        request.AddMember("take", rows, a);
    };
    run_with(more, "change", {}, chosen[0], false, nullptr, -1);
}
void pk_register_palette()
{
    auto &u = pk();
    if (u.registered)
        return;
    u.registered = true;
    namespace pal = ::rsr::ui::palette;
    auto add = [](const char *id, const char *label, const char *keywords, pui::Icon icon, void (*fn)(), bool idle,
                  const char *action = nullptr, pal::Kind kind = pal::Kind::Command) {
        pal::Entry e;
        e.id = std::string("repackage.") + id;
        e.label = label;
        e.group = "RePackage";
        e.keywords = keywords;
        e.context = "repackage";
        e.kind = kind;
        e.icon = icon;
        e.run = fn;
        if (action)
            e.action = action;
        if (idle)
            e.enabled = [] {
                return worker == nullptr;
            };
        pal::add(std::move(e));
    };
    add("build", "Build RPAK", "pack repak compile output starpak", pui::Icon::Play, &pk_build, true);
    add("validate", "Check the package", "validate errors problems", pui::Icon::Check, &pk_validate, true);
    add("add", "Add files", "assets import browse", pui::Icon::Plus, &pk_add, true);
    add("add-unchanged", "Add files unchanged", "raw wrap any file", pui::Icon::Plus, &pk_add_unchanged, true);
    add("companions", "Find linked files", "companions textures shaders physics", pui::Icon::Link, &pk_discover, true);
    add("open-output", "Open output folder", "export show explorer rpak", pui::Icon::Folder, &pk_open_output, false);
    add("new", "New list", "empty reset", pui::Icon::File, &pk_new, true);
    add("open", "Open list", "load json build", pui::Icon::Folder, &pk_open, true);
    add("save", "Save list", "json write export", pui::Icon::Download, &pk_save, true);
    add("select-all", "Select all assets", "selection", pui::Icon::Check, &pk_select_all, true);
    add("clear", "Clear selection", "deselect", pui::Icon::Close, &pk_clear, false);
    add("remove", "Remove selected assets", "delete entries", pui::Icon::Trash, &pk_remove, true);
    add("restore", "Bring back removed assets", "undo remove restore", pui::Icon::Refresh, &pk_restore, true);
    add("change-put", "Put the list into an RPAK", "patch change existing finished package add replace", pui::Icon::Plus,
        [] {
            if (!state["entries"].Empty())
                pk_change_package(false, ::rsr::PackageSave::copy);
        }, true);
    add("change-take", "Take the selected assets out of an RPAK", "patch change existing finished package remove", pui::Icon::Trash,
        [] {
            if (!selectedRows.empty())
                pk_change_package(true, ::rsr::PackageSave::copy);
        }, true);
    add("rescan", "Look for new files", "asset root rescan refresh disk", pui::Icon::Refresh, &pk_rescan, false);
    add(
        "properties", "Show Properties", "panel package asset", pui::Icon::Sliders, [] { pk().rightTab = 0; }, false,
        nullptr, pal::Kind::Panel);
    add(
        "json", "Show Advanced", "manifest json panel preview code text", pui::Icon::Code, [] { pk().rightTab = 1; }, false, nullptr,
        pal::Kind::Panel);
    add(
        "log", "Show build log", "output errors", pui::Icon::Log,
        [] {
            pk().rightTab = 1;
            pk().logOpen = true;
        },
        false, nullptr, pal::Kind::Panel);
    add(
        "grid", "Case view", "grid thumbnails pictures", pui::Icon::Grid, [] { pk().view = 0; }, false, nullptr,
        pal::Kind::Panel);
    add(
        "table", "Table view", "columns list", pui::Icon::List, [] { pk().view = 1; }, false, nullptr,
        pal::Kind::Panel);
    add(
        "target-r5", "Target Apex Season 3", "version v8 game apex legends r5", pui::Icon::Target, [] { pk_set_version(8); },
        true);
    add(
        "target-r2", "Target TF|2", "version v7 game titanfall r2", pui::Icon::Target, [] { pk_set_version(7); },
        true);
    add(
        "last-build", "Show the last build", "output files rpak starpak log", pui::Icon::RePackage,
        [] {
            pk().lastBuildOpen = true;
            pk().lastBuildAt = selected;
        },
        false, nullptr, pal::Kind::Panel);
    add("guide", "RePackage guide", "help how to", pui::Icon::Info, [] { pk().guideOpen = true; }, false);
}
void (*waitingKey)() = nullptr; /* pressed while the list was still being read or checked */
/* A key pressed in the short time after an edit or an opened list counts as soon as that is done. A build is long, and a
   dialog minutes after the key would surprise, so there the key is refused in words. */
void pk_key_command(void (*command)())
{
    if (!worker)
        command();
    else if (workerAction != "build")
        waitingKey = command;
    else
        pui::notify(pui::NotifyKind::Info, "The package is being built", "This key works again when the build is done");
}
void pk_keys()
{
    auto &io = ImGui::GetIO();
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
    {
        waitingKey = nullptr;
        return;
    }
    if (!worker && waitingKey)
        std::exchange(waitingKey, nullptr)();
    if (io.WantTextInput)
    {
        /* A field writes every letter into the list at once, so these work from inside it. The text of the Advanced
           page is only taken over by its own button. */
        const bool command = io.KeyCtrl && !io.KeyShift && !io.KeyAlt &&
                             (ImGui::IsKeyPressed(ImGuiKey_B, false) || ImGui::IsKeyPressed(ImGuiKey_N, false) ||
                              ImGui::IsKeyPressed(ImGuiKey_O, false) || ImGui::IsKeyPressed(ImGuiKey_S, false));
        if (!command || pk().rightTab == 1)
            return;
        ImGui::ClearActiveID();
    }
    auto press = [](ImGuiKey k) {
        return ImGui::IsKeyPressed(k, false);
    };
    if (io.KeyCtrl && !io.KeyShift && !io.KeyAlt)
    {
        if (press(ImGuiKey_B))
            pk_key_command(&pk_build);
        else if (press(ImGuiKey_N))
            pk_key_command(&pk_new);
        else if (press(ImGuiKey_O))
            pk_key_command(&pk_open);
        else if (press(ImGuiKey_S))
            pk_key_command(&pk_save);
        else if (press(ImGuiKey_A))
            pk_key_command(&pk_select_all);
    }
    else if (!io.KeyCtrl && !io.KeyAlt)
    {
        if (press(ImGuiKey_Tab) && !io.KeyShift && !ImGui::IsAnyItemActive())
            pk().rightTab = 1 - pk().rightTab;
        else if (press(ImGuiKey_Escape))
            pk_clear();
        else if (press(ImGuiKey_Delete))
            pk_key_command(&pk_remove);
    }
}

/* ---- font handles from the kit */
ImFont *pk_semibold()
{
    pui::push_font_semibold();
    ImFont *f = ImGui::GetFont();
    pui::pop_font();
    return f;
}
/* Middle ellipsis keeping the file name ("...\r97_custom.rpak"); callers show the full path on hover. */
const char *pk_mid(const char *path, float maxw, char *out, size_t n)
{
    ImFont *f = ImGui::GetFont();
    const float fs = ImGui::GetFontSize();
    const char *end = path + std::strlen(path);
    auto W = [&](const char *b, const char *e) {
        return f->CalcTextSizeA(fs, FLT_MAX, 0, b, e).x;
    };
    if (W(path, end) <= maxw)
        return path;
    const char *leaf = path;
    for (const char *c = path; *c; ++c)
        if ((*c == '/' || *c == '\\') && c[1])
            leaf = c;
    const float dots = W("...", nullptr);
    while (leaf < end && W(leaf, end) + dots > maxw)
    {
        ++leaf;
        while (leaf < end && (*leaf & 0xC0) == 0x80)
            ++leaf;
    }
    const float room = maxw - dots - W(leaf, end);
    int lo = 0, hi = int(leaf - path);
    if (room > 0)
        while (lo < hi)
        {
            const int mid = (lo + hi + 1) / 2;
            if (W(path, path + mid) <= room)
                lo = mid;
            else
                hi = mid - 1;
        }
    else
        hi = lo = 0;
    while (lo > 0 && (path[lo] & 0xC0) == 0x80)
        --lo;
    std::snprintf(out, n, "%.*s...%s", lo, path, leaf);
    return out;
}
/* "Model (RMDL)": friendly type plus the detected file format; never the raw RPAK type prefix. */
void pk_type_label(const PkRow &r, char *out, size_t n)
{
    if (*r.format)
        std::snprintf(out, n, "%s (%s)", r.type->label, r.format);
    else
        std::snprintf(out, n, "%s", r.type->label);
}
/* ---- tree column */
/* ---- tutorials: "repackage.run" takes a ';' list of commands and carries them out on a session of its own inside
   the tutorial workspace. The user's session is saved to its own file first, set aside, and put back on exit. */
struct PkTutorial
{
    bool active = false, revalidate = false;
    std::vector<std::string> queue;
    Document savedState;
    fs::path savedStateFile, savedRequestFile, savedValidationState, savedValidationRequest;
    std::set<unsigned long long> savedRows;
    unsigned long long savedAnchor = 0;
    int savedSelected = -1, savedView = 0, savedRightTab = 0, savedJsonMode = 0, savedTextSize = 0;
    std::string savedEditFields, savedStatus, savedFolderPath, savedEditText, savedJsonError;
    char savedFilter[sizeof(PkUi::filter)]{};
    bool savedLogOpen = false, savedMissingOpen = false, savedBuildPassed = false;
    double savedBuildSeconds = -1;
    std::vector<std::string> keptAdds; /* the user's own files, for the user's own list */
    /* what the current step asked for */
    std::string expectedName, watch, watchText, menu;
    std::vector<std::string> expectedPaths;
    std::map<std::string, bool> sectionWanted;
    std::map<std::string, int> sectionBefore, sectionOpenFrame;
};
PkTutorial &pk_tutorial()
{
    static PkTutorial t;
    return t;
}
bool pk_tutorial_active()
{
    return pk_tutorial().active;
}
void pk_tutorial_stop_workers()
{
    pk_end(worker, workerJob);
    pk_end(validationProcess, validationJob);
    workerAction.clear();
    workerGraphInputs.clear();
    workerGraphOutputs.clear();
    workerGraphBefore.clear();
}
void pk_tutorial_begin() /* only called while no worker runs and nothing is waiting to be added */
{
    auto &t = pk_tutorial();
    auto &u = pk();
    if (t.active)
        return;
    write(stateFile, json(state));
    t.revalidate = validationProcess || validationDue >= 0;
    pk_tutorial_stop_workers();
    t.savedStateFile = stateFile;
    t.savedRequestFile = requestFile;
    t.savedValidationState = validationState;
    t.savedValidationRequest = validationRequest;
    t.savedRows = selectedRows;
    t.savedAnchor = selectionAnchor;
    t.savedSelected = selected;
    t.savedEditFields = editFields;
    t.savedStatus = status;
    t.savedView = u.view;
    t.savedRightTab = u.rightTab;
    t.savedJsonMode = u.jsonMode;
    t.savedLogOpen = u.logOpen;
    t.savedMissingOpen = u.missingOpen;
    t.savedFolderPath = u.folderPath;
    t.savedEditText = u.editText;
    t.savedJsonError = u.jsonError;
    t.savedBuildPassed = u.lastBuildPassed;
    t.savedBuildSeconds = u.buildSeconds;
    std::memcpy(t.savedFilter, u.filter, sizeof u.filter);
    t.savedTextSize = textSize;
    const auto session = pui::tutorial::workspace() / "repackage" / "session";
    stateFile = session / "session.json";
    requestFile = session / "request.json";
    validationState = session / "validation-state.json";
    validationRequest = session / "validation-request.json";
    Document fresh;
    fresh.SetObject();
    fresh.AddMember("entries", Value(kArrayType), fresh.GetAllocator());
    fresh.AddMember("version", 8, fresh.GetAllocator());
    fresh.AddMember("keepDevOnly", true, fresh.GetAllocator());
    t.savedState.Swap(state);
    state.Swap(fresh);
    clearSelection();
    status.clear();
    u.folderPath.clear();
    u.folder = -1;
    u.filter[0] = 0;
    u.jsonMode = 0;
    u.logOpen = false;
    u.editText.clear();
    u.jsonError.clear();
    u.buildSeconds = -1;
    validationDue = -1;
    ++projectRevision;
    ++structRev;
    t.active = true;
}
void pk_tutorial_end()
{
    auto &t = pk_tutorial();
    auto &u = pk();
    t.queue.clear();
    t.menu.clear();
    t.watch.clear();
    t.watchText.clear();
    t.sectionWanted.clear();
    if (!t.active)
        return;
    t.active = false;
    pk_tutorial_stop_workers();
    pendingAdd.clear(); /* examples only: pk_tutorial_keep takes the user's files out before they get here */
    pendingAdd.swap(t.keptAdds); /* form() adds them to the user's list, which is back below */
    stateFile = t.savedStateFile;
    requestFile = t.savedRequestFile;
    validationState = t.savedValidationState;
    validationRequest = t.savedValidationRequest;
    state.Swap(t.savedState);
    t.savedState.SetNull();
    selectedRows = t.savedRows;
    selectionAnchor = t.savedAnchor;
    selected = t.savedSelected;
    editFields = t.savedEditFields;
    status = t.savedStatus;
    u.view = t.savedView;
    u.rightTab = t.savedRightTab;
    u.jsonMode = t.savedJsonMode;
    u.logOpen = t.savedLogOpen;
    u.missingOpen = t.savedMissingOpen;
    u.folderPath = t.savedFolderPath;
    u.editText = t.savedEditText;
    u.jsonError = t.savedJsonError;
    u.lastBuildPassed = t.savedBuildPassed;
    u.buildSeconds = t.savedBuildSeconds;
    std::memcpy(u.filter, t.savedFilter, sizeof u.filter);
    if (textSize != t.savedTextSize)
    {
        textSize = t.savedTextSize;
        saveAppearance();
    }
    ++projectRevision;
    ++structRev;
    validationDue = t.revalidate ? seconds() : -1;
}
/* Opens a manifest the user asked for during a tutorial. Runs from the Open button of its message. */
void pk_tutorial_open_kept(void *data)
{
    const std::string path = *static_cast<const std::string *>(data);
    switch_module(::rsr::state(), pui::Module::RePackage);
    if (worker)
        pui::notify(pui::NotifyKind::Info, "RePackage is busy", "Open the list again when it has finished", "Open",
                    &pk_tutorial_open_kept, data);
    else
        run("open", {}, path);
}
/* Called first by run(). While a tutorial runs, the user's own files must not end up in the example list, which is
   dropped on exit. Files are kept for the user's list. A manifest replaces a list, so it waits for the user's click.
   Returns true when it dealt with the call. */
bool pk_tutorial_keep(const char *action, const std::vector<std::string> &paths, const std::string &path)
{
    auto &t = pk_tutorial();
    const bool add = !std::strcmp(action, "add"), open = !std::strcmp(action, "open");
    if (!t.active || (!add && !open))
        return false;
    static std::set<std::string> manifests; /* stable addresses: the message keeps a pointer to the path */
    const auto keep_manifest = [&](const std::string &file) {
        auto &kept = const_cast<std::string &>(*manifests.insert(file).first);
        pui::notify(pui::NotifyKind::Info, "Your list is kept", "Click Open when the tutorial has ended", "Open",
                    &pk_tutorial_open_kept, &kept);
    };
    if (open)
    {
        if (pui::tutorial::in_workspace(path_utf8(path)))
            return false;
        keep_manifest(path);
        return true;
    }
    std::vector<std::string> examples;
    std::size_t files = 0;
    for (const auto &file : paths)
        if (pui::tutorial::in_workspace(path_utf8(file)))
            examples.push_back(file);
        else if (pk_is_manifest(file))
            keep_manifest(file);
        else
        {
            ++files;
            if (std::find(t.keptAdds.begin(), t.keptAdds.end(), file) == t.keptAdds.end())
                t.keptAdds.push_back(file);
        }
    if (examples.size() == paths.size())
        return false;
    if (files)
        pui::notify(pui::NotifyKind::Info, "Your files are kept", "They join your own list when the tutorial ends");
    if (!examples.empty())
        run("add", examples);
    return true;
}
std::string pk_tutorial_example(const std::string &relative)
{
    return path_text(pui::tutorial::example(relative.c_str()), false);
}
std::string pk_tutorial_asset_key(const std::string &path)
{
    auto key = pk_norm(path);
    const std::string packed = ".rpak";
    if (key.ends_with(packed))
        key.resize(key.size() - packed.size());
    return key;
}
void pk_tutorial_expect(const std::string &relative)
{
    auto &t = pk_tutorial();
    t.expectedName.clear();
    t.expectedPaths.clear();
    std::ifstream f(path_utf8(pk_tutorial_example(relative)), std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(f)), {});
    Document d;
    d.Parse(text.c_str());
    if (d.HasParseError() || !d.IsObject())
        return;
    t.expectedName = get(d, "name");
    if (d.HasMember("files") && d["files"].IsArray())
        for (const auto &file : d["files"].GetArray())
            if (file.IsObject())
                t.expectedPaths.push_back(pk_tutorial_asset_key(get(file, "_path")));
}
bool pk_tutorial_listed() /* every asset of the expected manifest is in the list */
{
    const auto &t = pk_tutorial();
    if (t.expectedPaths.empty())
        return false;
    for (const auto &want : t.expectedPaths)
        if (std::none_of(pk().rows.begin(), pk().rows.end(),
                         [&](const auto &row) { return pk_tutorial_asset_key(row.path) == want; }))
            return false;
    return true;
}
int pk_tutorial_row(const std::string &name)
{
    for (const auto &row : pk().rows)
        if (row.name == name)
            return row.index;
    return -1;
}
int pk_tutorial_count(const char *type)
{
    return int(std::count_if(pk().rows.begin(), pk().rows.end(),
                             [&](const auto &row) { return !std::strcmp(row.type->code, type); }));
}
bool pk_tutorial_active_type(const char *type)
{
    if (selected < 0 || selectedRows.empty())
        return false;
    for (const auto &row : pk().rows)
        if (row.index == selected)
            return !std::strcmp(row.type->code, type);
    return false;
}
void pk_tutorial_run(const std::string &token)
{
    auto &t = pk_tutorial();
    auto &u = pk();
    const auto eq = token.find('=');
    const std::string verb = token.substr(0, eq), arg = eq == std::string::npos ? std::string() : token.substr(eq + 1);
    if (verb == "open" || verb == "manifest")
    {
        pk_tutorial_expect(arg);
        if (verb == "open" || !pk_tutorial_listed() || get(state, "name") != t.expectedName)
        {
            clearSelection();
            run("open", {}, pk_tutorial_example(arg));
        }
    }
    else if (verb == "expect")
        pk_tutorial_expect(arg);
    else if (verb == "empty")
    {
        if (!u.rows.empty() || get(state, "name").empty())
            pk_new();
    }
    else if (verb == "new")
        pk_new();
    else if (verb == "validate")
        pk_validate();
    else if (verb == "load")
    {
        std::vector<std::string> add;
        for (std::size_t at = 0; at <= arg.size();)
        {
            const auto end = std::min(arg.find(',', at), arg.size());
            const auto file = pk_tutorial_example(arg.substr(at, end - at));
            const auto key = graph_path_key(file);
            if (std::none_of(u.rows.begin(), u.rows.end(),
                             [&](const auto &row) { return !row.source.empty() && graph_path_key(row.source) == key; }))
                add.push_back(file);
            at = end + 1;
        }
        if (!add.empty())
            run("add", add);
    }
    else if (verb == "remove")
        pk_remove();
    else if (verb == "tab")
        u.rightTab = arg == "manifest" ? 1 : 0;
    else if (verb == "json")
    {
        if (arg == "edit" && u.jsonMode == 0)
        {
            u.editText = jsonSyntaxPreview.text;
            u.jsonError.clear();
        }
        u.jsonMode = arg == "edit" ? 1 : 0;
    }
    else if (verb == "json_name")
    {
        /* Replaces the package name where the text says "name": "<current name>". */
        const std::string now = "\"" + get(state, "name") + "\"";
        for (auto at = u.editText.find("\"name\""); at != std::string::npos; at = u.editText.find("\"name\"", at + 1))
        {
            const auto value = u.editText.find_first_not_of(" \t\r\n:", at + 6);
            if (value != std::string::npos && !u.editText.compare(value, now.size(), now))
            {
                u.editText.replace(value, now.size(), "\"" + arg + "\"");
                break;
            }
        }
    }
    else if (verb == "log")
        u.logOpen = arg == "open";
    else if (verb == "disk")
        u.missingOpen = arg == "open";
    else if (verb == "view")
        u.view = arg == "table" ? 1 : 0;
    else if (verb == "filter")
        std::snprintf(u.filter, sizeof u.filter, "%s", arg.c_str());
    else if (verb == "folder")
    {
        u.folder = -1;
        u.folderPath.clear();
        if (arg != "all")
            for (int i = 0; i < int(u.folders.size()); ++i)
                if (u.folders[i].shown && (arg == "some" || u.folders[i].path == arg))
                {
                    u.folder = i;
                    u.folderPath = u.folders[i].path;
                    break;
                }
    }
    else if (verb == "select" || verb == "also")
    {
        const int row = pk_tutorial_row(arg);
        if (verb == "select" && row < 0)
            clearSelection();
        else if (row >= 0 && !(verb == "also" && selectedRows.contains(rowId(row))))
            selectRow(row, verb == "also", false);
    }
    else if (verb == "menu")
        t.menu = arg;
    else if (verb == "section" || verb == "close")
        t.sectionWanted[arg] = verb == "section";
    else if (verb == "version")
        pk_set_version(arg == "7" ? 7 : 8);
    else if (verb == "watch")
        t.watch = arg;
    else if (verb == "watch_text")
        t.watchText = arg;
}
/* Call directly before a section_header or more_options with the same label or id. Remembers whether the user had the
   section open, applies what the step asked for, and puts the user's choice back on the first draw after the tutorial. */
void pk_tutorial_section(const char *label)
{
    auto &t = pk_tutorial();
    if (!t.active && t.sectionBefore.empty())
        return;
    auto *storage = ImGui::GetStateStorage();
    const ImGuiID id = ImGui::GetID(label);
    if (!t.active)
    {
        const auto before = t.sectionBefore.find(label);
        if (before == t.sectionBefore.end())
            return;
        if (before->second >= 0)
            storage->SetBool(id, before->second != 0);
        else
            for (auto *pair = storage->Data.begin(); pair != storage->Data.end(); ++pair)
                if (pair->key == id)
                {
                    storage->Data.erase(pair);
                    break;
                }
        t.sectionBefore.erase(before);
        return;
    }
    t.sectionBefore.try_emplace(label, storage->GetInt(id, -1));
    if (const auto want = t.sectionWanted.find(label); want != t.sectionWanted.end())
    {
        storage->SetBool(id, want->second);
        t.sectionWanted.erase(want);
    }
}
void pk_tutorial_section_open(const char *label) /* first line inside an open section */
{
    if (pk_tutorial().active)
        pk_tutorial().sectionOpenFrame[label] = ImGui::GetFrameCount();
}
bool pk_tutorial_is_open(const char *label)
{
    const auto &seen = pk_tutorial().sectionOpenFrame;
    const auto found = seen.find(label);
    return found != seen.end() && found->second >= ImGui::GetFrameCount() - 1;
}
void pk_tutorial_frame()
{
    auto &t = pk_tutorial();
    auto &u = pk();
    if (const char *asked = RSR_TUT_REQUEST("repackage.run"))
    {
        const std::string list = asked;
        for (std::size_t at = 0; at <= list.size();)
        {
            const auto end = std::min(list.find(';', at), list.size());
            if (end > at)
                t.queue.push_back(list.substr(at, end - at));
            at = end + 1;
        }
        pui::tutorial::on_exit([] { pk_tutorial_end(); });
    }
    while (!t.queue.empty() && !worker && pendingAdd.empty())
    {
        pk_tutorial_begin();
        std::error_code ec;
        fs::create_directories(stateFile.parent_path(), ec);
        if (u.builtRev != structRev)
        {
            pk_rebuild();
            pk_rebuild_visible();
        }
        const auto token = t.queue.front();
        t.queue.erase(t.queue.begin());
        pk_tutorial_run(token);
    }
    const bool ready = t.active && t.queue.empty() && !worker && pendingAdd.empty() && !u.scan;
    const bool checked = ready && !validationProcess && validationDue < 0;
    const bool watched = !t.watch.empty() && pk_tutorial_row(t.watch) >= 0;
    RSR_TUT_STATE("repackage.unsaved", !t.active && (worker || !pendingAdd.empty()));
    RSR_TUT_STATE("repackage.idle", ready);
    RSR_TUT_STATE("repackage.has_table", ready && pk_tutorial_count("dtbl") > 0);
    RSR_TUT_STATE("repackage.has_textures", ready && pk_tutorial_count("txtr") > 1);
    RSR_TUT_STATE("repackage.has_material", ready && pk_tutorial_count("matl") > 0);
    RSR_TUT_STATE("repackage.has_errors", checked && u.errors > 0);
    RSR_TUT_STATE("repackage.example_name", ready && !t.expectedName.empty() && get(state, "name") == t.expectedName);
    RSR_TUT_STATE("repackage.example_name_checked", checked && !u.errors && !t.expectedName.empty() && get(state, "name") == t.expectedName);
    RSR_TUT_STATE("repackage.example_list", ready && pk_tutorial_listed());
    RSR_TUT_STATE("repackage.list_empty", ready && u.rows.empty());
    RSR_TUT_STATE("repackage.folder_open", ready && u.folder >= 0);
    RSR_TUT_STATE("repackage.folder_all_shown", ready && u.folder < 0);
    RSR_TUT_STATE("repackage.selected", ready && !selectedRows.empty());
    RSR_TUT_STATE("repackage.selected_none", ready && selectedRows.empty());
    RSR_TUT_STATE("repackage.selected_several", ready && selectedRows.size() > 1);
    RSR_TUT_STATE("repackage.selected_table", ready && pk_tutorial_active_type("dtbl"));
    RSR_TUT_STATE("repackage.selected_texture", ready && pk_tutorial_active_type("txtr"));
    RSR_TUT_STATE("repackage.selected_material", ready && pk_tutorial_active_type("matl"));
    RSR_TUT_STATE("repackage.filter_as_asked", ready && !t.watchText.empty() && t.watchText == u.filter);
    RSR_TUT_STATE("repackage.unfiltered", ready && !u.filter[0]);
    RSR_TUT_STATE("repackage.table_view", ready && u.view == 1);
    RSR_TUT_STATE("repackage.manifest_tab", ready && u.rightTab == 1);
    RSR_TUT_STATE("repackage.properties_tab", ready && u.rightTab == 0);
    RSR_TUT_STATE("repackage.json_edit", ready && u.rightTab == 1 && u.jsonMode == 1);
    RSR_TUT_STATE("repackage.json_as_asked", ready && u.jsonMode == 1 && !t.watchText.empty() && u.editText.find(t.watchText) != std::string::npos);
    RSR_TUT_STATE("repackage.log_open", ready && u.rightTab == 1 && u.logOpen);
    RSR_TUT_STATE("repackage.disk_open", ready && u.missingOpen);
    RSR_TUT_STATE("repackage.watched_in_list", ready && watched);
    RSR_TUT_STATE("repackage.watched_gone", ready && !t.watch.empty() && !watched);
    RSR_TUT_STATE("repackage.version_7", ready && pk_version() == 7);
    RSR_TUT_STATE("repackage.version_8", ready && pk_version() == 8);
    RSR_TUT_STATE("repackage.links_open", ready && pk_tutorial_is_open("Extra settings"));
    RSR_TUT_STATE("repackage.streams_open", ready && pk_tutorial_is_open("Streams"));
    RSR_TUT_STATE("repackage.appearance_open", ready && pk_tutorial_is_open("pk-appearance"));
}
#include "modules/RePackage/repackage_case.inl"
#include "modules/RePackage/repackage_sheet.inl"

/* ---- header */
void pk_status_label()
{
    auto &u = pk();
    if (worker)
    {
        std::snprintf(u.logLabel, sizeof u.logLabel, "%s",
                      workerAction != "build" ? "Updating" : buildCancelling ? "Cancelling" : "Building RPAK");
        u.logTone = pui::Tone::Accent;
        return;
    }
    if (u.buildSeconds >= 0 && u.lastBuildPassed && status.starts_with("Built "))
    {
        std::snprintf(u.logLabel, sizeof u.logLabel, "%s in %.1f s", status.c_str(), u.buildSeconds);
        u.logTone = pui::Tone::Ok;
        return;
    }
    if (u.buildSeconds >= 0 && !u.lastBuildPassed && status.starts_with("Error"))
    {
        std::snprintf(u.logLabel, sizeof u.logLabel, "Build failed");
        u.logTone = pui::Tone::Err;
        return;
    }
    /* what has to be resolved comes first; with nothing to report, say whether the package can be built */
    if (status.empty() || status.starts_with("Built ") || (u.errors && !u.rows.empty() && !pk_action_failed()))
    {
        const bool none = u.rows.empty();
        if (u.errors && !none)
            std::snprintf(u.logLabel, sizeof u.logLabel, "%d to resolve", u.errors);
        else
            std::snprintf(u.logLabel, sizeof u.logLabel, "%s", none ? "No assets" : "Ready");
        u.logTone = none ? pui::Tone::Dim : u.errors ? pui::Tone::Err : pui::Tone::Ok;
        return;
    }
    const bool bad =
        status.starts_with("Error") || status.starts_with("Could not");
    if (status.size() > 56)
    {
        std::snprintf(u.logLabel, sizeof u.logLabel, "%.53s...", status.c_str());
    }
    else
        std::snprintf(u.logLabel, sizeof u.logLabel, "%s", status.c_str());
    u.logTone = bad ? pui::Tone::Err : pui::Tone::Dim;
}
void pk_header()
{
    auto &u = pk();
    const auto &m = pui::met();
    pui::Module next = pui::Module::RePackage;
    pui::area_header_begin("repackage-header", pui::Module::RePackage, &next);
    const bool idle = worker == nullptr, building = !idle && pk_packs();
    if (pui::header_menu_begin("Package"))
    {
        if (ImGui::IsWindowAppearing())
            RSR_TUT_EVENT("repackage.manifest_menu_opened");
        if (ImGui::MenuItem("New list", "Ctrl+N", false, idle))
            pk_new();
        RSR_TUT_TARGET("repackage.menu.new");
        if (ImGui::MenuItem("Open list...", "Ctrl+O", false, idle))
            pk_open();
        if (ImGui::MenuItem("Save list...", "Ctrl+S", false, idle))
            pk_save();
        RSR_TUT_TARGET("repackage.menu.save");
        ImGui::Separator();
        if (ImGui::MenuItem("Build RPAK", "Ctrl+B", false,
                            idle && u.packerFound && !u.rows.empty() && (!u.errors || pk_action_failed())))
            pk_build();
        if (ImGui::MenuItem("Cancel build", nullptr, false, building && !buildCancelling))
            pk_cancel_build();
        if (ImGui::MenuItem("Open output folder"))
            pk_open_output();
        RSR_TUT_TARGET("repackage.menu.open_output");
        if (ImGui::MenuItem("Last build", nullptr, false, !u.build.files.empty()))
        {
            u.lastBuildOpen = true;
            u.lastBuildAt = selected;
        }
        ImGui::Separator();
        if (ImGui::BeginMenu("Appearance"))
        {
            ImGui::TextUnformatted("Text size");
            ImGui::SetNextItemWidth(160 * m.scale);
            bool changed = pk_font_picker();
            if (ImGui::MenuItem("Reset"))
            {
                textSize = 19;
                changed = true;
            }
            if (changed)
                saveAppearance();
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("RePackage guide"))
            u.guideOpen = true;
        RSR_TUT_CONTROL("repackage.menu.guide");
        if (ImGui::MenuItem("Credits"))
            u.creditsOpen = true;
        RSR_TUT_CONTROL("repackage.menu.credits");
        pui::header_menu_end();
    }
    if (pui::header_menu_begin("Assets"))
    {
        if (ImGui::IsWindowAppearing())
            RSR_TUT_EVENT("repackage.assets_menu_opened");
        if (ImGui::MenuItem("Add files...", nullptr, false, idle))
            pk_add();
        if (ImGui::MenuItem("Add files unchanged...", nullptr, false, idle && pk_raw_fits()))
            pk_add_unchanged();
        tip("For a file RePackage does not know. The game gets it exactly as it is.");
        if (ImGui::MenuItem("Find linked files", nullptr, false, idle))
            pk_discover();
        if (ImGui::MenuItem("Check", nullptr, false, idle))
            pk_validate();
        if (ImGui::MenuItem("Look for new files"))
            pk_rescan();
        RSR_TUT_CONTROL("repackage.menu.rescan");
        ImGui::Separator();
        if (ImGui::MenuItem("Remove selected", "Del", false, idle && !selectedRows.empty()))
            pk_remove();
        if (ImGui::MenuItem("Bring back removed assets", nullptr, false, idle && !u.removed.empty()))
            pk_restore();
        pui::header_menu_end();
    }
    if (pui::header_menu_begin("Change an RPAK"))
    {
        const auto change = [&](const char *label, bool take, const char *about, const char *missing) {
            const bool open = ImGui::BeginMenu(label, idle && !missing);
            if (!open && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", !idle ? "Wait until RePackage is finished." : missing ? missing : about);
            if (!open)
                return;
            if (const auto how = ::rsr::package_save_items(true))
                pk_change_package(take, *how);
            ImGui::EndMenu();
        };
        const char *const packer = u.packerFound ? nullptr : "RePackage.exe is missing. Choose it in Properties.";
        change("Put the list into an RPAK", false,
               "Adds the assets of this list to an RPAK you already have.\nAn asset with the same path is replaced. Choose how to save, then pick the RPAK.",
               packer                               ? packer
               : u.rows.empty()                     ? "Add the new or changed assets to the list first."
               : u.errors && !pk_action_failed()    ? "Resolve what Properties lists first."
                                                    : nullptr);
        change("Take the selected out of an RPAK", true,
               "Removes the assets selected in this list from an RPAK you already have.\nChoose how to save, then pick the RPAK.",
               packer ? packer : selectedRows.empty() ? "Select the assets to take out in the list first." : nullptr);
        pui::header_menu_end();
    }
    if (pui::header_menu_begin("Select"))
    {
        if (ImGui::IsWindowAppearing())
            RSR_TUT_EVENT("repackage.select_menu_opened");
        if (ImGui::MenuItem("Select all", "Ctrl+A", false, idle))
            pk_select_all();
        if (ImGui::MenuItem("Clear selection", "Esc", false, !selectedRows.empty()))
            pk_clear();
        RSR_TUT_CONTROL("repackage.menu.clear_selection");
        if (ImGui::MenuItem("Remove selected", "Del", false, idle && !selectedRows.empty()))
            pk_remove();
        pui::header_menu_end();
    }
    pui::header_gap();
    if (!u.rows.empty() || *pk_str(state, "name"))
    {
        /* package name; a click shows the package itself */
        const char *name = *pk_str(state, "name") ? pk_str(state, "name") : "Unnamed package";
        const auto bold = plate::type(plate::Face::Semi, 18), fine = plate::type(plate::Face::Body, 16);
        const float line = m.control_h, gap = 8 * m.scale;
        const float savedW = *u.saved ? plate::width(fine, u.saved) + gap : 0;
        const float room = std::max(60 * m.scale, ImGui::GetWindowWidth() * .5f - u.targetW * .5f - ImGui::GetCursorPosX() - 2 * gap);
        /* 1 pixel over, so that an exact fit is not shortened by rounding */
        const float w = std::min(room, std::ceil(plate::width(bold, name)) + 1 + savedW + 2 * gap);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("package", {w, line}))
        {
            u.rightTab = 0;
            pk_clear();
        }
        RSR_TUT_CONTROL("repackage.header.summary");
        if (ImGui::IsItemHovered())
            plate::fill(p, {p.x + w, p.y + line}, IM_COL32(255, 255, 255, 18), 4 * m.scale);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s\n%d assets, %s. Click for package properties.", name, int(u.rows.size()), u.size);
        const float end = p.x + w - gap - savedW;
        pc_path(bold, {p.x + gap, p.y}, line, end, pui::tok().text, name);
        if (*u.saved)
            plate::text(fine, {std::min(end, p.x + gap + plate::width(bold, name)) + gap, p.y}, line, pui::tok().dim,
                        u.saved);
        pui::header_gap();
    }
    {
        static const std::string names[] = {pk_target_name(8), pk_target_name(7)};
        static const char *const targets[] = {names[0].c_str(), names[1].c_str()};
        int target = pk_version() == 7 ? 1 : 0;
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), (ImGui::GetWindowWidth() - u.targetW) * .5f));
        ImGui::BeginDisabled(!idle);
        ImGui::BeginGroup();
        if (pui::segmented("pk-target", &target, targets, 2))
            pk_set_version(target == 1 ? 7 : 8);
        ImGui::EndGroup();
        u.targetW = ImGui::GetItemRectSize().x;
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip(
                "The game this package is for. Files made for the other game are not converted here, RePort does that.");
    }
    pui::header_gap();
    ImGui::BeginDisabled(!idle);
    if (pui::secondary_button("Check", pui::Icon::Check))
        pk_validate();
    ImGui::EndDisabled();
    tip("Look for problems without building. This also runs by itself after each change.");
    pui::HeaderTail tail;
    pk_status_label();
    char shortLog[160];
    const float freeWidth = ImGui::GetContentRegionAvail().x - 220 * m.scale;
    tail.log_label =
        u.logLabel[0] && freeWidth > 60 * m.scale ? pk_mid(u.logLabel, freeWidth, shortLog, sizeof shortLog) : nullptr;
    tail.log_tone = u.logTone;
    tail.primary_label = building ? "Cancel build" : "Build RPAK";
    tail.primary_icon = building ? pui::Icon::Stop : pui::Icon::Play;
    const bool blocked = u.errors && !pk_action_failed();
    tail.primary_enabled = building ? !buildCancelling : idle && u.packerFound && !u.rows.empty() && !blocked;
    tail.primary_tooltip =
        building ? "Stop the build. The files of the build before it stay as they are."
        : blocked && !u.rows.empty() ? "Resolve what Properties lists first."
        : u.rows.empty()           ? "Add assets first."
        : u.packerFound
            ? "Build the package into the output folder (Ctrl+B)."
            : "RePackage.exe is missing. Choose it in Properties.";
    const int r = pui::area_header_end(tail);
    if (r & pui::HeaderLogClicked)
    {
        u.rightTab = blocked ? 0 : 1;
        u.logOpen = u.logOpen || !blocked;
    }
    if (r & pui::HeaderPrimaryClicked)
        building ? pk_cancel_build() : pk_build();
    (void)m;
    if (next != pui::Module::RePackage)
        switch_module(::rsr::state(), next);
}
void pk_dialogs()
{
    auto &u = pk();
    if (u.guideOpen)
    {
        ImGui::OpenPopup("RePackage guide");
        u.guideOpen = false;
    }
    if (u.creditsOpen)
    {
        ImGui::OpenPopup("RePackage credits");
        u.creditsOpen = false;
    }
    ImGui::SetNextWindowSize({ImGui::GetFontSize() * 30, 0}, ImGuiCond_Appearing);
    if (ImGui::BeginPopup("RePackage guide"))
    {
        if (ImGui::IsWindowAppearing())
            RSR_TUT_EVENT("repackage.guide_opened");
        pui::section_title("REPACKAGE GUIDE");
        ImGui::TextWrapped(
            "1. Choose the asset folder and output folder in Properties.\n"
            "2. Add files or drop them anywhere on RePackage.\n"
            "3. Fix what Properties lists, if anything.\n"
            "4. Click Build RPAK. Save the list if you want to build it again later.\n"
            "To change an RPAK you already have, use the menu Change an RPAK.");
        RSR_TUT_TARGET_WINDOW("repackage.guide");
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowSize({ImGui::GetFontSize() * 26, 0}, ImGuiCond_Appearing);
    if (ImGui::BeginPopup("RePackage credits"))
    {
        if (ImGui::IsWindowAppearing())
            RSR_TUT_EVENT("repackage.credits_opened");
        pui::section_title("CREDITS");
        ImGui::TextWrapped(
            "RePackage, the RPAK packer. Package list format research: r-ex and contributors.\n"
            "Dear ImGui: Omar Cornut and contributors (MIT).\n"
            "RapidJSON: Tencent and Milo Yip (MIT).\n"
            "RSX asset schemas: r-ex and contributors.\n"
            "Full notices: THIRD_PARTY_NOTICES.txt.");
        RSR_TUT_TARGET_WINDOW("repackage.credits");
        ImGui::EndPopup();
    }
}
void form(const fs::path &)
{
    auto &u = pk();
    const auto &m = pui::met();
    pk_register_palette();
    ::rsr::ui::palette::set_context("repackage");
    if (ImGui::IsWindowAppearing())
        u.builtRev = 0;
    if (!worker && !pendingAdd.empty())
    {
        std::vector<std::string> next;
        next.swap(pendingAdd);
        run("add", next);
    }
    if (u.scan && u.scan->done)
    {
        u.disk = std::move(u.scan->files);
        u.scan.reset();
        pk_missing();
        u.visibleRev = 0;
    }
    if (u.builtRev != structRev)
        pk_rebuild();
    if (u.visibleRev != structRev || u.visibleFolder != u.folder || std::strcmp(u.visibleFilter, u.filter))
        pk_rebuild_visible();
    pk_tutorial_frame();
    pk_keys();
    if (u.builtRev != structRev)
    {
        pk_rebuild();
        pk_rebuild_visible();
    }
    const ImVec2 headerAt = ImGui::GetCursorScreenPos();
    pk_header();
    RSR_TUT_TARGET_RECT("repackage.header", headerAt,
                        ImVec2(headerAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
    if (u.builtRev != structRev)
    {
        pk_rebuild();
        pk_rebuild_visible();
    }
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float h = std::max(100.f, avail.y);
    /* nothing to list or inspect yet: the start page has the whole width. A failed action keeps the panels, which say why;
       a tutorial points at them. */
    if (u.rows.empty() && !pk_action_failed() && !pui::tutorial::g_live)
    {
        ImGui::BeginChild("pk-centre", {0, h}, ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        pk_centre();
        RSR_TUT_TARGET_WINDOW("repackage.panel.centre");
        ImGui::EndChild();
        pk_dialogs();
        return;
    }
    const auto panes = pui::pane_sides(
        ImGui::GetCursorScreenPos(), {avail.x, h},
        {"repackage.tree", std::clamp(avail.x * .17f, 250 * m.scale, 328 * m.scale), pui::pane_list_least()},
        {"repackage.props", std::clamp(avail.x * .24f, 340 * m.scale, 456 * m.scale), pui::pane_form_least()},
        pui::pane_form_least(), 1);
    const float treeW = panes.first, centreW = panes.rest;
    const ImGuiWindowFlags still = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    ImGui::BeginChild("pk-tree", {treeW, h}, ImGuiChildFlags_None, still);
    pk_tree();
    RSR_TUT_TARGET_WINDOW("repackage.panel.tree");
    ImGui::EndChild();
    ImGui::SameLine(0, 1);
    ImGui::BeginChild("pk-centre", {centreW, h}, ImGuiChildFlags_None, still);
    pk_centre();
    RSR_TUT_TARGET_WINDOW("repackage.panel.centre");
    ImGui::EndChild();
    ImGui::SameLine(0, 1);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, plate::rgb(0x2a2d33));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, plate::rgb(0x1d2024));
    ImGui::PushStyleColor(ImGuiCol_Border, plate::rgb(0x454a53));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {20 * m.scale, 16 * m.scale});
    ImGui::BeginChild("pk-right", {0, h}, ImGuiChildFlags_AlwaysUseWindowPadding, still);
    ImGui::PopStyleVar();
    pk_right();
    RSR_TUT_TARGET_WINDOW("repackage.panel.right");
    ImGui::EndChild();
    ImGui::PopStyleColor(3);
    pk_dialogs();
}

/* --ui-capture input (capture_sample): RUT_CAPTURE_OPEN is a ';' list of files, folders or one RePak manifest. It
   enters through the shell drop list (process_conversion_drops expands folders, then run("add"), which opens a
   manifest). RUT_CAPTURE_SELECT selects the first entry whose package path or source contains the text. A capture
   with input keeps its session in a per-process temp folder so the saved RePackage session is never replaced. */
std::vector<std::string> captureOpen;
std::string captureSelect;
bool captureRequested = false, captureQueued = false, captureSelected = false;
std::wstring capture_env(const wchar_t *name)
{
    std::vector<wchar_t> b(32768);
    const auto n = ::rsr::env_setting_w(name, b.data(), DWORD(b.size()));
    return n && n < b.size() ? std::wstring(b.data(), n) : std::wstring();
}
void capture_sample(State &)
{
    const auto open = capture_env(L"RUT_CAPTURE_OPEN");
    captureOpen.clear();
    for (std::size_t at = 0; at <= open.size();)
    {
        auto end = open.find(L';', at);
        if (end == std::wstring::npos)
            end = open.size();
        auto part = open.substr(at, end - at);
        part.erase(0, part.find_first_not_of(L" \t\""));
        part.erase(part.find_last_not_of(L" \t\"") + 1);
        if (!part.empty())
            captureOpen.push_back(path_text(fs::path(part), false));
        at = end + 1;
    }
    captureSelect = lower(utf8(capture_env(L"RUT_CAPTURE_SELECT")));
    captureRequested = !captureOpen.empty();
    captureQueued = false;
    captureSelected = captureSelect.empty();
}
bool initialized = false;
bool capture_loading()
{
    if (!captureRequested)
        return initialized && pk_start_loading();
    return !initialized || !captureQueued || worker || !pendingAdd.empty() ||
           !::rsr::state().dropped[PackingPage].empty() || pk().scan || !captureSelected;
}
void capture_select()
{
    if (captureSelected || worker || !pendingAdd.empty() || !::rsr::state().dropped[PackingPage].empty() ||
        !state.HasMember("entries") || !state["entries"].IsArray())
        return;
    captureSelected = true;
    auto &entries = state["entries"];
    for (int i = 0; i < int(entries.Size()); ++i)
        if (lower(get(entries[i], "_path")).find(captureSelect) != std::string::npos ||
            lower(get(entries[i], "source")).find(captureSelect) != std::string::npos)
        {
            selectRow(i, false, false);
            return;
        }
}
void draw_embedded(const fs::path &base)
{
    if (!initialized)
    {
        auto session = rsr::workspace_root() / "projects/packing-native";
        if (captureRequested)
            session = fs::temp_directory_path() / ("rut-capture-repackage-" + std::to_string(GetCurrentProcessId()));
        fs::create_directories(session);
        app = session;
        stateFile = session / "session.json";
        requestFile = session / "request.json";
        validationState = session / "validation-state.json";
        validationRequest = session / "validation-request.json";
        load();
        loadAppearance();
        if (!state.IsObject())
            state.SetObject();
        auto &a = state.GetAllocator();
        if (!state.HasMember("entries") || !state["entries"].IsArray())
        {
            state.SetObject();
            state.AddMember("entries", Value(kArrayType), a);
        }
        if (!state.HasMember("version"))
            state.AddMember("version", 8, a);
        if (!state.HasMember("keepDevOnly"))
            state.AddMember("keepDevOnly", true, a);
        if (!state["entries"].Empty() && get(state, "contents").empty())
            validationDue = seconds(); /* RUT was closed before the last edit was checked */
        initialized = true;
    }
    if (captureRequested && !captureQueued)
    {
        captureQueued = true;
        auto &pending = ::rsr::state().dropped[PackingPage];
        pending.insert(pending.end(), captureOpen.begin(), captureOpen.end());
    }
    poll();
    if (captureRequested && captureQueued)
        capture_select();
    pollValidation();
    if (!state.HasMember("entries"))
    {
        ImGui::TextUnformatted("Initializing Asset Packing Tool...");
        return;
    }
    ImGui::PushFont(nullptr, pk_font_size());
    form(base);
    ImGui::PopFont();
}
bool building()
{
    if (!initialized)
        return false;
    poll();
    return worker && workerAction == "build";
}
/* The manifest itself is kept between runs; files that are still being added are not in it yet. */
bool confirm_close(HWND owner)
{
    if (!initialized || (pendingAdd.empty() && (!worker || workerAction != "add")) ||
        rsr::dialogs::message(owner, L"Files are still being added to the package. Close without them?", L"RePackage",
                              MB_YESNO | MB_ICONQUESTION, {L"&Close", L"&Keep open"}) == IDYES)
        return true;
    ::rsr::universal_internal::state().page = PackingPage;
    ::rsr::universal_internal::state().workspace = true;
    return false;
}
void shutdown()
{
    if (!initialized)
        return;
    if (!worker)
        write(stateFile, json(state));
    if (worker && workerAction == "build")
    {
        /* time to put the output folder back; if that is not enough, the next build into it does the rest */
        pk_cancel_build();
        WaitForSingleObject(worker, 2000);
        ::rsr::ui::job_log::ended(workerId, ::rsr::ui::job_log::kCancelled);
    }
    if (worker && workerAction == "save")
        WaitForSingleObject(worker, 5000);
    pk_end(worker, workerJob);
    pk_end(validationProcess, validationJob);
}
// Isolated demo data for --ui-capture RePackage only.
void pk_test_dds(const fs::path &file, int w, int h, unsigned rgb)
{
    std::string b(128, '\0');
    auto u32 = [&](size_t o, unsigned v) {
        std::memcpy(&b[o], &v, 4);
    };
    std::memcpy(&b[0], "DDS ", 4);
    u32(4, 124);
    u32(8, 0x2100F);
    u32(12, unsigned(h));
    u32(16, unsigned(w));
    u32(20, unsigned(w * 4));
    u32(28, 6);
    u32(76, 32);
    u32(80, 0x41);
    u32(88, 32);
    u32(92, 0x00ff0000);
    u32(96, 0x0000ff00);
    u32(100, 0x000000ff);
    u32(104, 0xff000000);
    u32(108, 0x401008);
    for (int level = 0; level < 6; ++level, w /= 2, h /= 2)
    {
        const auto offset = b.size();
        b.resize(offset + size_t(w) * h * 4);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
            {
                const size_t o = offset + (size_t(y) * w + x) * 4;
                const float g = 1.f - .45f * float(x + y) / float(w + h);
                b[o] = char(int((rgb & 255) * g));
                b[o + 1] = char(int(((rgb >> 8) & 255) * g));
                b[o + 2] = char(int(((rgb >> 16) & 255) * g));
                b[o + 3] = char(255);
            }
    }
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary).write(b.data(), std::streamsize(b.size()));
}
void pk_test_fixture(int variant)
{
    const auto dir = executable().parent_path() / "rut-repackage-fixture";
    const auto assets = dir / "assets";
    struct F
    {
        const char *path;
        const char *type;
        const char *format;
        const char *fileVersion;
        const char *outVersion;
        bool verified;
        unsigned rgb;
        int kb;
    };
    static const F files[] = {
        {"mdl/weapons/r97/w_r97.rmdl", "mdl_", "RMDL", "v10", "v10", true, 0, 212},
        {"material/models/weapons/r97/r97_col.json", "matl", "Material JSON", "Not stored", "v15", true, 0, 4},
        {"texture/models/weapons/r97/r97_albedo.dds", "txtr", "DDS", "BC7 sRGB", "v8", true, 0x7a5a40, 5400},
        {"texture/models/weapons/r97/r97_normal.dds", "txtr", "DDS", "BC5", "v8", true, 0x8080ff, 5400},
        {"texture/models/weapons/r97/r97_gloss.dds", "txtr", "DDS", "BC4", "v8", true, 0x9a9a9a, 1400},
        {"texture/models/weapons/r97/r97_ao.dds", "txtr", "DDS", "BC4", "v8", true, 0xd0d0d0, 1400},
        {"texture/models/weapons/r97/r97_cavity.dds", "txtr", "DDS", "BC4", "v8", true, 0x606060, 1400},
        {"texture/models/weapons/r97/r97_spec.dds", "txtr", "DDS", "Unknown", "v8", false, 0xb08850, 2700},
        {"animrig/weapons/r97.rrig", "arig", "RRIG", "v4", "v4", true, 0, 38},
        {"animseq/weapons/r97/fire.rseq", "aseq", "RSEQ", "v7.1", "v7.1", true, 0, 64},
        {"animseq/weapons/r97/reload.rseq", "aseq", "RSEQ", "v7.1", "v7.1", true, 0, 180},
        {"animseq/weapons/r97/draw.rseq", "aseq", "RSEQ", "v7.1", "v7.1", true, 0, 52},
        {"shaderset/r97_fx.msw", "shds", "Shader set", "v11", "v11", true, 0, 96}};
    std::error_code ec;
    for (auto &f : files)
    {
        const auto p = assets / path_utf8(f.path);
        if (!f.rgb && fs::exists(p, ec))
            continue;
        if (f.rgb)
            pk_test_dds(p, 512, 512, f.rgb);
        else
        {
            fs::create_directories(p.parent_path(), ec);
            std::ofstream(p, std::ios::binary) << std::string(size_t(f.kb) * 1024, '\0');
        }
    }
    for (const char *extra : {"texture/models/weapons/r97/r97_emissive.dds", "animseq/weapons/r97/inspect.rseq"})
    {
        const auto p = assets / path_utf8(extra);
        if (!fs::exists(p, ec))
        {
            fs::create_directories(p.parent_path(), ec);
            std::ofstream(p, std::ios::binary) << "x";
        }
    }
    state.SetObject();
    auto &a = state.GetAllocator();
    auto str = [&](const std::string &s) {
        return Value(s.c_str(), a);
    };
    state.AddMember("manifestPath", "r97_custom.json", a);
    state.AddMember("name", "r97_custom", a);
    state.AddMember("version", 8, a);
    state.AddMember("assetsDir", str(path_text(assets, false)), a);
    state.AddMember("outputDir", str(path_text(dir / "paks", false)), a);
    state.AddMember("keepDevOnly", true, a);
    state.AddMember("streamFileMandatory", "paks/Win64/r97_custom.starpak", a);
    state.AddMember("streamFileOptional", "paks/Win64/r97_custom.opt.starpak", a);
    state.AddMember("repackageExe", "", a);
    state.AddMember("extra", Value(kObjectType), a);
    state.AddMember("messages", Value(kArrayType), a);
    state.AddMember("errors", Value(kArrayType), a);
    Value entries(kArrayType);
    if (variant != 2)
        for (auto &f : files)
        {
            Value e(kObjectType);
            std::string lp = f.path;
            if (std::strcmp(f.type, "mdl_") && std::strcmp(f.type, "arig") && std::strcmp(f.type, "aseq"))
                lp = lp.substr(0, lp.find_last_of('.')) + ".rpak";
            e.AddMember("source", str(path_text(assets / path_utf8(f.path), false)), a);
            e.AddMember("_type", Value(f.type, a), a);
            e.AddMember("_path", str(lp), a);
            Value fields(kObjectType);
            if (!std::strcmp(f.type, "arig"))
            {
                Value seq(kArrayType);
                for (const char *s : {"animseq/weapons/r97/fire.rseq", "animseq/weapons/r97/reload.rseq",
                                      "animseq/weapons/r97/draw.rseq"})
                    seq.PushBack(Value(s, a), a);
                fields.AddMember("$sequences", seq, a);
            }
            e.AddMember("fields", fields, a);
            Value comp(kArrayType);
            if (!std::strcmp(f.type, "mdl_"))
                for (const char *c : {"w_r97.vg", "w_r97.phy", "w_r97.rson", "material/models/weapons/r97/r97_col"})
                    comp.PushBack(Value(c, a), a);
            if (!std::strcmp(f.type, "txtr"))
                comp.PushBack(Value("material/models/weapons/r97/r97_col", a), a);
            if (!std::strcmp(f.type, "matl"))
                for (const char *c : {"r97_albedo.dds", "r97_normal.dds", "r97_gloss.dds"})
                    comp.PushBack(Value(c, a), a);
            e.AddMember("companions", comp, a);
            Value links(kArrayType);
            const auto link = [&](const char *type, const char *path, const char *linkState) {
                Value l(kObjectType);
                l.AddMember("type", Value(type, a), a);
                l.AddMember("path", Value(path, a), a);
                l.AddMember("state", Value(linkState, a), a);
                l.AddMember("source", "", a);
                links.PushBack(l, a);
            };
            if (!std::strcmp(f.type, "mdl_"))
            {
                link("arig", "animrig/weapons/r97.rrig", "present");
                link("matl", "material/models/weapons/r97/r97_col.rpak", "present");
            }
            if (!std::strcmp(f.type, "matl"))
            {
                for (const char *c : {"albedo", "normal", "gloss", "ao", "cavity", "spec"})
                    link("txtr", ("texture/models/weapons/r97/r97_" + std::string(c) + ".rpak").c_str(), "present");
                link("shds", "shaderset/r97_fx.rpak", "present");
                if (variant == 7)
                {
                    link("txtr", "texture/models/weapons/r97/r97_opacity.rpak", "missing");
                    link("txtr", "0x5A7D3C1190BE24F6", "external");
                }
            }
            e.AddMember("links", links, a);
            e.AddMember("warnings", Value(kArrayType), a);
            Value info(kObjectType);
            info.AddMember("verified", f.verified, a);
            info.AddMember("file_format", Value(f.format, a), a);
            info.AddMember("file_version_label", Value(f.fileVersion, a), a);
            info.AddMember("version_label", Value(f.outVersion, a), a);
            info.AddMember("version_note",
                           Value("Matches the selected RPAK version. RePackage writes it unchanged.", a), a);
            if (!f.verified)
                info.AddMember("error", Value("DDS header flags do not match a supported texture layout.", a), a);
            e.AddMember("inspection", info, a);
            entries.PushBack(e, a);
        }
    state.AddMember("entries", entries, a);
    {
        Document manifest(kObjectType);
        auto &ma = manifest.GetAllocator();
        for (const char *k :
             {"name", "version", "assetsDir", "outputDir", "keepDevOnly", "streamFileMandatory", "streamFileOptional"})
            manifest.AddMember(Value(k, ma), Value(state[k], ma), ma);
        Value list(kArrayType);
        for (auto &e : state["entries"].GetArray())
        {
            Value f(kObjectType);
            f.AddMember("_type", Value(e["_type"], ma), ma);
            f.AddMember("_path", Value(e["_path"], ma), ma);
            for (auto m = e["fields"].MemberBegin(); m != e["fields"].MemberEnd(); ++m)
                f.AddMember(Value(m->name, ma), Value(m->value, ma), ma);
            list.PushBack(f, ma);
        }
        manifest.AddMember("files", list, ma);
        StringBuffer b;
        PrettyWriter<StringBuffer> w(b);
        w.SetIndent(' ', 2);
        manifest.Accept(w);
        state.AddMember(
            "preview",
            Value(variant == 2 ? "Fix the problems in Properties first." : b.GetString(), a), a);
    }
    if (variant == 2)
    {
        state["errors"].PushBack(Value("Add at least one asset", a), a);
        status = "Choose an asset folder, then add assets.";
    }
    else
    {
        state.AddMember(
            "buildLog",
            Value(
                "RePackage 1.4\nLoading build.json\nAdded 13 assets\nWriting r97_custom.rpak\n"
                "Writing r97_custom.starpak\nDone in 4.2 s\n",
                a),
            a);
        state.AddMember("buildExitCode", 0, a);
        status = "Built r97_custom.rpak";
        if (variant == 7)
        {
            /* a source file that went away after it was added */
            state["entries"][1]["source"].SetString("missing/r97_col.json", a);
            Value issue(kObjectType);
            issue.AddMember("row", 1, a);
            issue.AddMember("message", "The file was not found: missing/r97_col.json", a);
            state.AddMember("issues", Value(kArrayType), a);
            state["issues"].PushBack(issue, a);
            state["errors"].PushBack("r97_col.json: The file was not found: missing/r97_col.json", a);
            status.clear();
        }
        if (variant == 8)
        {
            /* what a build leaves behind: its input first, then the packages */
            const auto run = dir / "run", out = dir / "paks";
            fs::create_directories(run, ec);
            fs::create_directories(out, ec);
            write(run / "build.json", get(state, "preview"));
            for (const auto &[name, kb] : {std::pair{"r97_custom.rpak", 1800}, {"r97_custom.starpak", 11400},
                                           {"r97_custom.opt.starpak", 5400}, {"r97_custom.starmap", 4}})
                std::ofstream(out / name, std::ios::binary) << std::string(size_t(kb) * 1024, '\0');
            state.AddMember("buildLogPath", str(path_text(run / "build.log", false)), a);
            state.AddMember("builtRpak", str(path_text(out / "r97_custom.rpak", false)), a);
        }
    }
}
void packing_test_page(int variant, int frame)
{
    auto &u = pk();
    if (frame == 0)
    {
        initialized = true;
        const auto dir = executable().parent_path() / "rut-repackage-fixture";
        app = dir;
        stateFile = dir / "session.json";
        requestFile = dir / "request.json";
        validationState = dir / "validation-state.json";
        validationRequest = dir / "validation-request.json";
        if (variant == 5)
        {
            // Exercise the existing selection and background validation suites in isolation.
            fs::create_directories(dir);
            if (selectionSelfTest())
                throw Error("RePackage selection checks failed");
            pk_test_fixture(0);
            state["entries"].Clear();
            write(dir / "validation-fixture.json", json(state));
            if (validationSelfTest())
                throw Error("RePackage validation checks failed");
        }
        pk_test_fixture(variant);
        clearSelection();
        u.folder = -1;
        u.folderPath.clear();
        u.filter[0] = 0;
        u.view = 0;
        u.jsonMode = 0;
        u.missingOpen = false;
        u.rightTab = variant == 1 ? 1 : 0;
        u.logOpen = false;
        u.buildSeconds = variant == 2 ? -1 : 4.2;
        u.lastBuildPassed = variant != 2;
        u.scanRoot = pk_str(state, "assetsDir");
        ++structRev;
        pk_rebuild();
        pk_scan_start(u.scanRoot, true);
        if (u.scan)
        {
            u.disk = std::move(u.scan->files);
            u.scan.reset();
            pk_missing();
        }
        if (variant == 0 || variant == 4 || variant == 5)
            selectRow(0, false, false);
        if (variant == 4)
            u.view = 1;
        if (variant == 1 || variant == 3)
        {
            u.folderPath = "texture/models/weapons/r97";
            pk_rebuild();
            selectRow(2, false, false);
        }
        u.lastBuildOpen = variant == 8;
        u.lastBuildAt = selected;
        validationDue = -1;
    }
    // Let the asynchronous decoder finish before the final offscreen frame.
    if (frame == 3 || frame == 8)
    {
        const double deadline = seconds() + 3;
        while (pui::thumbnail_stats().queued && seconds() < deadline)
            Sleep(5);
    }
    if (variant == 1 && frame >= 11)
    {
        pui::set_os_drag_active(true);
        pui::set_os_drag_count(3);
    }
    static double total = 0, worst = 0;
    const auto begin = std::chrono::steady_clock::now();
    ImGui::PushFont(nullptr, pk_font_size());
    form(root());
    ImGui::PopFont();
    validationDue = -1;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
    if (frame == 0)
    {
        total = worst = 0;
    }
    else if (frame >= 4)
    {
        total += ms;
        worst = std::max(worst, ms);
    }
    if (frame == 11)
        std::fprintf(stderr, "repackage page variant %d: %.3f ms average, %.3f ms worst (frames 4 to 11)\n", variant,
                     total / 8, worst);
}
int captureVariant = -1;
// The UI kit page exercises the native empty state without loading capture fixtures.
const bool packingTestPageRegistered =
    (pui::register_test_page("repackage",
                             [](int variant, int frame) {
                                 /* 0 start page, 1 case, 2 problems, 3 last build */
                                 if (variant > 0)
                                 {
                                     packing_test_page(variant + 5, frame);
                                     return;
                                 }
                                 if (frame == 0)
                                 {
                                     state.SetObject();
                                     state.AddMember("entries", Value(kArrayType), state.GetAllocator());
                                     ++structRev;
                                 }
                                 form(root());
                             }),
     true);
}
void packing_tool_layout(State &)
{
    static int frame = 0;
    if (PackingOriginal::captureVariant >= 0)
        PackingOriginal::packing_test_page(PackingOriginal::captureVariant, frame++);
    else
        PackingOriginal::draw_embedded(root());
}
