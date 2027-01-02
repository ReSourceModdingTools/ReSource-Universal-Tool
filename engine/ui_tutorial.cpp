// Interactive module tutorials. Contract: foundation/ui_tutorial.hpp and research/tutorials/API.md.
// Rules kept here: nothing runs, draws, allocates or reads a file while no tutorial is live (g_live is false and
// frame() is 2 compares); the settings file is touched only on a module switch (one stat) and on a state change.
#include "foundation/ui_tutorial.hpp"
#include "foundation/map_parallel.hpp"
#include "engine/ui_kit.hpp"
#include "foundation/background.hpp"
#include "engine/ui_command_palette.hpp"
#include "foundation/universal.hpp"
#include "foundation/runtime_settings.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef GetObject // rapidjson has a member of this name
#include <imgui.h>
#include <imgui_internal.h>
#include "rapidjson/document.h"
#include "rapidjson/prettywriter.h"
#include "rapidjson/stringbuffer.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace rsr::universal_internal
{
std::filesystem::path root(); // universal.cpp: RUT root (exe folder parent)
}

namespace rsr::ui::tutorial
{
bool g_live = false;
const Observer *g_observer = nullptr;

namespace blur
{
bool draw(ImDrawList *list, const ImGuiViewport *viewport, const ImRect *pieces, int count, ImU32 tint);
void release();
} // namespace blur

// ====================================================================================================== content data
enum class Op : std::uint8_t
{
    Press,
    Context,
    Type,
    SetBool,
    SetInt,
    SetFloat,
    Request,
    Wait,
    WaitState
};
struct Line
{
    Op op{};
    const char *id = nullptr;
    const char *text = nullptr;
    float number = 0;
    int integer = 0;
};
enum class Advance : std::uint8_t
{
    Next,
    Click,
    Edit,
    State
};
struct Ask
{
    const char *id;
    const char *argument; // request argument, or the plain text of a need
};
struct StepData
{
    const char *title = "";
    const char *body = "";
    const char *target = nullptr;
    std::vector<const char *> focus;
    const char *action = nullptr;
    const char *missing = nullptr;
    const char *path = nullptr;
    const char *module = nullptr;
    bool sharp = false, demo = false;
    Advance advance = Advance::Next;
    const char *advanceId = nullptr;
    std::vector<Ask> needs;
    std::vector<Ask> opens;
    std::vector<Line> script;
};
struct TutorialData
{
    const char *id = "";        // lesson: the state id it teaches
    const char *moduleKey = ""; // lesson: empty
    const char *title = "";
    const char *summary = "";
    Builder build = nullptr;
    bool built = false, lesson = false;
    int order = 0; // registration order
    std::string_view file; // source file name
    mutable int listed = -2; // module whose lists show it, found on first use
    std::deque<StepData> steps;
    std::vector<const char *> examples;
    const char *unsaved = nullptr;
};

Step &Step::target(const char *id)
{
    d_->target = id;
    return *this;
}
Step &Step::focus(const char *id)
{
    d_->focus.push_back(id);
    return *this;
}
Step &Step::action(const char *text)
{
    d_->action = text;
    return *this;
}
Step &Step::missing(const char *text)
{
    d_->missing = text;
    return *this;
}
Step &Step::path(const char *example)
{
    d_->path = example;
    return *this;
}
Step &Step::module(const char *key)
{
    d_->module = key;
    return *this;
}
Step &Step::sharp()
{
    d_->sharp = true;
    return *this;
}
Step &Step::on_click(const char *id)
{
    d_->advance = Advance::Click;
    d_->advanceId = id;
    return *this;
}
Step &Step::on_edit(const char *id)
{
    d_->advance = Advance::Edit;
    d_->advanceId = id;
    return *this;
}
Step &Step::on_state(const char *id)
{
    d_->advance = Advance::State;
    d_->advanceId = id;
    return *this;
}
Step &Step::need(const char *state, const char *text)
{
    d_->needs.push_back({state, text});
    return *this;
}
Step &Step::open(const char *request, const char *argument)
{
    d_->opens.push_back({request, argument ? argument : ""});
    return *this;
}
Step &Step::press(const char *control)
{
    d_->script.push_back({Op::Press, control});
    return *this;
}
Step &Step::context(const char *control)
{
    d_->script.push_back({Op::Context, control});
    return *this;
}
Step &Step::type(const char *text_id, const char *text)
{
    d_->script.push_back({Op::Type, text_id, text ? text : ""});
    return *this;
}
Step &Step::set_bool(const char *id, bool value)
{
    d_->script.push_back({Op::SetBool, id, nullptr, 0.f, value ? 1 : 0});
    return *this;
}
Step &Step::set_int(const char *id, int value)
{
    d_->script.push_back({Op::SetInt, id, nullptr, 0.f, value});
    return *this;
}
Step &Step::set_float(const char *id, float value)
{
    d_->script.push_back({Op::SetFloat, id, nullptr, value, 0});
    return *this;
}
Step &Step::request(const char *request, const char *argument)
{
    d_->script.push_back({Op::Request, request, argument ? argument : ""});
    return *this;
}
Step &Step::wait(float seconds)
{
    d_->script.push_back({Op::Wait, nullptr, nullptr, seconds, 0});
    return *this;
}
Step &Step::wait_state(const char *state)
{
    d_->script.push_back({Op::WaitState, state});
    return *this;
}
Step &Step::demo()
{
    d_->demo = true;
    return *this;
}
Step Tutorial::step(const char *title, const char *body)
{
    auto &s = d_->steps.emplace_back();
    s.title = title ? title : "";
    s.body = body ? body : "";
    return Step(&s);
}
Tutorial &Tutorial::examples(const char *folder)
{
    d_->examples.push_back(folder);
    return *this;
}
Tutorial &Tutorial::unsaved(const char *state)
{
    d_->unsaved = state;
    return *this;
}

namespace
{
namespace fs = std::filesystem;

struct Decl
{
    const char *id;
    IdKind kind;
    bool family;
};
std::vector<Decl> &decls()
{
    static std::vector<Decl> v;
    return v;
}
std::deque<TutorialData> &tutorials()
{
    static std::deque<TutorialData> v;
    return v;
}
std::deque<TutorialData> &lessons()
{
    static std::deque<TutorialData> v;
    return v;
}
struct ExampleDecl
{
    const char *relative;
    ExampleMaker make;
};
std::vector<ExampleDecl> &example_decls()
{
    static std::vector<ExampleDecl> v;
    return v;
}
} // namespace

namespace detail
{
int declare(const char *id, IdKind kind, bool family) noexcept
{
    try
    {
        decls().push_back({id, kind, family});
    }
    catch (...)
    {
    }
    return 0;
}
int register_tutorial(const char *id, const char *module_key, const char *title, const char *summary, Builder build,
                      const char *file) noexcept
{
    try
    {
        auto &t = tutorials().emplace_back();
        t.id = id;
        t.moduleKey = module_key;
        t.title = title;
        t.summary = summary;
        t.build = build;
        t.order = int(tutorials().size());
        // File name without folders: the order between 2 files of one module must not depend on the link order.
        std::string_view name = file ? file : "";
        if (const auto slash = name.find_last_of("/\\"); slash != std::string_view::npos)
            name.remove_prefix(slash + 1);
        t.file = name;
    }
    catch (...)
    {
    }
    return 0;
}
int register_lesson(const char *state, const char *title, Builder build) noexcept
{
    try
    {
        auto &t = lessons().emplace_back();
        t.id = state;
        t.title = title;
        t.build = build;
        t.lesson = true;
    }
    catch (...)
    {
    }
    return 0;
}
int register_example(const char *relative, ExampleMaker make) noexcept
{
    try
    {
        example_decls().push_back({relative, make});
    }
    catch (...)
    {
    }
    return 0;
}
} // namespace detail

namespace
{
void ensure_built(TutorialData &t)
{
    if (t.built)
        return;
    t.built = true;
    Tutorial handle(&t);
    if (t.build)
        t.build(handle);
}

int module_of_key(const char *key)
{
    if (!key || !*key)
        return -1;
    for (int i = 0; i <= ui::kModuleCount; ++i)
    {
        const char *k = rsr::universal_module_key(i);
        if (k && !std::strcmp(k, key))
            return i;
    }
    return -1;
}
bool valid_module(int module)
{
    return module == ui::kModuleCount ||
           (module >= 0 && module < ui::kModuleCount && ui::module_listed(ui::Module(module)));
}
const char *module_name(int module)
{
    if (module == ui::kModuleCount)
        return "Home";
    return module >= 0 && module < ui::kModuleCount ? ui::module_info(ui::Module(module)).name : "";
}
/* Module whose lists show a tutorial: its own, or for a module without a ribbon entry (Converter is a RePort
   lane) the listed module the shell shows its page in. -1 when the key is unknown. */
int listed_module(const TutorialData &t)
{
    if (t.listed == -2)
        t.listed = rsr::universal_module_host(module_of_key(t.moduleKey));
    return t.listed;
}
/* True while this module's page is the one on screen in this process. */
bool module_showing(int module)
{
    return module >= 0 && rsr::universal_module_showing(module);
}
ImU32 module_tint(int module)
{
    return module >= 0 && module < ui::kModuleCount ? ui::module_color(ui::Module(module)) : ui::tok().accent;
}

/* Tutorials in the order they are offered: Home first, then the module table order; inside a module by source file
   name, then by position in that file (registration order inside 1 file is its top to bottom order). */
const std::vector<TutorialData *> &ordered()
{
    static std::vector<TutorialData *> v;
    static std::size_t count = 0;
    if (count != tutorials().size())
    {
        count = tutorials().size();
        v.clear();
        for (auto &t : tutorials())
            v.push_back(&t);
        std::stable_sort(v.begin(), v.end(), [](const TutorialData *a, const TutorialData *b) {
            int ma = listed_module(*a), mb = listed_module(*b);
            ma = ma == ui::kModuleCount ? -1 : ma;
            mb = mb == ui::kModuleCount ? -1 : mb;
            return ma != mb ? ma < mb : a->file != b->file ? a->file < b->file : a->order < b->order;
        });
    }
    return v;
}
TutorialData *find_tutorial(std::string_view id)
{
    for (auto &t : tutorials())
        if (id == t.id)
            return &t;
    return nullptr;
}
TutorialData *find_lesson(const char *state)
{
    if (state)
        for (auto &t : lessons())
            if (!std::strcmp(t.id, state))
                return &t;
    return nullptr;
}

// ====================================================================================================== saved state
struct Progress
{
    int step = 0;
    bool done = false;
};
struct Store
{
    bool loaded = false;
    bool enabled = true;
    std::vector<std::string> seen; // module keys that were offered a tutorial (or saw the earlier cards)
    std::map<std::string, Progress> progress;
    std::string pending; // tutorial handed to another process: "id@step"
    fs::file_time_type stamp{};
    int capture = -1; // -1 unknown, 0 normal, 1 capture run without tutorials, 2 capture run showing one
};
Store &store()
{
    static Store s;
    return s;
}
fs::path settings_file()
{
    return rsr::workspace_root() / "universal-settings.json";
}
int capture_mode()
{
    auto &s = store();
    if (s.capture < 0)
        s.capture = !rsr::env_setting_w(L"RSR_GUI_CAPTURE_PATH", nullptr, 0)          ? 0
                    : rsr::env_setting_w(L"RSR_GUI_CAPTURE_TUTORIAL", nullptr, 0) ? 2
                                                                                     : 1;
    return s.capture;
}
bool read_document(rapidjson::Document &d)
{
    std::ifstream f(settings_file(), std::ios::binary);
    if (!f)
        return false;
    const std::string text{std::istreambuf_iterator<char>(f), {}};
    d.Parse(text.c_str());
    return !d.HasParseError() && d.IsObject();
}
void take(const rapidjson::Document &d)
{
    auto &s = store();
    s.enabled = true;
    s.seen.clear();
    s.progress.clear();
    s.pending.clear();
    if (!d.IsObject() || !d.HasMember("tutorials") || !d["tutorials"].IsObject())
        return;
    const auto &t = d["tutorials"];
    if (t.HasMember("enabled") && t["enabled"].IsBool())
        s.enabled = t["enabled"].GetBool();
    if (t.HasMember("seen") && t["seen"].IsArray())
        for (const auto &v : t["seen"].GetArray())
            if (v.IsString())
                s.seen.emplace_back(v.GetString(), v.GetStringLength());
    if (t.HasMember("pending") && t["pending"].IsString())
        s.pending.assign(t["pending"].GetString(), t["pending"].GetStringLength());
    if (t.HasMember("progress") && t["progress"].IsObject())
        for (const auto &m : t["progress"].GetObject())
            if (m.value.IsObject())
            {
                Progress p;
                if (m.value.HasMember("step") && m.value["step"].IsInt())
                    p.step = std::max(0, m.value["step"].GetInt());
                if (m.value.HasMember("done") && m.value["done"].IsBool())
                    p.done = m.value["done"].GetBool();
                s.progress[std::string(m.name.GetString(), m.name.GetStringLength())] = p;
            }
}
const char *const kStampFact = "tutorial settings";
fs::file_time_type file_stamp()
{
    std::error_code ec;
    const auto stamp = fs::last_write_time(settings_file(), ec);
    return ec ? fs::file_time_type{} : stamp;
}
/* Reads the file again only when it changed since the last read (another process or a settings save). */
void refresh()
{
    auto &s = store();
    const auto stamp = background::fact(kStampFact, fs::file_time_type{}, file_stamp);
    if (s.loaded && stamp == s.stamp)
        return;
    s.loaded = true;
    s.stamp = stamp;
    rapidjson::Document d;
    if (read_document(d))
        take(d);
}
/* Applies one change to the file's current "tutorials" entry (merge, not overwrite), keeps every other key and
   adopts the merged result. A capture run never writes. */
template <typename Change> void mutate(Change change)
{
    auto &s = store();
    std::scoped_lock lock(rsr::user_settings_mutex);
    rapidjson::Document d;
    if (!read_document(d))
        d.SetObject();
    take(d);
    s.loaded = true;
    change(s);
    if (capture_mode())
        return;
    auto &a = d.GetAllocator();
    rapidjson::Value t(rapidjson::kObjectType), seen(rapidjson::kArrayType), progress(rapidjson::kObjectType);
    t.AddMember("enabled", s.enabled, a);
    for (const auto &k : s.seen)
        seen.PushBack(rapidjson::Value(k.c_str(), rapidjson::SizeType(k.size()), a), a);
    t.AddMember("seen", seen, a);
    for (const auto &[id, p] : s.progress)
    {
        rapidjson::Value entry(rapidjson::kObjectType);
        entry.AddMember("step", p.step, a);
        entry.AddMember("done", p.done, a);
        progress.AddMember(rapidjson::Value(id.c_str(), rapidjson::SizeType(id.size()), a), entry, a);
    }
    t.AddMember("progress", progress, a);
    if (!s.pending.empty())
        t.AddMember("pending", rapidjson::Value(s.pending.c_str(), rapidjson::SizeType(s.pending.size()), a), a);
    d.RemoveMember("tutorials");
    d.AddMember("tutorials", t, a);
    rapidjson::StringBuffer b;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> w(b);
    d.Accept(w);
    const auto path = settings_file(), temp = fs::path(path).concat(L".tutorial-tmp");
    {
        std::ofstream f(temp, std::ios::binary | std::ios::trunc);
        if (!f.write(b.GetString(), std::streamsize(b.GetSize())))
        {
            ui::notify(ui::NotifyKind::Err, "Tutorial progress not saved", "The settings file could not be written.");
            return;
        }
    }
    if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        std::error_code ec;
        fs::remove(temp, ec);
        ui::notify(ui::NotifyKind::Err, "Tutorial progress not saved", "The settings file could not be replaced.");
        return;
    }
    s.stamp = file_stamp();
    background::set(kStampFact, s.stamp);
}
bool seen(int module)
{
    const char *key = rsr::universal_module_key(module);
    const auto &s = store();
    return key && std::find(s.seen.begin(), s.seen.end(), key) != s.seen.end();
}
Progress progress_of(const TutorialData &t)
{
    const auto &p = store().progress;
    const auto it = p.find(t.id);
    return it == p.end() ? Progress{} : it->second;
}

// ====================================================================================================== example workspace
fs::path &workspace_override()
{
    static fs::path p;
    return p;
}
bool simple_folder(const char *folder)
{
    if (!folder || !*folder)
        return false;
    for (const char *c = folder; *c; ++c)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '-'))
            return false;
    return true;
}
/* Wipes and rebuilds one workspace folder: shipped sources, then every maker under it, in registration order. */
void rebuild_folder(const char *folder, std::string &errors)
{
    if (!simple_folder(folder))
    {
        errors += std::string("Example folder name is not valid: ") + (folder ? folder : "") + "\n";
        return;
    }
    const fs::path base = workspace(), destination = base / folder;
    std::error_code ec;
    fs::create_directories(base, ec);
    {
        const fs::path note = base / "README.txt";
        if (!fs::exists(note, ec))
        {
            std::ofstream f(note, std::ios::binary | std::ios::trunc);
            f << "Example files for RUT tutorials, made by RUT itself.\r\n"
                 "Tutorials rebuild these folders when they start, so do not keep your own files here.\r\n";
        }
    }
    fs::remove_all(destination, ec);
    ec.clear();
    fs::create_directories(destination, ec);
    if (ec)
    {
        errors += "The example folder could not be created: " + destination.string() + "\n";
        return;
    }
    const fs::path shipped = rsr::universal_internal::root() / "app/tutorials/examples" / folder;
    if (fs::is_directory(shipped, ec))
    {
        fs::copy(shipped, destination, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        if (ec)
            errors += "Example sources could not be copied from " + shipped.string() + "\n";
    }
    const std::string prefix = std::string(folder) + "/";
    for (const auto &e : example_decls())
    {
        if (std::strncmp(e.relative, prefix.c_str(), prefix.size()) != 0 || !e.make)
            continue;
        const fs::path out = base / fs::path(e.relative);
        fs::create_directories(out.parent_path(), ec);
        std::string reason;
        bool ok = false;
        try
        {
            ok = e.make(out, reason);
        }
        catch (const std::exception &x)
        {
            reason = x.what();
        }
        catch (...)
        {
            reason = "unexpected error";
        }
        if (!ok)
            errors += std::string(e.relative) + ": " + (reason.empty() ? "could not be made" : reason) + "\n";
    }
}

struct Prep
{
    rsr::map::Worker thread;
    std::atomic<bool> running{false}, finished{false};
    std::mutex mutex;
    std::string errors; // guarded by mutex until finished
    ~Prep()
    {
        if (thread.joinable())
            thread.join();
    }
};
Prep &prep()
{
    static Prep p;
    return p;
}

// ====================================================================================================== run state
struct Mark
{
    std::string id;
    int frame = -1000; // last frame it was declared on screen
    ImRect rect;
    ImGuiID item = 0, window = 0;
    ImGuiViewport *viewport = nullptr;
    ImRect popup; // root popup window rectangle when the item lives in a popup
    bool inPopup = false;
    bool visible = false, disabled = false;
    bool clicked = false, edited = false, editing = false;
    double editAt = 0;   // last frame time the widget reported an edit
    bool scroll = false; // bring into view while the step is new
};
struct Seq
{
    TutorialData *t = nullptr;
    int step = 0;
    std::vector<std::string> tried; // lessons already run for the current step
};
struct Pending
{
    std::string id, argument;
    double since = 0;
};
struct StateValue
{
    bool value = false;
    int frame = -1000;
    bool fired = false; // event seen during the current step
};
struct Saved
{
    std::string id;
    IdKind kind{};
    bool b = false;
    int i = 0;
    float f = 0;
    std::string s;
    bool pending = false; // write back the next time the control draws
};
struct ExitFn
{
    std::string key;
    std::function<void()> restore;
};
struct Run
{
    bool active = false;
    std::vector<Seq> stack; // [0] the tutorial, above it lessons for unmet prerequisites
    int module = -1;        // module shown this frame
    double stepStart = 0;
    int stepFrame = 0;
    std::vector<Mark> marks;
    std::map<std::string, StateValue, std::less<>> states;
    std::vector<Pending> requests;
    std::string lastRequest;
    int lastRequestFrame = -1000;
    // progress of the current step
    bool satisfied = false, already = false;
    double satisfiedAt = 0;
    int judged = 0; // frames the advance condition has been looked at
    bool moduleAsked = false, needChecked = false, needUnmet = false;
    const char *needText = nullptr;
    int openIndex = 0;
    bool openPending = false;
    double openSince = 0;
    bool targetWasOn = false;
    double targetLostAt = 0;
    bool handedOver = false;
    // script
    bool scripting = false, demoStarted = false;
    int line = 0, phase = 0; // phase 0 waiting for the control, 1 acting, 2 done
    double lineStart = 0, phaseStart = 0;
    float floatFrom = 0;
    std::string scriptError;
    // preparation of example files
    bool preparing = false, prepMine = false;
    std::string prepErrors;
    // end card
    bool finished = false;
    // pane
    ImVec2 panePos{}, paneSize{};
    bool paneHas = false;
    int paneSide = -1;
    float dim = 0;
    ImGuiID focusBefore = 0;
};
Run &run()
{
    static Run r;
    return r;
}
std::vector<Saved> &saved()
{
    static std::vector<Saved> v;
    return v;
}
std::vector<ExitFn> &exits()
{
    static std::vector<ExitFn> v;
    return v;
}
/* Offer card of the first visit: module it is shown for, -1 when none. */
int &offer()
{
    static int module = -1;
    return module;
}
int &last_module()
{
    static int module = -2;
    return module;
}

void update_live()
{
    bool restores = false;
    for (const auto &s : saved())
        restores |= s.pending;
    g_live = run().active || restores;
    if (!g_live)
    {
        saved().clear();
        blur::release();
    }
}

StepData *current_step()
{
    auto &r = run();
    if (!r.active || r.stack.empty())
        return nullptr;
    auto &q = r.stack.back();
    if (q.step < 0 || q.step >= int(q.t->steps.size()))
        return nullptr;
    return &q.t->steps[std::size_t(q.step)];
}
TutorialData *current_tutorial()
{
    auto &r = run();
    return r.active && !r.stack.empty() ? r.stack.front().t : nullptr;
}
int step_module(const StepData &step)
{
    const auto *t = current_tutorial();
    return module_of_key(step.module ? step.module : (t ? t->moduleKey : nullptr));
}

Mark *interest(const char *id)
{
    if (id)
        for (auto &m : run().marks)
            if (m.id == id)
                return &m;
    return nullptr;
}
void want_mark(const char *id, bool scroll = false)
{
    if (!id || !*id)
        return;
    auto &r = run();
    for (auto &m : r.marks)
        if (m.id == id)
        {
            m.scroll |= scroll;
            return;
        }
    auto &m = r.marks.emplace_back();
    m.id = id;
    m.scroll = scroll;
}
bool on_screen(const Mark *m)
{
    return m && m->frame >= ImGui::GetFrameCount() - 1 && m->visible;
}
bool state_true(const char *id)
{
    if (!id)
        return false;
    constexpr std::string_view builtin = "shell.module.";
    if (std::string_view(id).substr(0, builtin.size()) == builtin)
        return module_showing(module_of_key(id + builtin.size()));
    const auto &states = run().states;
    const auto it = states.find(std::string_view(id));
    if (it == states.end())
        return false;
    return it->second.fired || (it->second.value && it->second.frame >= ImGui::GetFrameCount() - 2);
}
const Line *script_line()
{
    auto &r = run();
    const auto *step = current_step();
    if (!r.scripting || !step || r.line < 0 || r.line >= int(step->script.size()))
        return nullptr;
    return &step->script[std::size_t(r.line)];
}
bool blocked_by_unsaved()
{
    const auto *t = current_tutorial();
    return t && t->unsaved && state_true(t->unsaved);
}
void finish_line()
{
    auto &r = run();
    r.phase = 2;
    r.phaseStart = ImGui::GetTime();
}

/* Records one drawn widget or region for the ids the current step cares about. clip is what limits its visibility. */
void touch(Mark &m, const ImRect &rect, ImGuiID item, bool isItem, const ImRect &clip)
{
    ImGuiContext &g = *GImGui;
    ImGuiWindow *window = g.CurrentWindow;
    auto &r = run();
    if (m.frame == g.FrameCount && m.visible)
        return; // the first visible one of a frame is the one a step means
    m.frame = g.FrameCount;
    m.rect = rect;
    m.item = item;
    m.window = window->ID;
    m.viewport = window->Viewport;
    m.visible = clip.Overlaps(rect) && !window->Hidden;
    m.disabled = isItem && (g.LastItemData.ItemFlags & ImGuiItemFlags_Disabled) != 0;
    m.inPopup = false;
    for (ImGuiWindow *w = window; w; w = w->ParentWindow)
        if (w->Flags & ImGuiWindowFlags_Popup)
        {
            m.inPopup = true;
            m.popup = w->Rect();
        }
    const bool pressedHere = ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
                             rect.Contains(g.IO.MouseClickedPos[0]) && rect.Contains(g.IO.MousePos);
    if (isItem)
    {
        if (pressedHere && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))
            m.clicked = true;
        if (item && g.NavActivateId == item)
            m.clicked = true; // keyboard activation, and a press made by the tutorial
        if (g.LastItemData.StatusFlags & ImGuiItemStatusFlags_ToggledOpen)
            m.clicked = true;
        if (g.LastItemData.StatusFlags & ImGuiItemStatusFlags_Edited)
        {
            m.editing = true;
            m.editAt = g.Time;
        }
        // An edit counts once the control is let go, or the typing has paused (a search field stays active).
        if (m.editing && (!item || g.ActiveId != item || g.Time - m.editAt > 1.2))
        {
            m.edited = true;
            m.editing = false;
        }
    }
    else if (pressedHere && g.HoveredWindow && g.HoveredWindow->RootWindow == window->RootWindow)
        m.clicked = true;

    const bool fits = rect.GetHeight() < window->InnerClipRect.GetHeight() &&
                      rect.GetWidth() < window->InnerClipRect.GetWidth();
    // A new step brings its target into view inside a scrolling panel.
    if (m.scroll && g.FrameCount - r.stepFrame < 20 && fits && !window->InnerClipRect.Contains(rect) && !m.inPopup)
        ImGui::ScrollToRectEx(window, rect, ImGuiScrollFlags_None);

    // Script lines that operate the widget itself.
    const Line *line = script_line();
    if (!line || !isItem || !item || r.phase != 0 || !line->id || m.id != line->id)
        return;
    if (line->op != Op::Press && line->op != Op::Context)
        return;
    if (m.disabled || ImGui::GetTime() - r.lineStart < 0.45)
        return;
    if (fits && !window->InnerClipRect.Contains(rect) && !m.inPopup)
        ImGui::ScrollToRectEx(window, rect, ImGuiScrollFlags_None);
    if (line->op == Op::Press)
        ImGui::ActivateItemByID(item);
    else
        ImGui::OpenPopupEx(item, ImGuiPopupFlags_None);
    m.clicked = true;
    r.phase = 1;
    r.phaseStart = ImGui::GetTime();
}
void touch_item(Mark &m)
{
    const ImGuiContext &g = *GImGui;
    touch(m, g.LastItemData.Rect, g.LastItemData.ID, true, g.CurrentWindow->ClipRect);
}

Saved *saved_entry(const char *id)
{
    for (auto &s : saved())
        if (s.id == id)
            return &s;
    return nullptr;
}
/* Shared by the value macros: the write-back after a tutorial, or the write of the current script line.
   remember(saved) stores the value from before the first write, write_back(saved) returns it, drive(line, first)
   performs the line and says whether the variable changed. */
template <typename Remember, typename WriteBack, typename Drive>
bool bound(const char *id, IdKind kind, Remember remember, WriteBack write_back, Drive drive)
{
    auto &r = run();
    if (!r.active || r.finished)
    {
        if (auto *s = saved_entry(id); s && s->pending && s->kind == kind)
        {
            write_back(*s);
            saved().erase(saved().begin() + (s - saved().data()));
            update_live();
            return true;
        }
        return false;
    }
    ImGuiContext &g = *GImGui;
    if (auto *m = interest(id))
        touch_item(*m);
    const Line *line = script_line();
    if (!line || !line->id || std::strcmp(line->id, id) != 0 || r.phase == 2)
        return false;
    if (ImGui::GetTime() - r.lineStart < 0.45)
        return false;
    if (g.LastItemData.ItemFlags & ImGuiItemFlags_Disabled)
        return false;
    if (auto *s = saved_entry(id))
        s->pending = false; // still holds the value from before the first tutorial that wrote it
    else
    {
        auto &entry = saved().emplace_back();
        entry.id = id;
        entry.kind = kind;
        remember(entry);
    }
    if (g.LastItemData.ID && g.ActiveId == g.LastItemData.ID)
        ImGui::ClearActiveID(); // the field must show what is written into its variable
    const bool first = r.phase == 0;
    if (first)
    {
        r.phase = 1;
        r.phaseStart = ImGui::GetTime();
    }
    const bool changed = drive(*line, first);
    if (changed)
        if (auto *m = interest(id))
            m->edited = true;
    return changed;
}

/* Number of bytes of text shown after `seconds` of typing, cut at a UTF-8 character boundary. */
std::size_t typed_bytes(const char *text, double seconds)
{
    const std::size_t length = std::strlen(text);
    std::size_t characters = std::size_t(std::max(0.0, seconds) * 24.0) + 1, bytes = 0;
    while (bytes < length && characters)
    {
        ++bytes;
        while (bytes < length && (static_cast<unsigned char>(text[bytes]) & 0xC0) == 0x80)
            ++bytes;
        --characters;
    }
    return bytes;
}
bool joined_id(char (&id)[320], const char *prefix, const char *suffix)
{
    const int n = std::snprintf(id, sizeof id, "%s%s", prefix, suffix ? suffix : "");
    return n > 0 && n < int(sizeof id);
}
} // namespace

// ====================================================================================================== macro back ends
namespace detail
{
const char *joined(const char *prefix, const char *suffix) noexcept
{
    static char id[320];
    if (!joined_id(id, prefix, suffix))
        id[0] = 0;
    return id;
}
void mark_item(const char *id, IdKind) noexcept
{
    if (g_observer)
        g_observer->item(id);
    if (!run().active)
        return;
    if (auto *m = interest(id))
        touch_item(*m);
}
void mark_item_n(const char *prefix, const char *suffix, IdKind kind) noexcept
{
    auto &r = run();
    if (!g_observer && (!r.active || r.marks.empty()))
        return;
    char id[320];
    if (joined_id(id, prefix, suffix))
        mark_item(id, kind);
}
void mark_rect(const char *id, const ImVec2 &min, const ImVec2 &max) noexcept
{
    if (g_observer)
        g_observer->rect(id, min, max);
    if (!run().active)
        return;
    if (auto *m = interest(id))
        touch(*m, ImRect(min, max), 0, false, GImGui->CurrentWindow->ClipRect);
}
void mark_rect_n(const char *prefix, const char *suffix, const ImVec2 &min, const ImVec2 &max) noexcept
{
    auto &r = run();
    if (!g_observer && (!r.active || r.marks.empty()))
        return;
    char id[320];
    if (joined_id(id, prefix, suffix))
        mark_rect(id, min, max);
}
void mark_group(const char *prefix, const char *suffix, const ImVec2 &min, const ImVec2 &max, bool edited) noexcept
{
    auto &r = run();
    if (!g_observer && (!r.active || r.marks.empty()))
        return;
    char id[320];
    if (!joined_id(id, prefix, suffix))
        return;
    if (g_observer)
        g_observer->rect(id, min, max);
    if (!r.active)
        return;
    if (auto *m = interest(id))
    {
        touch(*m, ImRect(min, max), 0, false, GImGui->CurrentWindow->ClipRect);
        if (edited)
            m->edited = m->clicked = true;
    }
}
void mark_window(const char *id) noexcept
{
    if (g_observer)
        g_observer->rect(id, GImGui->CurrentWindow->Rect().Min, GImGui->CurrentWindow->Rect().Max);
    if (!run().active)
        return;
    if (auto *m = interest(id))
    {
        const ImGuiWindow *w = GImGui->CurrentWindow;
        touch(*m, w->Rect(), 0, false, w->Viewport->GetMainRect());
    }
}
bool bind_bool(const char *id, bool *value) noexcept
{
    if (!value)
        return false;
    if (g_observer)
        g_observer->value(id, IdKind::Bool, value);
    return bound(
        id, IdKind::Bool, [&](Saved &s) { s.b = *value; }, [&](const Saved &s) { *value = s.b; },
        [&](const Line &line, bool) {
            if (line.op != Op::SetBool)
                return false;
            const bool want = line.integer != 0, changed = *value != want;
            *value = want;
            finish_line();
            return changed;
        });
}
bool bind_int(const char *id, int *value) noexcept
{
    if (!value)
        return false;
    if (g_observer)
        g_observer->value(id, IdKind::Int, value);
    return bound(
        id, IdKind::Int, [&](Saved &s) { s.i = *value; }, [&](const Saved &s) { *value = s.i; },
        [&](const Line &line, bool) {
            if (line.op != Op::SetInt)
                return false;
            const bool changed = *value != line.integer;
            *value = line.integer;
            finish_line();
            return changed;
        });
}
bool bind_float(const char *id, float *value) noexcept
{
    if (!value)
        return false;
    if (g_observer)
        g_observer->value(id, IdKind::Float, value);
    return bound(
        id, IdKind::Float, [&](Saved &s) { s.f = *value; }, [&](const Saved &s) { *value = s.f; },
        [&](const Line &line, bool first) {
            if (line.op != Op::SetFloat)
                return false;
            auto &r = run();
            if (first)
                r.floatFrom = *value;
            const float t = std::clamp(float((ImGui::GetTime() - r.phaseStart) / 0.55), 0.f, 1.f);
            const float eased = t * t * (3 - 2 * t);
            const float next = t >= 1 ? line.number : r.floatFrom + (line.number - r.floatFrom) * eased;
            const bool changed = next != *value;
            *value = next;
            if (t >= 1)
                finish_line();
            return changed;
        });
}
bool bind_text(const char *id, char *buffer, std::size_t capacity) noexcept
{
    if (!buffer || capacity < 2)
        return false;
    if (g_observer)
        g_observer->value(id, IdKind::Text, buffer);
    return bound(
        id, IdKind::Text, [&](Saved &s) { s.s = buffer; },
        [&](const Saved &s) {
            const std::size_t n = std::min(s.s.size(), capacity - 1);
            std::memcpy(buffer, s.s.data(), n);
            buffer[n] = 0;
        },
        [&](const Line &line, bool) {
            if (line.op != Op::Type || !line.text)
                return false;
            const std::size_t all = std::min(std::strlen(line.text), capacity - 1);
            const std::size_t n = std::min(typed_bytes(line.text, ImGui::GetTime() - run().phaseStart), all);
            const bool changed = std::strlen(buffer) != n || std::memcmp(buffer, line.text, n) != 0;
            std::memcpy(buffer, line.text, n);
            buffer[n] = 0;
            if (n >= all)
                finish_line();
            return changed;
        });
}
bool bind_string(const char *id, std::string *value) noexcept
{
    if (!value)
        return false;
    if (g_observer)
        g_observer->value(id, IdKind::Text, value->c_str());
    return bound(
        id, IdKind::Text, [&](Saved &s) { s.s = *value; }, [&](const Saved &s) { *value = s.s; },
        [&](const Line &line, bool) {
            if (line.op != Op::Type || !line.text)
                return false;
            const std::size_t all = std::strlen(line.text);
            const std::size_t n = std::min(typed_bytes(line.text, ImGui::GetTime() - run().phaseStart), all);
            const bool changed = value->size() != n || value->compare(0, n, line.text, n) != 0;
            value->assign(line.text, n);
            if (n >= all)
                finish_line();
            return changed;
        });
}
void report_state(const char *id, bool value) noexcept
{
    if (g_observer)
        g_observer->state(id, value);
    auto &r = run();
    if (!r.active)
        return;
    auto it = r.states.find(std::string_view(id));
    if (it == r.states.end())
        it = r.states.emplace(id, StateValue{}).first;
    it->second.value = value;
    it->second.frame = ImGui::GetFrameCount();
}
void report_event(const char *id) noexcept
{
    auto &r = run();
    if (!r.active)
        return;
    auto it = r.states.find(std::string_view(id));
    if (it == r.states.end())
        it = r.states.emplace(id, StateValue{}).first;
    it->second.fired = true;
}
const char *take_request(const char *id) noexcept
{
    auto &r = run();
    if (!r.active || r.requests.empty())
        return nullptr;
    for (std::size_t i = 0; i < r.requests.size(); ++i)
        if (r.requests[i].id == id)
        {
            static std::string argument; // stays valid for the caller until the next request is taken
            argument = std::move(r.requests[i].argument);
            r.lastRequest = std::move(r.requests[i].id);
            r.lastRequestFrame = ImGui::GetFrameCount();
            r.requests.erase(r.requests.begin() + std::ptrdiff_t(i));
            return argument.c_str();
        }
    return nullptr;
}
} // namespace detail

void on_exit(std::function<void()> restore)
{
    auto &r = run();
    if (!restore)
        return;
    if (!r.active)
    {
        restore(); // no tutorial to end: put it back now
        return;
    }
    std::string key = r.lastRequestFrame == ImGui::GetFrameCount() ? r.lastRequest : std::string{};
    if (!key.empty())
        for (const auto &e : exits())
            if (e.key == key)
                return; // the first one holds the state from before the tutorial
    exits().push_back({std::move(key), std::move(restore)});
}

bool pointer_on_pane()
{
    if (!g_live)
        return false;
    const auto &r = run();
    if (!r.active || !r.paneHas)
        return false;
    return ImRect(r.panePos, {r.panePos.x + r.paneSize.x, r.panePos.y + r.paneSize.y}).Contains(ImGui::GetIO().MousePos);
}

// ====================================================================================================== workspace API
std::filesystem::path workspace()
{
    if (!workspace_override().empty())
        return workspace_override();
    return rsr::workspace_root() / "tutorial-workspace";
}
std::filesystem::path example(const char *relative)
{
    return workspace() / fs::path(relative ? relative : "");
}
namespace
{
bool lies_in(const fs::path &folder, const fs::path &path)
{
    auto base = folder.generic_wstring(), full = path.generic_wstring();
    if (base.empty() || full.size() < base.size())
        return false;
    const auto lower = [](std::wstring &s) {
        if (!s.empty())
            CharLowerBuffW(s.data(), DWORD(s.size()));
    };
    lower(base);
    lower(full);
    return full.compare(0, base.size(), base) == 0 && (full.size() == base.size() || full[base.size()] == L'/');
}
}
// Pages ask this in every frame, and it follows links on the disk.
bool in_workspace(const std::filesystem::path &path)
{
    if (path.empty())
        return false;
    const auto folder = workspace();
    const auto key = (folder / "|").u8string() + path.u8string();
    // Until the disk has answered, the text of the paths tells it.
    return background::fact("inside " + std::string(key.begin(), key.end()),
                            lies_in(folder.lexically_normal(), path.lexically_normal()), [folder, path] {
                                std::error_code ec;
                                return lies_in(fs::weakly_canonical(folder, ec), fs::weakly_canonical(path, ec));
                            });
}

namespace
{
// ====================================================================================================== flow
void fire(const char *id, const char *argument)
{
    auto &r = run();
    for (auto &p : r.requests)
        if (p.id == id)
        {
            p.argument = argument ? argument : "";
            p.since = ImGui::GetTime();
            return;
        }
    r.requests.push_back({id, argument ? argument : "", ImGui::GetTime()});
}
bool request_waiting(const char *id)
{
    for (const auto &p : run().requests)
        if (p.id == id)
            return true;
    return false;
}

void save_progress(bool done)
{
    auto &r = run();
    if (r.stack.empty())
        return;
    const auto &main = r.stack.front();
    const std::string id = main.t->id;
    const char *listedKey = rsr::universal_module_key(listed_module(*main.t));
    const std::string key = listedKey ? listedKey : "";
    const int step = main.step;
    mutate([&](Store &s) {
        auto &p = s.progress[id];
        p.step = done ? 0 : step;
        p.done = p.done || done;
        if (!key.empty() && std::find(s.seen.begin(), s.seen.end(), key) == s.seen.end())
            s.seen.emplace_back(key);
    });
}

void reopen()
{
    auto &r = run();
    r.openIndex = 0;
    r.openPending = false;
}
void start_script()
{
    auto &r = run();
    const auto *step = current_step();
    if (!step || step->script.empty())
        return;
    if (step->target && !on_screen(interest(step->target)))
        reopen();
    r.scripting = true;
    r.line = 0;
    r.phase = 0;
    r.lineStart = ImGui::GetTime();
    r.scriptError.clear();
}
void stop_script()
{
    auto &r = run();
    r.scripting = false;
    r.phase = 0;
}

void enter_step()
{
    auto &r = run();
    r.marks.clear();
    r.requests.clear();
    for (auto &entry : r.states)
        entry.second.fired = false;
    r.satisfied = r.already = false;
    r.judged = 0;
    r.moduleAsked = r.needChecked = r.needUnmet = false;
    r.needText = nullptr;
    r.demoStarted = false;
    r.targetWasOn = false;
    r.targetLostAt = 0;
    r.scriptError.clear();
    reopen();
    stop_script();
    r.stepStart = ImGui::GetTime();
    r.stepFrame = ImGui::GetFrameCount();
    r.finished = false;
    const auto *step = current_step();
    if (!step)
        return;
    want_mark(step->target, true);
    for (const char *f : step->focus)
        want_mark(f);
    if (step->advance == Advance::Click || step->advance == Advance::Edit)
        want_mark(step->advanceId ? step->advanceId : step->target);
    for (const auto &line : step->script)
        if (line.op != Op::Request && line.op != Op::Wait && line.op != Op::WaitState)
            want_mark(line.id);
    if (r.stack.size() == 1)
        save_progress(false);
}

/* Puts back what the tutorial changed: layout closures now (newest first), bound values when their control next
   draws. */
void run_restores()
{
    auto &list = exits();
    while (!list.empty())
    {
        auto fn = std::move(list.back().restore);
        list.pop_back();
        try
        {
            if (fn)
                fn();
        }
        catch (...)
        {
        }
    }
    for (auto &s : saved())
        s.pending = true;
}

void end_run(bool keepProgress)
{
    auto &r = run();
    if (!r.active)
        return;
    if (keepProgress && !r.finished && !r.preparing && !r.stack.empty())
        save_progress(false);
    r.active = false;
    r.stack.clear();
    r.marks.clear();
    r.requests.clear();
    r.states.clear();
    r.scripting = r.preparing = r.finished = false;
    r.paneHas = false;
    r.dim = 0;
    run_restores();
    update_live();
}

bool folders_present(const TutorialData &t)
{
    std::error_code ec;
    for (const char *folder : t.examples)
        if (!simple_folder(folder) || !fs::is_directory(workspace() / folder, ec))
            return false;
    return true;
}
void begin_prepare(const TutorialData &t)
{
    auto &p = prep();
    auto &r = run();
    if (p.thread.joinable())
        p.thread.join();
    p.errors.clear();
    p.finished = false;
    p.running = true;
    r.preparing = r.prepMine = true;
    r.prepErrors.clear();
    std::vector<std::string> folders;
    for (const char *f : t.examples)
        if (f && std::find(folders.begin(), folders.end(), f) == folders.end())
            folders.emplace_back(f);
    p.thread = rsr::map::Worker([folders = std::move(folders)] {
        auto &q = prep();
        std::string errors;
        for (const auto &folder : folders)
            rebuild_folder(folder.c_str(), errors);
        {
            std::lock_guard lock(q.mutex);
            q.errors = std::move(errors);
        }
        q.running = false;
        q.finished = true;
    });
}

void begin(TutorialData *t, int step, bool fresh)
{
    if (!t)
        return;
    ensure_built(*t);
    if (t->steps.empty())
        return;
    end_run(true);
    auto &r = run();
    offer() = -1;
    r = Run{};
    r.active = true;
    r.module = last_module();
    r.stack.push_back({t, std::clamp(step, 0, int(t->steps.size()) - 1), {}});
    g_live = true;
    // Example folders are made new when a tutorial starts at its first step, and whenever one is missing.
    if (!t->examples.empty() && (fresh || r.stack.front().step == 0 || !folders_present(*t)))
    {
        r.preparing = true;
        if (!prep().running)
            begin_prepare(*t); // otherwise update() starts it when the build still running has ended
    }
    else
        enter_step();
}

void go(int delta)
{
    auto &r = run();
    if (r.stack.empty())
        return;
    auto &q = r.stack.back();
    const int count = int(q.t->steps.size());
    const int next = q.step + delta;
    if (next < 0 || next >= count)
    {
        if (r.stack.size() > 1)
        {
            r.stack.pop_back(); // out of a lesson, back to the step that needed it
            enter_step();
            return;
        }
        if (next < 0)
            return;
        save_progress(true);
        r.finished = true;
        r.marks.clear();
        r.requests.clear();
        stop_script();
        run_restores();
        return;
    }
    q.step = next;
    q.tried.clear();
    enter_step();
}

/* Script, prerequisites, automatic opening and advancing for the current step. */
void update(int module)
{
    auto &r = run();
    r.module = module;
    if (r.preparing)
    {
        auto &p = prep();
        if (!r.prepMine)
        {
            if (!p.running)
                begin_prepare(*r.stack.front().t);
            return;
        }
        if (p.finished)
        {
            if (p.thread.joinable())
                p.thread.join();
            p.finished = false;
            {
                std::lock_guard lock(p.mutex);
                r.prepErrors = p.errors;
            }
            r.preparing = false;
            enter_step();
        }
        return;
    }
    if (r.finished)
        return;
    const auto *step = current_step();
    if (!step)
        return;
    const double now = ImGui::GetTime();
    const int want = step_module(*step);

    // The step's module is opened once; after that the user may look elsewhere and is told where the step is.
    if (want >= 0 && !module_showing(want))
    {
        if (!r.moduleAsked)
        {
            r.moduleAsked = true;
            r.handedOver = true;
            const std::string pending =
                std::string(r.stack.front().t->id) + "@" + std::to_string(r.stack.front().step);
            mutate([&](Store &s) { s.pending = pending; });
            rsr::universal_show_module(want);
        }
        r.stepStart = now;
        r.stepFrame = ImGui::GetFrameCount();
        return;
    }
    if (r.handedOver)
    {
        r.handedOver = false;
        mutate([](Store &s) { s.pending.clear(); });
        r.stepStart = now;
        r.stepFrame = ImGui::GetFrameCount();
        return;
    }
    r.moduleAsked = true;
    const int frames = ImGui::GetFrameCount() - r.stepFrame;
    if (frames < 3)
        return; // the module has reported its states by now
    const bool blocked = blocked_by_unsaved();

    // Prerequisites in the order the step lists them; each unmet one runs its lesson once.
    if (!step->needs.empty() && !r.needChecked)
    {
        r.needChecked = true;
        for (const auto &need : step->needs)
        {
            if (state_true(need.id))
                continue;
            auto &q = r.stack.back();
            bool tried = std::find(q.tried.begin(), q.tried.end(), need.id) != q.tried.end();
            for (const auto &s : r.stack)
                tried |= s.t->lesson && !std::strcmp(s.t->id, need.id);
            auto *lesson = tried ? nullptr : find_lesson(need.id);
            if (!lesson)
                continue;
            ensure_built(*lesson);
            if (lesson->steps.empty())
                continue;
            q.tried.emplace_back(need.id);
            r.stack.push_back({lesson, 0, {}});
            enter_step();
            return;
        }
    }
    r.needUnmet = false;
    r.needText = nullptr;
    for (const auto &need : step->needs)
        if (!state_true(need.id))
        {
            r.needUnmet = true;
            r.needText = need.argument;
            break;
        }
    // A lesson ends as soon as what it teaches is true.
    if (r.stack.size() > 1 && !r.scripting && frames > 30 && state_true(r.stack.back().t->id))
    {
        r.stack.pop_back();
        enter_step();
        return;
    }

    // open() requests one after the other, each once the one before was taken by the module.
    const int openCount = int(step->opens.size());
    if (!blocked && r.openIndex < openCount)
    {
        const auto &o = step->opens[std::size_t(r.openIndex)];
        if (!r.openPending)
        {
            fire(o.id, o.argument);
            r.openPending = true;
            r.openSince = now;
        }
        else if (!request_waiting(o.id) || now - r.openSince > 2.0)
        {
            // Not taken within 2 s (its page is not drawn, or the module is busy): it stays queued for as long as
            // the step is current and is taken when the module next asks.
            ++r.openIndex;
            r.openPending = false;
        }
    }
    const bool opened = r.openIndex >= openCount;
    // A target that was on screen and went away (a drawer or popup closed by a click elsewhere) is brought back.
    if (step->target)
    {
        if (on_screen(interest(step->target)))
        {
            r.targetWasOn = true;
            r.targetLostAt = 0;
        }
        else if (r.targetWasOn && !blocked && openCount && opened)
        {
            if (r.targetLostAt == 0)
                r.targetLostAt = now;
            else if (now - r.targetLostAt > 0.4)
            {
                r.targetWasOn = false;
                r.targetLostAt = 0;
                reopen();
            }
        }
    }
    if (step->demo && !r.demoStarted && !blocked && opened && now - r.stepStart > 0.8)
    {
        r.demoStarted = true;
        start_script();
    }
    if (blocked && r.scripting)
        stop_script();

    if (const Line *line = script_line())
    {
        const double waited = now - r.lineStart;
        const Mark *m = line->id ? interest(line->id) : nullptr;
        switch (line->op)
        {
        case Op::Wait:
            if (r.phase != 2 && waited >= double(line->number))
                finish_line();
            break;
        case Op::WaitState:
            if (r.phase != 2 && state_true(line->id))
                finish_line();
            break;
        case Op::Request:
            if (r.phase == 0)
            {
                fire(line->id, line->text);
                r.phase = 1;
                r.phaseStart = now;
            }
            else if (r.phase == 1)
            {
                if (!request_waiting(line->id))
                    finish_line();
                else if (now - r.phaseStart > 3.0)
                    r.scriptError = "The tutorial could not do this by itself right now. Follow the step by hand.";
            }
            break;
        default:
            if (r.phase == 0 && waited > 3.5)
                r.scriptError = on_screen(m) && m->disabled ? "This control is switched off right now, so the "
                                                               "tutorial can not use it. Follow the step by hand."
                                                             : "The tutorial could not find the control it needs on "
                                                               "screen. Follow the step by hand.";
            if (r.phase == 1 && (line->op == Op::Press || line->op == Op::Context) && now - r.phaseStart > 0.3)
                finish_line();
            break;
        }
        if (!r.scriptError.empty())
        {
            const std::string error = r.scriptError;
            stop_script();
            r.scriptError = error;
            r.requests.clear();
        }
        else if (r.phase == 2 && now - r.phaseStart > 0.25)
        {
            ++r.line;
            r.phase = 0;
            r.lineStart = now;
            if (r.line >= int(step->script.size()))
                stop_script();
        }
    }

    // Advance on what really happened. The condition is first looked at after the step's open() requests were
    // sent and its page has drawn, never in the frame the step became current. An event must fire while the step
    // is current. A state that is true at that first look was true before the step: the pane says so and waits
    // for Next, it does not jump ahead.
    if (!r.satisfied && !r.already && step->advance != Advance::Next && opened)
    {
        bool met = false, event = false;
        if (step->advance == Advance::State)
        {
            met = state_true(step->advanceId);
            if (const auto it = r.states.find(std::string_view(step->advanceId ? step->advanceId : ""));
                it != r.states.end())
                event = it->second.fired;
        }
        else if (const Mark *m = interest(step->advanceId ? step->advanceId : step->target))
            met = step->advance == Advance::Click ? m->clicked : m->edited;
        if (met)
        {
            if (step->advance == Advance::State && !event && r.judged < 6 && !r.demoStarted && !r.scripting)
                r.already = true;
            else
            {
                r.satisfied = true;
                r.satisfiedAt = now;
            }
        }
        ++r.judged;
    }
    if (r.satisfied && !r.scripting && now - r.satisfiedAt > 0.6)
        go(1);
}

// ====================================================================================================== drawing
/* Wraps only at spaces, so control names such as "Add files..." are never split at their dots. A line break in the
   text starts a new paragraph. */
void wrap_at_spaces(const char *text, float width)
{
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, 0});
    const char *p = text;
    while (*p)
    {
        if (*p == '\n')
        {
            ImGui::Dummy({0, ui::met().space_s});
            while (*p == '\n')
                ++p;
            continue;
        }
        const char *end = p, *fit = nullptr;
        while (*end && *end != '\n')
        {
            const char *word = end;
            while (*word == ' ')
                ++word;
            const char *next = word;
            while (*next && *next != ' ' && *next != '\n')
                ++next;
            if (fit && ImGui::CalcTextSize(p, next).x > width)
                break;
            fit = end = next;
        }
        ImGui::TextUnformatted(p, end);
        p = end;
        while (*p == ' ')
            ++p;
    }
    ImGui::PopStyleVar();
}
void tone_line(ui::Tone tone, ui::Icon icon, const char *text)
{
    const auto &m = ui::met();
    const ImU32 color = ui::tone_color(tone);
    const float size = ImGui::GetTextLineHeight();
    const auto p = ImGui::GetCursorScreenPos();
    ui::draw_icon(ImGui::GetWindowDrawList(), icon, {p.x + size * .5f, p.y + size * .5f}, size * .8f, color);
    ImGui::SetCursorScreenPos({p.x + size + m.space_xs, p.y});
    ImGui::BeginGroup();
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    wrap_at_spaces(text, ImGui::GetContentRegionAvail().x);
    ImGui::PopStyleColor();
    ImGui::EndGroup();
}
/* Width a kit button takes for this label (ui_kit button_impl: side padding space_l, semibold at most). */
float button_width(const char *label)
{
    ui::push_font_semibold();
    const float w = ImGui::CalcTextSize(label, nullptr, true).x;
    ui::pop_font();
    return std::ceil(w + ui::met().space_l * 2);
}

float overlap(const ImRect &a, const ImRect &b)
{
    const float w = std::min(a.Max.x, b.Max.x) - std::max(a.Min.x, b.Min.x);
    const float h = std::min(a.Max.y, b.Max.y) - std::max(a.Min.y, b.Min.y);
    return w > 0 && h > 0 ? w * h : 0;
}
/* Where the pane goes: beside `avoid` on a side with room, never on it; with nothing to avoid, bottom right. */
ImVec2 place(const ImRect &work, const ImRect *avoid, ImVec2 size, const std::vector<ImRect> &soft, int &side)
{
    const float margin = ui::met().space_l, gap = ui::met().space_m;
    const ImRect area(work.Min.x + margin, work.Min.y + margin, work.Max.x - margin, work.Max.y - margin);
    const auto clampX = [&](float x) { return std::clamp(x, area.Min.x, std::max(area.Min.x, area.Max.x - size.x)); };
    const auto clampY = [&](float y) { return std::clamp(y, area.Min.y, std::max(area.Min.y, area.Max.y - size.y)); };
    if (!avoid)
    {
        side = -1;
        return {clampX(area.Max.x - size.x), clampY(area.Max.y - size.y)};
    }
    const ImRect &a = *avoid;
    const ImVec2 candidates[4] = {{a.Max.x + gap, clampY(a.Min.y)},           // right
                                  {clampX(a.Min.x), a.Max.y + gap},           // below
                                  {a.Min.x - gap - size.x, clampY(a.Min.y)},  // left
                                  {clampX(a.Min.x), a.Min.y - gap - size.y}}; // above
    int best = -1;
    float bestScore = 0;
    for (int i = 0; i < 4; ++i)
    {
        const ImRect box(candidates[i], {candidates[i].x + size.x, candidates[i].y + size.y});
        if (box.Min.x < area.Min.x - .5f || box.Min.y < area.Min.y - .5f || box.Max.x > area.Max.x + .5f ||
            box.Max.y > area.Max.y + .5f)
            continue;
        float score = float(i);
        for (const auto &s : soft)
            score += overlap(box, s) > 0 ? 8.f : 0.f;
        if (i == side)
            score -= 2.5f; // stay on the side it is on while that still works
        if (best < 0 || score < bestScore)
        {
            best = i;
            bestScore = score;
        }
    }
    if (best >= 0)
    {
        side = best;
        return candidates[best];
    }
    // No side has room (the target fills the window): take the corner that covers the least of it.
    const ImVec2 corners[4] = {{area.Max.x - size.x, area.Max.y - size.y},
                               {area.Min.x, area.Max.y - size.y},
                               {area.Max.x - size.x, area.Min.y},
                               {area.Min.x, area.Min.y}};
    int corner = 0;
    float least = -1;
    for (int i = 0; i < 4; ++i)
    {
        const ImVec2 p{clampX(corners[i].x), clampY(corners[i].y)};
        const float covered = overlap(ImRect(p, {p.x + size.x, p.y + size.y}), a);
        if (least < 0 || covered < least)
        {
            least = covered;
            corner = i;
        }
    }
    side = 4 + corner;
    return {clampX(corners[corner].x), clampY(corners[corner].y)};
}

/* Screen minus the holes, as rectangles (bands between the holes' edges). */
void outside(const ImRect &screen, const std::vector<ImRect> &holes, std::vector<ImRect> &out)
{
    out.clear();
    std::vector<float> ys{screen.Min.y, screen.Max.y};
    for (const auto &h : holes)
    {
        ys.push_back(std::clamp(h.Min.y, screen.Min.y, screen.Max.y));
        ys.push_back(std::clamp(h.Max.y, screen.Min.y, screen.Max.y));
    }
    std::sort(ys.begin(), ys.end());
    ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
    std::vector<std::pair<float, float>> spans;
    for (std::size_t i = 0; i + 1 < ys.size(); ++i)
    {
        const float y0 = ys[i], y1 = ys[i + 1];
        spans.clear();
        for (const auto &h : holes)
            if (h.Min.y < y1 && h.Max.y > y0)
                spans.emplace_back(std::max(h.Min.x, screen.Min.x), std::min(h.Max.x, screen.Max.x));
        std::sort(spans.begin(), spans.end());
        float x = screen.Min.x;
        for (const auto &[a, b] : spans)
        {
            if (a > x)
                out.emplace_back(x, y0, a, y1);
            x = std::max(x, b);
        }
        if (x < screen.Max.x)
            out.emplace_back(x, y0, screen.Max.x, y1);
    }
}

bool dark_theme()
{
    const ImVec4 bg = ImGui::ColorConvertU32ToFloat4(ui::tok().bg);
    return bg.x * .299f + bg.y * .587f + bg.z * .114f < .5f;
}

struct Spot
{
    ImGuiViewport *viewport = nullptr;
    const Mark *target = nullptr; // on screen, or null
    std::vector<ImRect> holes;    // sharp regions, padded; the target first when there is one
    std::vector<ImRect> popups;   // open popup windows the pane stays out of
    bool blurred = true;
};

/* Draws the dim or blur layer below popups and the pane, and the outline of the target above everything. */
void draw_spotlight(const Spot &spot, int tutorialModule, ImGuiWindow *&dimWindow)
{
    auto &r = run();
    const auto &m = ui::met();
    dimWindow = nullptr;
    const float goal = spot.holes.empty() ? 0.f : 1.f;
    r.dim += (goal - r.dim) * std::min(1.f, ImGui::GetIO().DeltaTime * 10.f);
    if (std::fabs(goal - r.dim) < .01f)
        r.dim = goal;
    if (r.dim <= 0 || !spot.viewport || spot.holes.empty())
        return;
    auto *viewport = spot.viewport;
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
    constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking |
                           ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                           ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground |
                           ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##tutorial-dim", nullptr, flags))
    {
        dimWindow = ImGui::GetCurrentWindow();
        auto *list = ImGui::GetWindowDrawList();
        static std::vector<ImRect> pieces;
        outside(ImRect(viewport->Pos, {viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y}),
                spot.holes, pieces);
        const bool dark = dark_theme();
        bool drawn = false;
        if (spot.blurred)
        {
            const int level = dark ? 150 : 205;
            drawn = blur::draw(list, viewport, pieces.data(), int(pieces.size()),
                               IM_COL32(level, level, level, int(255 * r.dim)));
        }
        if (!drawn)
        {
            const ImU32 shade = IM_COL32(0, 0, 0, int(float(dark ? 115 : 80) * r.dim));
            for (const auto &p : pieces)
                list->AddRectFilled(p.Min, p.Max, shade);
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);

    // Outline: the taught control in the module colour, further sharp regions with a quiet line.
    auto *front = ImGui::GetForegroundDrawList(viewport);
    const ImU32 color = module_tint(tutorialModule);
    const float pulse = .72f + .28f * float(std::sin(ImGui::GetTime() * 3.2));
    for (std::size_t i = 0; i < spot.holes.size(); ++i)
    {
        const bool main = spot.target && i == 0;
        const auto &h = spot.holes[i];
        if (main)
        {
            front->AddRect({h.Min.x - 2, h.Min.y - 2}, {h.Max.x + 2, h.Max.y + 2}, ui::with_alpha(color, .22f * r.dim),
                           m.radius_m + 2, 0, 4.f);
            front->AddRect(h.Min, h.Max, ui::with_alpha(color, pulse * r.dim), m.radius_m, 0, 2.f);
        }
        else
            front->AddRect(h.Min, h.Max, ui::with_alpha(ui::tok().line, r.dim), m.radius_m, 0, 1.f);
    }
    // While the tutorial operates a control, a ring closes in on it so the eye follows.
    if (const Line *line = script_line(); line && line->id && r.phase == 0)
        if (const Mark *mark = interest(line->id); on_screen(mark) && mark->viewport == viewport)
        {
            const float t = std::clamp(float((ImGui::GetTime() - r.lineStart) / 0.45), 0.f, 1.f);
            front->AddCircle(mark->rect.GetCenter(), (28.f - 20.f * t) * m.scale, ui::with_alpha(color, .35f + .65f * t),
                             0, 2.f);
        }
}

enum PaneAction
{
    PaneNone,
    PaneBack,
    PaneNext,
    PaneExit,
    PaneRestart,
    PaneDoIt,
    PaneOpenModule,
    PaneShowMe,
    PaneRetry,
    PaneNextTutorial
};

TutorialData *next_unfinished(const TutorialData *after)
{
    bool passed = false;
    for (auto *t : ordered())
    {
        if (t == after)
        {
            passed = true;
            continue;
        }
        if (passed && listed_module(*t) == listed_module(*after) && !progress_of(*t).done)
            return t;
    }
    return nullptr;
}

/* Card header: module icon, title, position, x at the top right. True when the x was used. bottom is where the
   header ends (a double click above it returns a moved card to its automatic place). */
bool pane_header(ImGuiWindow *window, int module, const char *title, const char *position, float &bottom)
{
    const auto &t = ui::tok();
    const auto &m = ui::met();
    auto *draw = ImGui::GetWindowDrawList();
    // Module colour rule along the top edge, inside the rounded corners.
    draw->AddLine({window->Pos.x + m.radius_l, window->Pos.y + 1},
                  {window->Pos.x + window->Size.x - m.radius_l, window->Pos.y + 1}, module_tint(module), 2.f);
    const float line = ImGui::GetTextLineHeight();
    const float icon = std::round(m.type_body * 1.25f);
    const auto head = ImGui::GetCursorScreenPos();
    const float right = window->WorkRect.Max.x;
    // x first: it sits on the title's line, centred on it.
    ImGui::SetCursorScreenPos({right - m.icon_button, head.y + std::round((line - m.icon_button) * .5f)});
    const bool closed = ui::icon_button("##tutorial-close", ui::Icon::Close, "Skip tutorial");
    float textRight = right - m.icon_button - m.space_s;
    if (position && *position)
    {
        ui::push_font_small();
        const auto size = ImGui::CalcTextSize(position);
        draw->AddText({textRight - size.x, head.y + std::round((line - size.y) * .5f)}, t.dim, position);
        textRight -= size.x + m.space_m;
        ui::pop_font();
    }
    float textX = head.x;
    if (module >= 0 && module < ui::kModuleCount)
    {
        ui::draw_module_icon(draw, ui::Module(module), {head.x + icon * .5f, head.y + line * .5f}, icon,
                             ui::module_color(ui::Module(module)));
        textX += icon + m.space_s;
    }
    else if (module == ui::kModuleCount)
    {
        ui::draw_icon(draw, ui::Icon::Home, {head.x + icon * .5f, head.y + line * .5f}, icon, t.accent);
        textX += icon + m.space_s;
    }
    ImGui::SetCursorScreenPos({textX, head.y});
    ui::push_font_semibold();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::max(1.f, textRight - textX));
    ImGui::TextUnformatted(title);
    ImGui::PopTextWrapPos();
    ui::pop_font();
    bottom = std::max(ImGui::GetCursorScreenPos().y, head.y + line);
    ImGui::SetCursorScreenPos({head.x, bottom});
    ImGui::Dummy({0, 0});
    return closed;
}

struct PaneStyle
{
    std::optional<ui::ModuleAccent> accent;
    explicit PaneStyle(int module)
    {
        const auto &t = ui::tok();
        const auto &m = ui::met();
        if (module >= 0 && module < ui::kModuleCount)
            accent.emplace(ui::Module(module));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, t.popup);
        ImGui::PushStyleColor(ImGuiCol_Border, t.line);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, m.radius_l);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_l, m.space_l});
    }
    ~PaneStyle()
    {
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);
    }
    PaneStyle(const PaneStyle &) = delete;
    PaneStyle &operator=(const PaneStyle &) = delete;
};
// No NoMove: the user may drag a card by any empty part of it.
// No NoResize and no NoScrollbar: the user can drag any edge (the vendored ImGui keeps that size for self-sizing
// windows, a double click on the edge returns to automatic), and a card made smaller than its text scrolls.
constexpr ImGuiWindowFlags kPaneFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize;

/* Lets the card that was just begun be used while a menu, list or dialog is open. Dear ImGui closes a popup when a
   window outside its begin stack gets the focus, and gives that first click to nothing else, so the card joins the stack
   of the topmost popup. A popup opened from the card is already above it. Begin sets the link again every frame. */
void join_open_popup(ImGuiWindow *card)
{
    const ImGuiContext &g = *GImGui;
    for (int i = g.OpenPopupStack.Size - 1; i >= 0; --i)
        if (ImGuiWindow *popup = g.OpenPopupStack[i].Window;
            popup && popup->WasActive && !ImGui::IsWindowWithinBeginStackOf(popup, card))
        {
            card->ParentWindowInBeginStack = popup;
            return;
        }
}

/* Capture runs only: scripted mouse input that shows what the card does when it is dragged, resized, dropped outside
   the window, or when the next step comes after that (see capture_input). */
struct CaptureScript
{
    int mode = -1; // -1 not read yet, 0 none, 1 move, 2 resize, 3 offscreen, 4 next
    int phase = 0, frame = 0;
    double mark = 0;
    ImVec2 from{}, to{};
    ImRect next{}; // the card's Next button, as drawn
    bool done = false;
};
CaptureScript &capture_script()
{
    static CaptureScript s;
    return s;
}

/* Where the user dragged the card to, for the current step (a double click on the card's header also drops it). */
struct UserPlace
{
    bool set = false;
    ImVec2 pos{};
};
UserPlace &user_place()
{
    static UserPlace p;
    return p;
}

/* Drops the size the user gave a self-sizing window (kept by the vendored ImGui per window id), so it sizes itself
   again. */
void forget_user_size(ImGuiWindow *window)
{
    if (!window)
        return;
    auto &sizes = GImGui->SettingsUserSizes;
    for (int i = sizes.Size - 1; i >= 0; --i)
        if (sizes[i].ID == window->ID)
        {
            sizes.erase(sizes.Data + i);
            ImGui::MarkIniSettingsDirty();
        }
    window->UserSize = {0, 0};
}

/* The pane. Never takes keyboard focus; sits beside the target and glides there. A drag or an edge resize by the user
   holds for the current step only: every step places and sizes the card for its own target again. */
/* True while the user drags an edge or corner of this window. That drag owns the position too (left and top edges
   move the window), so the card must not force its position on such a frame. */
bool edge_dragged(ImGuiWindow *window)
{
    const ImGuiID active = GImGui->ActiveId;
    if (!window || !active)
        return false;
    for (int corner = 0; corner < 4; ++corner)
        if (active == ImGui::GetWindowResizeCornerID(window, corner))
            return true;
    for (int dir = ImGuiDir_Left; dir <= ImGuiDir_Down; ++dir)
        if (active == ImGui::GetWindowResizeBorderID(window, ImGuiDir(dir)))
            return true;
    return false;
}

PaneAction draw_pane(const Spot &spot, ImGuiWindow *&paneWindow)
{
    auto &r = run();
    const auto &t = ui::tok();
    const auto &m = ui::met();
    ImGuiContext &g = *GImGui;
    PaneAction action = PaneNone;
    paneWindow = nullptr;
    const auto *tutorial = current_tutorial();
    if (!tutorial)
        return action;
    const int tutorialModule = listed_module(*tutorial);
    const auto *step = r.preparing || r.finished ? nullptr : current_step();
    auto *viewport = spot.viewport ? spot.viewport : ImGui::GetMainViewport();
    const float width = std::round(470.f * m.scale);
    const ImRect work(viewport->WorkPos,
                      {viewport->WorkPos.x + viewport->WorkSize.x, viewport->WorkPos.y + viewport->WorkSize.y});
    auto &user = user_place();
    ImGuiWindow *existing = ImGui::FindWindowByName("##module-tutorial");
    {
        // A new step (or the preparing and finished cards): back to automatic place and size.
        static const void *shownFor = nullptr;
        static std::size_t shownDepth = 0;
        const void *now = step ? static_cast<const void *>(step) : static_cast<const void *>(tutorial);
        if (now != shownFor || r.stack.size() != shownDepth)
        {
            shownFor = now;
            shownDepth = r.stack.size();
            user.set = false;
            forget_user_size(existing);
            r.paneSize.x = 0;
        }
    }
    const ImVec2 size{r.paneSize.x > 0 ? r.paneSize.x : width, r.paneSize.y > 0 ? r.paneSize.y : 220.f * m.scale};
    bool moving = existing && g.MovingWindow == existing;
    const bool resizing = edge_dragged(existing);
    if (moving && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
        user.set = true; // a plain click on the card does not pin it
    if (resizing)
    {
        r.panePos = existing->Pos;
        if (user.set)
            user.pos = existing->Pos;
        r.paneHas = true;
        moving = true; // the position is not forced this frame
    }
    else if (moving)
    {
        r.panePos = user.pos = existing->Pos;
        r.paneHas = true;
    }
    else if (user.set)
    {
        // Stays where the user put it, inside the window whatever its size becomes.
        user.pos.x = std::clamp(user.pos.x, work.Min.x, std::max(work.Min.x, work.Max.x - size.x));
        user.pos.y = std::clamp(user.pos.y, work.Min.y, std::max(work.Min.y, work.Max.y - size.y));
        r.panePos = user.pos;
        r.paneHas = true;
    }
    else
    {
        // Beside the target and clear of open popups; eased so the pane travels instead of jumping.
        ImRect avoidBox;
        const ImRect *avoid = nullptr;
        if (spot.target)
        {
            avoidBox = spot.holes.front();
            if (spot.target->inPopup)
                avoidBox.Add(spot.target->popup);
            // The menu or list the target has opened belongs to it: the step is about its entries.
            for (const auto &popup : spot.popups)
                if (popup.Overlaps(spot.holes.front()))
                    avoidBox.Add(popup);
            avoid = &avoidBox;
        }
        std::vector<ImRect> soft(spot.holes.begin() + (spot.target ? 1 : 0), spot.holes.end());
        soft.insert(soft.end(), spot.popups.begin(), spot.popups.end());
        const ImVec2 goal = place(work, avoid, size, soft, r.paneSide);
        if (!r.paneHas)
        {
            r.panePos = goal;
            r.paneHas = true;
        }
        else
        {
            const float k = 1.f - std::exp(-ImGui::GetIO().DeltaTime * 12.f);
            r.panePos.x += (goal.x - r.panePos.x) * k;
            r.panePos.y += (goal.y - r.panePos.y) * k;
            if (std::fabs(goal.x - r.panePos.x) < .5f && std::fabs(goal.y - r.panePos.y) < .5f)
                r.panePos = goal;
        }
        // Easing covers the travel only: a card that just grew or a window that just shrank never leaves it outside.
        r.panePos.x = std::clamp(r.panePos.x, work.Min.x, std::max(work.Min.x, work.Max.x - size.x));
        r.panePos.y = std::clamp(r.panePos.y, work.Min.y, std::max(work.Min.y, work.Max.y - size.y));
    }

    PaneStyle style(tutorialModule);
    ImGui::SetNextWindowViewport(viewport->ID);
    if (!moving)
        ImGui::SetNextWindowPos({std::round(r.panePos.x), std::round(r.panePos.y)}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({width, 0}, ImGuiCond_Always);
    if (ImGui::Begin("##module-tutorial", nullptr, kPaneFlags))
    {
        auto *window = ImGui::GetCurrentWindow();
        paneWindow = window;
        join_open_popup(window);
        r.paneSize = window->Size;
        const auto &q = r.stack.back();
        const int count = int(q.t->steps.size());
        char position[48]{};
        if (step)
            std::snprintf(position, sizeof position, "%d of %d", q.step + 1, count);
        float headerBottom = 0;
        if (pane_header(window, tutorialModule, tutorial->title, position, headerBottom))
            action = PaneExit;
        if (step)
        {
            // Progress as a thin rule under the header (the kit bar reserves a whole control row).
            ImGui::Dummy({0, m.space_s});
            const ImVec2 bar = ImGui::GetCursorScreenPos();
            const float barW = ImGui::GetContentRegionAvail().x, barH = std::round(3.f * m.scale);
            auto *draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(bar, {bar.x + barW, bar.y + barH}, t.line, barH * .5f);
            const float done = barW * float(q.step + 1) / float(std::max(1, count));
            draw->AddRectFilled(bar, {bar.x + std::max(barH, done), bar.y + barH}, module_tint(tutorialModule), barH * .5f);
            ImGui::Dummy({barW, barH});
        }
        ImGui::Dummy({0, m.space_m});
        const float textW = ImGui::GetContentRegionAvail().x;
        const float rightEdge = window->WorkRect.Max.x;

        if (r.preparing)
        {
            ui::push_font_semibold();
            ImGui::TextUnformatted("Preparing example files");
            ui::pop_font();
            wrap_at_spaces("This tutorial works on its own example files, so your files and the game are never "
                           "touched. They are being made now.",
                           textW);
        }
        else if (r.finished)
        {
            ui::push_font_semibold();
            ImGui::TextUnformatted("Tutorial finished");
            ui::pop_font();
            wrap_at_spaces("Everything the tutorial changed has been put back. You can run it again at any time from "
                           "the Tutorials menu, from Home or from Settings.",
                           textW);
            ImGui::Dummy({0, m.space_s});
            const float rowY = ImGui::GetCursorScreenPos().y;
            if (ui::secondary_button("Run it again", ui::Icon::Refresh))
                action = PaneRestart;
            if (auto *next = next_unfinished(tutorial))
            {
                char label[160];
                std::snprintf(label, sizeof label, "Next: %s", next->title);
                const float w = std::min(button_width(label), std::round(textW * .6f));
                ImGui::SetCursorScreenPos({rightEdge - w, rowY});
                if (ui::primary_button(label, ui::Icon::None, {w, 0}))
                    action = PaneNextTutorial;
            }
        }
        else if (step)
        {
            const int want = step_module(*step);
            if (r.stack.size() > 1)
            {
                ui::push_font_small();
                ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
                ImGui::Text("First: %s", r.stack.back().t->title);
                ImGui::PopStyleColor();
                ui::pop_font();
            }
            ui::push_font_semibold();
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textW);
            ImGui::TextUnformatted(step->title);
            ImGui::PopTextWrapPos();
            ui::pop_font();
            wrap_at_spaces(step->body, textW);
            if (step->action)
            {
                ImGui::Dummy({0, m.space_s});
                ui::push_font_semibold();
                tone_line(ui::Tone::Accent, ui::Icon::ChevronRight, step->action);
                ui::pop_font();
            }
            if (step->path)
            {
                ImGui::Dummy({0, m.space_xs});
                const std::string full = example(step->path).string();
                ui::push_font_mono();
                ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textW);
                ImGui::TextUnformatted(full.c_str());
                ImGui::PopTextWrapPos();
                ImGui::PopStyleColor();
                ui::pop_font();
                if (ui::link_button("Copy path", ui::Icon::Copy))
                    ImGui::SetClipboardText(full.c_str());
            }

            // Plain messages: where the step is, what is missing, what the tutorial could not do.
            const bool elsewhere = want >= 0 && !module_showing(want);
            const bool missing = !elsewhere && step->target && !on_screen(interest(step->target)) &&
                                 ImGui::GetTime() - r.stepStart > 0.7 && !r.scripting;
            const bool blocked = blocked_by_unsaved();
            bool showMe = false;
            ImGui::Dummy({0, m.space_s});
            if (!r.prepErrors.empty() && q.step == 0 && r.stack.size() == 1)
            {
                tone_line(ui::Tone::Warn, ui::Icon::Warning,
                          ("Some example files could not be made:\n" + r.prepErrors).c_str());
                if (ui::link_button("Try again", ui::Icon::Refresh))
                    action = PaneRetry;
            }
            if (elsewhere)
            {
                char text[160];
                std::snprintf(text, sizeof text, "This step is in %s.", module_name(want));
                tone_line(ui::Tone::Warn, ui::Icon::Info, text);
            }
            else if (blocked)
                tone_line(ui::Tone::Warn, ui::Icon::Warning,
                          "You have unsaved work here. Save it first. The tutorial changes nothing by itself until "
                          "you do.");
            else if (r.needUnmet)
                tone_line(ui::Tone::Warn, ui::Icon::Info,
                          r.needText ? r.needText : "This step needs something an earlier step makes. Go back and "
                                                    "do that step first.");
            else if (!r.scriptError.empty())
                tone_line(ui::Tone::Warn, ui::Icon::Warning, r.scriptError.c_str());
            else if (missing)
            {
                tone_line(ui::Tone::Warn, ui::Icon::Search,
                          step->missing ? step->missing
                                        : "The part this step points at is not on screen right now. Open the panel "
                                          "or tab it is in.");
                showMe = !step->opens.empty();
            }
            else if (r.satisfied || r.already)
                tone_line(ui::Tone::Ok, ui::Icon::Check, r.already ? "Already done. Press Next." : "Done.");
            else if (r.scripting)
                tone_line(ui::Tone::Dim, ui::Icon::Play,
                          script_line() && script_line()->op == Op::WaitState
                              ? "Waiting for it to finish."
                              : "Watch: the tutorial is doing this step.");
            else if (step->advance != Advance::Next)
                tone_line(ui::Tone::Dim, ui::Icon::Clock, "Waiting for you to do this.");
            ImGui::Dummy({0, m.space_s});

            // Footer: Back on the left; Show me, Do it for me and Next or Skip step on the right.
            const bool canDo = !step->script.empty() && !r.scripting && !blocked && !elsewhere && !r.satisfied;
            const bool waits = step->advance != Advance::Next && !r.satisfied && !r.already;
            const bool last = r.stack.size() == 1 && q.step + 1 >= count;
            const char *next = waits ? "Skip step" : last ? "Finish" : "Next";
            char openLabel[96];
            std::snprintf(openLabel, sizeof openLabel, "Open %s", module_name(want));
            const bool back = q.step > 0 || r.stack.size() > 1;
            const float rowY = ImGui::GetCursorScreenPos().y;
            if (back && ui::secondary_button("Back", ui::Icon::None, {button_width("Back"), 0}))
                action = PaneBack;
            float right = 0;
            if (elsewhere)
                right = button_width(openLabel);
            else
            {
                right = button_width(next);
                if (canDo)
                    right += button_width("Do it for me") + m.space_s;
                if (showMe)
                    right += button_width("Show me") + m.space_s;
            }
            ImGui::SetCursorScreenPos({rightEdge - right, rowY});
            if (elsewhere)
            {
                if (ui::primary_button(openLabel, ui::Icon::None, {button_width(openLabel), 0}))
                    action = PaneOpenModule;
            }
            else
            {
                if (showMe)
                {
                    if (ui::secondary_button("Show me", ui::Icon::None, {button_width("Show me"), 0}))
                        action = PaneShowMe;
                    ImGui::SameLine(0, m.space_s);
                }
                if (canDo)
                {
                    if (ui::secondary_button("Do it for me", ui::Icon::None, {button_width("Do it for me"), 0}))
                        action = PaneDoIt;
                    ImGui::SameLine(0, m.space_s);
                }
                const ImVec2 nextSize{button_width(next), 0};
                if (waits ? ui::secondary_button(next, ui::Icon::None, nextSize)
                          : ui::primary_button(next, ui::Icon::None, nextSize))
                    action = PaneNext;
                capture_script().next = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
            }
            ImGui::Dummy({0, m.space_xs});
            ui::push_font_small();
            if (ui::link_button("Start this tutorial again", ui::Icon::Refresh))
                action = PaneRestart;
            ui::pop_font();
        }
        // A double click on the header returns a moved card to its automatic place beside the target.
        if (user.set && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !ImGui::IsAnyItemHovered() &&
            ImGui::IsWindowHovered() && g.IO.MousePos.y < headerBottom)
            user.set = false;
        // Keyboard focus stays with the module: a click on the pane hands focus straight back.
        if (g.NavWindow == window)
        {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && g.ActiveId == 0 && g.MovingWindow != window)
                if (ImGuiWindow *before = r.focusBefore ? ImGui::FindWindowByID(r.focusBefore) : nullptr;
                    before && before->WasActive)
                    ImGui::FocusWindow(before);
        }
        else if (g.NavWindow)
            r.focusBefore = g.NavWindow->ID;
    }
    ImGui::End();
    return action;
}

/* Display order while a tutorial shows: module windows, dim layer, open popups, pane, tooltip. */
void order_windows(ImGuiWindow *dimWindow, ImGuiWindow *paneWindow)
{
    ImGuiContext &g = *GImGui;
    if (dimWindow)
        ImGui::BringWindowToDisplayFront(dimWindow);
    for (const auto &popup : g.OpenPopupStack)
        if (popup.Window && popup.Window->WasActive)
            ImGui::BringWindowToDisplayFront(popup.Window->RootWindow);
    if (paneWindow)
        ImGui::BringWindowToDisplayFront(paneWindow);
    ImGuiWindow *tooltip = nullptr;
    for (ImGuiWindow *w : g.Windows)
        if ((w->Flags & ImGuiWindowFlags_Tooltip) && w->Active)
            tooltip = w;
    if (tooltip)
        ImGui::BringWindowToDisplayFront(tooltip);
}

void collect_spot(Spot &spot)
{
    auto &r = run();
    const auto &m = ui::met();
    const ImGuiContext &g = *GImGui;
    spot.viewport = ImGui::GetMainViewport();
    const auto *step = r.preparing || r.finished ? nullptr : current_step();
    if (step)
    {
        const auto pad = [&](const Mark &mark, float by) {
            ImRect h = mark.rect;
            h.Expand(by);
            return h;
        };
        if (const Mark *target = interest(step->target); on_screen(target))
        {
            spot.target = target;
            spot.viewport = target->viewport ? target->viewport : spot.viewport;
            spot.holes.push_back(pad(*target, std::round(5 * m.scale)));
            if (target->inPopup)
                spot.holes.push_back(target->popup);
        }
        for (const char *f : step->focus)
            if (const Mark *mark = interest(f); on_screen(mark) && (!spot.target || mark->viewport == spot.viewport))
                spot.holes.push_back(pad(*mark, std::round(3 * m.scale)));
        // A control the tutorial is operating right now stays sharp too.
        if (const Line *line = script_line(); line && line->id && !spot.holes.empty())
            if (const Mark *mark = interest(line->id); on_screen(mark))
                spot.holes.push_back(pad(*mark, std::round(3 * m.scale)));
        spot.blurred = !step->sharp;
    }
    for (const auto &popup : g.OpenPopupStack)
        if (popup.Window && popup.Window->WasActive)
            spot.popups.push_back(popup.Window->Rect());
}

// ====================================================================================================== lists
struct ModuleSummary
{
    int total = 0, done = 0;
    TutorialData *next = nullptr; // first unfinished
    TutorialData *first = nullptr;
};
ModuleSummary summarize(int module)
{
    ModuleSummary s;
    for (auto *t : ordered())
        if (listed_module(*t) == module)
        {
            ++s.total;
            if (!s.first)
                s.first = t;
            if (progress_of(*t).done)
                ++s.done;
            else if (!s.next)
                s.next = t;
        }
    return s;
}

/* One tutorial row: title, state and summary, one button. Every tutorial can be run again at any time, whatever
   its state. True when the button was used. */
bool tutorial_row(TutorialData &t, float width)
{
    const auto &tk = ui::tok();
    const auto &m = ui::met();
    ensure_built(t);
    const Progress p = progress_of(t);
    const int count = int(t.steps.size());
    const bool started = !p.done && p.step > 0;
    const bool active = current_tutorial() == &t;
    const char *label = active ? "Running" : p.done ? "Run again" : started ? "Continue" : "Start";
    ImGui::PushID(t.id);
    const float buttonW = button_width("Run again");
    const auto top = ImGui::GetCursorScreenPos();
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::max(1.f, width - buttonW - m.space_l));
    ImGui::TextUnformatted(t.title);
    ui::push_font_small();
    ImGui::PushStyleColor(ImGuiCol_Text, tk.dim);
    if (p.done)
        ImGui::Text("Finished, %d steps. %s", count, t.summary);
    else if (started)
        ImGui::Text("Step %d of %d. %s", std::min(p.step + 1, count), count, t.summary);
    else
        ImGui::Text("%d steps. %s", count, t.summary);
    ImGui::PopStyleColor();
    ui::pop_font();
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    const float rowH = ImGui::GetItemRectSize().y;
    ImGui::SetCursorScreenPos({top.x + width - buttonW, top.y + std::max(0.f, std::round((rowH - m.button_h) * .5f))});
    bool used = false;
    if (p.done || active)
        used = ui::secondary_button(label, ui::Icon::None, {buttonW, 0}, !active);
    else
        used = ui::primary_button(label, ui::Icon::None, {buttonW, 0});
    ImGui::SetCursorScreenPos({top.x, top.y + std::max(rowH, m.button_h) + m.space_s});
    ImGui::Dummy({0, 0});
    ImGui::PopID();
    if (used)
        begin(&t, p.done ? 0 : p.step, p.done);
    return used;
}

void module_popup(int module)
{
    const auto &m = ui::met();
    const float width = std::round(520 * m.scale);
    ImGui::SetNextWindowSizeConstraints({width + m.space_l * 2, 0},
                                        {width + m.space_l * 2, ImGui::GetMainViewport()->WorkSize.y * .7f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_l, m.space_l});
    if (ImGui::BeginPopup("##tutorial-list"))
    {
        ui::push_font_semibold();
        ImGui::Text("%s tutorials", module_name(module));
        ui::pop_font();
        ImGui::Dummy({0, m.space_xs});
        bool any = false;
        for (auto *t : ordered())
            if (listed_module(*t) == module)
            {
                any = true;
                if (tutorial_row(*t, width))
                    ImGui::CloseCurrentPopup();
            }
        if (!any)
            ImGui::TextDisabled("No tutorial has been written for this module yet.");
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

/* Every module that has tutorials, each row opening its list. Shown on Home and in Settings. */
void module_list(bool home, float width)
{
    const auto &tk = ui::tok();
    const auto &m = ui::met();
    static int openHome = -2, openSettings = -2; // module whose tutorials are listed; -2 none
    int &open = home ? openHome : openSettings;
    static int checked = -1;
    if (checked < ImGui::GetFrameCount() - 1)
        refresh(); // first frame a list is shown again
    checked = ImGui::GetFrameCount();
    if (width <= 0)
        width = ImGui::GetContentRegionAvail().x;
    ImGui::PushID(home ? "##tutorials-home" : "##tutorials-settings");
    for (int pass = 0; pass <= ui::kModuleCount; ++pass)
    {
        // Home first, then the module table order.
        const int module = pass == 0 ? ui::kModuleCount : pass - 1;
        if (!valid_module(module))
            continue;
        const ModuleSummary sum = summarize(module);
        if (!sum.total)
            continue;
        const char *key = rsr::universal_module_key(module);
        ImGui::PushID(module);
        const auto top = ImGui::GetCursorScreenPos();
        const float rowH = m.row_h;
        const bool expanded = open == module;
        if (ImGui::InvisibleButton("##row", {width, rowH}))
            open = expanded ? -2 : module;
        if (home)
            RSR_TUT_CONTROL_N("home.tutorials.module.", key);
        else
            RSR_TUT_CONTROL_N("settings.tutorials.module.", key);
        auto *draw = ImGui::GetWindowDrawList();
        if (ImGui::IsItemHovered() || expanded)
            draw->AddRectFilled(top, {top.x + width, top.y + rowH}, tk.hover, m.radius_s);
        const float icon = std::round(rowH * .6f), midY = top.y + rowH * .5f;
        float x = top.x + m.space_s;
        ui::draw_icon(draw, expanded ? ui::Icon::ChevronDown : ui::Icon::ChevronRight, {x + m.space_s, midY},
                      m.type_small, tk.dim);
        x += m.space_s * 2 + m.space_xs;
        if (module < ui::kModuleCount)
            ui::draw_module_icon(draw, ui::Module(module), {x + icon * .5f, midY}, icon,
                                 ui::module_color(ui::Module(module)));
        else
            ui::draw_icon(draw, ui::Icon::Home, {x + icon * .5f, midY}, icon, tk.accent);
        x += icon + m.space_s;
        draw->AddText({x, top.y + std::round((rowH - ImGui::GetTextLineHeight()) * .5f)}, tk.text, module_name(module));
        char state[64];
        if (sum.done >= sum.total)
            std::snprintf(state, sizeof state, "All %d finished", sum.total);
        else
            std::snprintf(state, sizeof state, "%d of %d finished", sum.done, sum.total);
        ui::push_font_small();
        const auto stateSize = ImGui::CalcTextSize(state);
        const float barW = std::round(120 * m.scale);
        draw->AddText({top.x + width - m.space_s - barW - m.space_m - stateSize.x,
                       top.y + std::round((rowH - stateSize.y) * .5f)},
                      tk.dim, state);
        ui::pop_font();
        const float barH = std::round(4 * m.scale);
        const ImVec2 bar{top.x + width - m.space_s - barW, std::round(midY - barH * .5f)};
        draw->AddRectFilled(bar, {bar.x + barW, bar.y + barH}, tk.line, barH * .5f);
        if (sum.done)
            draw->AddRectFilled(bar, {bar.x + barW * float(sum.done) / float(sum.total), bar.y + barH},
                                module_tint(module), barH * .5f);
        if (expanded)
        {
            const float indent = m.space_xl + m.space_m;
            ImGui::Indent(indent);
            ImGui::Dummy({0, m.space_xs});
            for (auto *t : ordered())
                if (listed_module(*t) == module)
                    tutorial_row(*t, width - indent - m.space_s);
            ImGui::Unindent(indent);
        }
        ImGui::PopID();
    }
    ImGui::PopID();
}

/* First visit: a small card that offers the module's tutorials. It runs nothing by itself. */
void draw_offer(int module)
{
    const auto &m = ui::met();
    const ModuleSummary sum = summarize(module);
    if (!sum.total)
    {
        offer() = -1;
        return;
    }
    auto *viewport = ImGui::GetMainViewport();
    bool start = false, later = false;
    {
        PaneStyle style(module);
        const ImRect work(viewport->WorkPos,
                          {viewport->WorkPos.x + viewport->WorkSize.x, viewport->WorkPos.y + viewport->WorkSize.y});
        ImGuiWindow *existing = ImGui::FindWindowByName("##module-tutorial-offer");
        const bool moving = existing && GImGui->MovingWindow == existing;
        auto &user = user_place();
        if (moving && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
            user.set = true;
        const bool resizing = edge_dragged(existing);
        if (moving || (resizing && user.set))
            user.pos = existing->Pos;
        ImGui::SetNextWindowViewport(viewport->ID);
        if (!moving && !resizing)
        {
            if (user.set && existing)
                ImGui::SetNextWindowPos(
                    {std::clamp(user.pos.x, work.Min.x, std::max(work.Min.x, work.Max.x - existing->Size.x)),
                     std::clamp(user.pos.y, work.Min.y, std::max(work.Min.y, work.Max.y - existing->Size.y))},
                    ImGuiCond_Always);
            else
                ImGui::SetNextWindowPos({work.Max.x - m.space_l, work.Max.y - m.space_l}, ImGuiCond_Always, {1, 1});
        }
        ImGui::SetNextWindowSize({std::round(432.f * m.scale), 0}, ImGuiCond_Always);
        if (ImGui::Begin("##module-tutorial-offer", nullptr, kPaneFlags))
        {
            auto *window = ImGui::GetCurrentWindow();
            if (ImGui::GetTopMostPopupModal() == nullptr)
            {
                ImGui::BringWindowToDisplayFront(window);
                join_open_popup(window);
            }
            char title[96];
            std::snprintf(title, sizeof title, "New to %s?", module_name(module));
            float headerBottom = 0;
            if (pane_header(window, module, title, nullptr, headerBottom))
                later = true;
            ImGui::Dummy({0, m.space_xs});
            char body[240];
            if (sum.total == 1)
                std::snprintf(body, sizeof body, "%s",
                              "A step by step tutorial shows you every part of it on example files. Nothing of "
                              "yours is changed.");
            else
                std::snprintf(body, sizeof body,
                              "%d step by step tutorials show you every part of it on example files. Nothing of "
                              "yours is changed.",
                              sum.total);
            wrap_at_spaces(body, ImGui::GetContentRegionAvail().x);
            ImGui::Dummy({0, m.space_s});
            const float w = button_width("Start tutorial");
            ImGui::SetCursorScreenPos({window->WorkRect.Max.x - w, ImGui::GetCursorScreenPos().y});
            if (ui::primary_button("Start tutorial", ui::Icon::None, {w, 0}))
                start = true;
            if (user.set && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !ImGui::IsAnyItemHovered() &&
                ImGui::IsWindowHovered() && ImGui::GetIO().MousePos.y < headerBottom)
                user.set = false;
        }
        ImGui::End();
    }
    if (start || later)
    {
        const char *key = rsr::universal_module_key(module);
        mutate([&](Store &s) {
            if (key && std::find(s.seen.begin(), s.seen.end(), key) == s.seen.end())
                s.seen.emplace_back(key);
        });
        offer() = -1;
        if (start)
            show(module);
    }
}

/* A tutorial waiting for this process (handed over by the other one, or named by a capture run). */
bool adopt(const std::string &pending)
{
    const auto at = pending.find('@');
    auto *t = find_tutorial(std::string_view(pending).substr(0, at));
    if (!t)
        return false;
    ensure_built(*t);
    const int step = at == std::string::npos ? 0 : std::atoi(pending.c_str() + at + 1);
    if (step < 0 || step >= int(t->steps.size()))
        return false;
    const auto &sd = t->steps[std::size_t(step)];
    const int want = module_of_key(sd.module ? sd.module : t->moduleKey);
    if (!module_showing(want) && capture_mode() != 2)
        return false;
    begin(t, step, false);
    return true;
}

/* Command search entries: every tutorial can be started again from there, and progress can be reset. */
void register_commands()
{
    for (auto *t : ordered())
    {
        ui::palette::Entry e;
        e.id = std::string("tutorial.") + t->id;
        e.label = std::string("Tutorial: ") + t->title;
        e.group = module_name(listed_module(*t));
        e.keywords = "tutorial tutorials learn guide help how to view again replay restart";
        e.kind = ui::palette::Kind::Command;
        e.icon = ui::Icon::Info;
        const char *id = t->id;
        e.run = [id] { start(id, true); };
        ui::palette::add(std::move(e));
    }
    ui::palette::Entry reset;
    reset.id = "tutorial.reset-all";
    reset.label = "Reset all tutorial progress";
    reset.group = "Tutorials";
    reset.keywords = "tutorial tutorials reset progress offer again first visit";
    reset.kind = ui::palette::Kind::Command;
    reset.icon = ui::Icon::Refresh;
    reset.run = [] { reset_all(); };
    ui::palette::add(std::move(reset));
}
} // namespace

// ====================================================================================================== public
namespace
{
// One scripted drag from `from` to `to` with the left button. The pointer is posted every frame so the real mouse
// cannot interfere. True when the button is up again.
bool capture_drag(CaptureScript &s)
{
    auto &io = ImGui::GetIO();
    constexpr int press = 3, travel = 18, release = press + travel + 4, end = release + 6;
    const int f = s.frame++;
    const float t = std::clamp(float(f - press) / float(travel), 0.f, 1.f);
    io.AddMousePosEvent(s.from.x + (s.to.x - s.from.x) * t, s.from.y + (s.to.y - s.from.y) * t);
    if (f == press)
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    if (f == release)
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    if (f < end)
        return false;
    s.frame = 0;
    return true;
}
} // namespace

/* Capture runs only, called before ImGui::NewFrame. RSR_GUI_CAPTURE_TUTORIAL_INPUT = move, resize, offscreen or next:
   the card is dragged by its header (move), then by its bottom right corner (resize), dropped far outside the window
   (offscreen), or dragged and resized and then Next is clicked (next). The events go through ImGui's input queue, so
   the card's real moving, resizing and clamping code runs. */
void capture_input()
{
    auto &s = capture_script();
    if (s.mode < 0)
    {
        wchar_t text[32]{};
        s.mode = 0;
        if (capture_mode() == 2 && rsr::env_setting_w(L"RSR_GUI_CAPTURE_TUTORIAL_INPUT", text, 32))
            s.mode = !std::wcscmp(text, L"move")        ? 1
                     : !std::wcscmp(text, L"resize")    ? 2
                     : !std::wcscmp(text, L"offscreen") ? 3
                     : !std::wcscmp(text, L"next")      ? 4
                                                        : 0;
    }
    if (!s.mode || s.done)
        return;
    const auto &r = run();
    ImGuiWindow *card = ImGui::FindWindowByName("##module-tutorial");
    const auto *viewport = ImGui::GetMainViewport();
    const ImVec2 workMin = viewport->WorkPos, workSize = viewport->WorkSize;
    const double now = ImGui::GetTime();
    switch (s.phase)
    {
    case 0: // a settled card
        if (!card || !r.active || r.preparing || now - r.stepStart < 1.5)
            return;
        s.from = {card->Pos.x + card->Size.x * .45f, card->Pos.y + ImGui::GetStyle().WindowPadding.y + ui::met().space_l};
        if (s.mode == 3)
            s.to = {workMin.x + workSize.x + card->Size.x, workMin.y + workSize.y + card->Size.y};
        else
            s.to = {workMin.x + workSize.x * .25f + (s.from.x - card->Pos.x),
                    workMin.y + workSize.y * .25f + (s.from.y - card->Pos.y)};
        s.frame = 0;
        s.phase = 1;
        return;
    case 1:
        if (capture_drag(s))
        {
            s.mark = now;
            s.phase = s.mode == 2 || s.mode == 4 ? 2 : 9;
        }
        return;
    case 2: // bottom right corner
        if (!card || now - s.mark < .3)
            return;
        s.from = {card->Pos.x + card->Size.x - 2, card->Pos.y + card->Size.y - 2};
        s.to = {s.from.x + workSize.x * .12f, s.from.y + workSize.y * .1f};
        s.frame = 0;
        s.phase = 3;
        return;
    case 3:
        if (capture_drag(s))
        {
            s.mark = now;
            s.phase = s.mode == 4 ? 4 : 9;
        }
        return;
    case 4: // a click on Next
        if (now - s.mark < .3)
            return;
        s.from = s.to = s.next.GetCenter();
        s.frame = 0;
        s.phase = 5;
        return;
    case 5:
        if (capture_drag(s))
        {
            s.mark = now;
            s.phase = 9;
        }
        return;
    default:
        if (now - s.mark > 1.5)
            s.done = true;
        return;
    }
}

bool capture_ready()
{
    if (capture_mode() != 2)
        return true;
    if (capture_script().mode > 0 && !capture_script().done)
        return false;
    const auto &r = run();
    if (!r.active)
        return ImGui::GetTime() > 4.0; // the named tutorial never started: let the capture show that
    return !r.preparing && ImGui::GetTime() - r.stepStart > 1.5;
}
void capture_run()
{
    store().capture = rsr::env_setting_w(L"RSR_GUI_CAPTURE_TUTORIAL", nullptr, 0) ? 2 : 1;
}

void frame(int module)
{
    auto &r = run();
    int &last = last_module();
    if (module != last)
    {
        static bool commands = false;
        if (!commands)
        {
            commands = true;
            register_commands();
        }
        last = module;
        offer() = -1;
        const int mode = capture_mode();
        if (valid_module(module) && mode != 1)
        {
            refresh();
            auto &s = store();
            static bool captureStarted = false;
            if (mode == 2 && !captureStarted)
            {
                captureStarted = true;
                wchar_t wide[256]{};
                rsr::env_setting_w(L"RSR_GUI_CAPTURE_TUTORIAL", wide, 256);
                std::string id;
                for (const wchar_t *c = wide; *c; ++c)
                    id += char(*c);
                adopt(id);
            }
            else if (!s.pending.empty() && !r.active)
            {
                const std::string pending = s.pending;
                if (adopt(pending))
                    mutate([](Store &st) { st.pending.clear(); });
            }
            else if (r.active && r.handedOver && s.pending.empty())
            {
                // The other process took the tutorial over while this one was hidden.
                const auto *step = current_step();
                if (!step || !module_showing(step_module(*step)))
                    end_run(false);
            }
            if (mode == 0 && !r.active && s.enabled && !seen(module))
                offer() = module;
        }
    }
    if (!r.active)
    {
        if (offer() >= 0 && offer() == module)
            draw_offer(module);
        return;
    }
    update(module);
    if (!r.active)
        return;

    Spot spot;
    collect_spot(spot);
    const auto *tutorial = current_tutorial();
    ImGuiWindow *dimWindow = nullptr, *paneWindow = nullptr;
    draw_spotlight(spot, listed_module(*tutorial), dimWindow);
    const PaneAction action = draw_pane(spot, paneWindow);
    order_windows(dimWindow, paneWindow);

    switch (action)
    {
    case PaneBack:
        stop_script();
        go(-1);
        break;
    case PaneNext:
        stop_script();
        go(1);
        break;
    case PaneExit:
        stop();
        break;
    case PaneRestart:
    case PaneRetry:
        start(tutorial->id, true);
        break;
    case PaneDoIt:
        start_script();
        break;
    case PaneOpenModule:
        r.moduleAsked = false;
        break;
    case PaneShowMe:
        reopen();
        break;
    case PaneNextTutorial:
        if (auto *next = next_unfinished(tutorial))
            begin(next, progress_of(*next).step, false);
        break;
    default:
        break;
    }
}

void show(int module)
{
    if (!valid_module(module))
        return;
    refresh();
    if (auto *t = current_tutorial(); t && listed_module(*t) == module)
        return;
    const ModuleSummary sum = summarize(module);
    if (sum.next)
        begin(sum.next, progress_of(*sum.next).step, false);
    else if (sum.first)
        begin(sum.first, 0, true);
}

void start(const char *tutorial_id, bool restart)
{
    if (!tutorial_id)
        return;
    refresh();
    auto *t = find_tutorial(tutorial_id);
    if (!t)
        return;
    const Progress p = progress_of(*t);
    begin(t, restart || p.done ? 0 : p.step, restart);
}

void stop()
{
    end_run(true);
}

bool running()
{
    return run().active;
}

void reset_all()
{
    stop();
    mutate([](Store &s) {
        s.seen.clear();
        s.progress.clear();
        s.pending.clear();
        s.enabled = true;
    });
    last_module() = -2; // the module on screen offers its tutorials again
}

bool enabled()
{
    return store().enabled;
}

void menu_items(int module)
{
    // Every tutorial can be started, continued or run again from here, whatever its state.
    const auto rows = [](int of) {
        bool any = false;
        for (auto *t : ordered())
            if (listed_module(*t) == of)
            {
                any = true;
                const Progress p = progress_of(*t);
                if (ImGui::MenuItem(t->title, p.done ? "Run again" : p.step > 0 ? "Continue" : nullptr))
                    begin(t, p.done ? 0 : p.step, p.done);
            }
        if (!any)
            ImGui::MenuItem("None written yet", nullptr, false, false);
    };
    if (valid_module(module))
    {
        char label[96];
        std::snprintf(label, sizeof label, "%s tutorials", module_name(module));
        if (ImGui::BeginMenu(label))
        {
            refresh();
            rows(module);
            ImGui::EndMenu();
        }
    }
    if (ImGui::BeginMenu("All tutorials"))
    {
        refresh();
        for (int pass = 0; pass <= ui::kModuleCount; ++pass)
        {
            const int of = pass == 0 ? ui::kModuleCount : pass - 1; // Home first, then the module table order
            if (!valid_module(of) || !summarize(of).total)
                continue;
            if (ImGui::BeginMenu(module_name(of)))
            {
                rows(of);
                ImGui::EndMenu();
            }
        }
        ImGui::EndMenu();
    }
    if (running() && ImGui::MenuItem("Skip tutorial"))
        stop();
    if (ImGui::MenuItem("Reset all tutorial progress"))
        reset_all();
}

bool start_button(int module)
{
    if (!valid_module(module))
        return false;
    ImGui::PushID("##tutorial-start");
    const bool clicked = ui::secondary_button("Tutorials", ui::Icon::Info);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Step by step tutorials for %s. Each one can be run again at any time.", module_name(module));
    RSR_TUT_TARGET("shell.tutorial_button");
    if (clicked)
    {
        refresh();
        ImGui::OpenPopup("##tutorial-list");
    }
    module_popup(module);
    ImGui::PopID();
    return clicked;
}

void draw_home_list(float width)
{
    module_list(true, width);
}

void draw_settings()
{
    auto &s = store();
    refresh();
    bool on = s.enabled;
    if (ImGui::Checkbox("Offer a tutorial the first time each module opens", &on))
        mutate([on](Store &st) { st.enabled = on; });
    RSR_TUT_TARGET("settings.tutorials.offer");
    int total = 0, done = 0;
    for (auto *t : ordered())
    {
        ++total;
        done += progress_of(*t).done ? 1 : 0;
    }
    if (ui::secondary_button("Reset all tutorial progress", ui::Icon::Refresh))
        reset_all();
    RSR_TUT_TARGET("settings.tutorials.reset");
    ImGui::SameLine(0, ui::met().space_m);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%d of %d tutorials finished", done, total);
    ImGui::Dummy({0, ui::met().space_s});
    // Every tutorial of every module, to start, continue or run again.
    module_list(false, 0);
}

// ====================================================================================================== self-test
namespace
{
const char *kind_name(IdKind kind)
{
    switch (kind)
    {
    case IdKind::Target:
        return "target";
    case IdKind::Control:
        return "control";
    case IdKind::Bool:
        return "bool";
    case IdKind::Int:
        return "int";
    case IdKind::Float:
        return "float";
    case IdKind::Text:
        return "text";
    case IdKind::State:
        return "state";
    case IdKind::Event:
        return "event";
    case IdKind::Request:
        return "request";
    }
    return "";
}
/* Kinds an id is declared with: exact literals first, else the longest matching row family. */
unsigned kinds_of(const char *id, bool &family)
{
    unsigned exact = 0, byFamily = 0;
    std::size_t longest = 0;
    const std::string_view text(id);
    for (const auto &d : decls())
    {
        if (!d.family)
        {
            if (text == d.id)
                exact |= 1u << unsigned(d.kind);
            continue;
        }
        const std::size_t n = std::strlen(d.id);
        if (n && text.size() > n && text.compare(0, n, d.id) == 0)
        {
            if (n > longest)
            {
                longest = n;
                byFamily = 0;
            }
            if (n == longest)
                byFamily |= 1u << unsigned(d.kind);
        }
    }
    family = exact == 0 && byFamily != 0;
    return exact ? exact : byFamily;
}
constexpr unsigned bit(IdKind k)
{
    return 1u << unsigned(k);
}
constexpr unsigned kItemKinds = bit(IdKind::Target) | bit(IdKind::Control) | bit(IdKind::Bool) | bit(IdKind::Int) |
                                bit(IdKind::Float) | bit(IdKind::Text);
constexpr unsigned kStateKinds = bit(IdKind::State) | bit(IdKind::Event);

struct Checker
{
    int failures = 0, dynamic = 0;
    void fail(const char *where, const std::string &what)
    {
        ++failures;
        std::printf("FAIL %s: %s\n", where, what.c_str());
    }
    void id(const char *where, const char *use, const char *value, unsigned allowed, const char *expected)
    {
        if (!value || !*value)
        {
            fail(where, std::string(use) + " has an empty id");
            return;
        }
        constexpr std::string_view builtin = "shell.module.";
        if ((allowed & kStateKinds) && std::string_view(value).substr(0, builtin.size()) == builtin)
        {
            if (module_of_key(value + builtin.size()) < 0)
                fail(where, std::string(use) + " names an unknown module: " + value);
            return;
        }
        bool family = false;
        const unsigned kinds = kinds_of(value, family);
        if (!kinds)
            fail(where, std::string(use) + " uses id \"" + value + "\" that no compiled RSR_TUT macro declares");
        else if (!(kinds & allowed))
            fail(where, std::string(use) + " uses id \"" + value + "\" of the wrong kind, it needs " + expected);
        else if (family)
            ++dynamic;
    }
    void text(const char *where, const char *use, const char *value)
    {
        if (!value)
            return;
        const std::string_view v(value);
        const auto has = [&](const char *needle) { return v.find(needle) != std::string_view::npos; };
        if (has("\xC2\xB7") || has("\xE2\x80\xA2") || has("\xE2\x80\x94") || has(" | "))
            fail(where, std::string(use) + " contains a separator character");
        if (has("TF2"))
            fail(where, std::string(use) + " says TF2, write TF|2");
    }
};

void check_steps(Checker &c, TutorialData &t, const char *where)
{
    ensure_built(t);
    if (t.steps.empty())
        c.fail(where, "has no steps");
    c.text(where, "title", t.title);
    c.text(where, "summary", t.summary);
    if (t.unsaved)
        c.id(where, "unsaved", t.unsaved, kStateKinds, "a state");
    for (const char *folder : t.examples)
        if (!simple_folder(folder))
            c.fail(where, std::string("example folder name is not valid: ") + (folder ? folder : ""));
    int index = 0;
    for (const auto &s : t.steps)
    {
        char at[400];
        std::snprintf(at, sizeof at, "%s step %d", where, ++index);
        if (!*s.title || !*s.body)
            c.fail(at, "needs a title and a body");
        c.text(at, "title", s.title);
        c.text(at, "body", s.body);
        c.text(at, "action", s.action);
        c.text(at, "missing", s.missing);
        if (s.target)
        {
            c.id(at, "target", s.target, kItemKinds, "a target or control");
            if (!s.missing)
                c.fail(at, "has a target but no missing() text");
        }
        for (const char *f : s.focus)
            c.id(at, "focus", f, kItemKinds, "a target or control");
        if (s.module && module_of_key(s.module) < 0)
            c.fail(at, std::string("module() names an unknown module: ") + s.module);
        if (s.advance == Advance::State)
            c.id(at, "on_state", s.advanceId, kStateKinds, "a state or event");
        else if (s.advance != Advance::Next)
        {
            const char *watched = s.advanceId ? s.advanceId : s.target;
            if (!watched)
                c.fail(at, "on_click or on_edit needs a target or an id");
            else
                c.id(at, "on_click or on_edit", watched, kItemKinds, "a target or control");
        }
        for (const auto &need : s.needs)
        {
            c.id(at, "need", need.id, kStateKinds, "a state or event");
            c.text(at, "need text", need.argument);
            if (need.id && !find_lesson(need.id) && !need.argument)
                c.fail(at, std::string("need \"") + need.id + "\" has no lesson and no text");
        }
        for (const auto &o : s.opens)
            c.id(at, "open", o.id, bit(IdKind::Request), "a request");
        for (const auto &line : s.script)
            switch (line.op)
            {
            case Op::Press:
                c.id(at, "press", line.id, bit(IdKind::Control), "a RSR_TUT_CONTROL (targets are never pressed)");
                break;
            case Op::Context:
                c.id(at, "context", line.id, bit(IdKind::Control), "a RSR_TUT_CONTROL");
                break;
            case Op::Type:
                c.id(at, "type", line.id, bit(IdKind::Text), "a RSR_TUT_TEXT or RSR_TUT_STRING");
                break;
            case Op::SetBool:
                c.id(at, "set_bool", line.id, bit(IdKind::Bool), "a RSR_TUT_BOOL");
                break;
            case Op::SetInt:
                c.id(at, "set_int", line.id, bit(IdKind::Int), "a RSR_TUT_INT");
                break;
            case Op::SetFloat:
                c.id(at, "set_float", line.id, bit(IdKind::Float), "a RSR_TUT_FLOAT");
                break;
            case Op::Request:
                c.id(at, "request", line.id, bit(IdKind::Request), "a request");
                break;
            case Op::WaitState:
                c.id(at, "wait_state", line.id, kStateKinds, "a state or event");
                break;
            case Op::Wait:
                break;
            }
        if (s.demo && s.script.empty())
            c.fail(at, "demo() needs a script");
    }
}
} // namespace

int self_test(bool list)
{
    Checker c;
    // One id, one kind: a literal declared as 2 kinds would let a step press something meant as highlight only.
    {
        std::map<std::string, unsigned> kinds;
        for (const auto &d : decls())
            kinds[std::string(d.id) + (d.family ? "<row>" : "")] |= 1u << unsigned(d.kind);
        for (const auto &[id, mask] : kinds)
            if (mask & (mask - 1))
                c.fail("ids", "\"" + id + "\" is declared with more than one kind");
        if (list)
        {
            std::vector<std::string> lines;
            for (const auto &d : decls())
                lines.push_back(std::string(kind_name(d.kind)) + " " + d.id + (d.family ? "<row>" : ""));
            std::sort(lines.begin(), lines.end());
            lines.erase(std::unique(lines.begin(), lines.end()), lines.end());
            for (const auto &l : lines)
                std::printf("id %s\n", l.c_str());
        }
    }
    std::map<std::string, int> seenIds;
    std::vector<int> perModule(std::size_t(ui::kModuleCount) + 1, 0), stepsPerModule(perModule.size(), 0);
    int steps = 0;
    for (auto *t : ordered())
    {
        const std::string where = std::string("tutorial ") + t->id;
        const int before = c.failures;
        if (++seenIds[t->id] > 1)
            c.fail(where.c_str(), "id is used by more than one tutorial");
        const int module = listed_module(*t);
        check_steps(c, *t, where.c_str());
        if (!valid_module(module))
            c.fail(where.c_str(), std::string("unknown module key: ") + t->moduleKey);
        else
        {
            ++perModule[std::size_t(module)];
            stepsPerModule[std::size_t(module)] += int(t->steps.size());
        }
        steps += int(t->steps.size());
        if (c.failures == before)
            std::printf("PASS %s (%s, %d steps)\n", where.c_str(), t->moduleKey, int(t->steps.size()));
    }
    for (auto &lesson : lessons())
    {
        const std::string where = std::string("lesson ") + lesson.id;
        const int before = c.failures;
        c.id(where.c_str(), "lesson state", lesson.id, kStateKinds, "a state or event");
        check_steps(c, lesson, where.c_str());
        if (c.failures == before)
            std::printf("PASS %s (%d steps)\n", where.c_str(), int(lesson.steps.size()));
    }
    for (int pass = 0; pass <= ui::kModuleCount; ++pass)
    {
        const int module = pass == 0 ? ui::kModuleCount : pass - 1;
        if (!valid_module(module))
            continue;
        if (!perModule[std::size_t(module)])
            c.fail("modules", std::string("no tutorial for ") + module_name(module));
        else
            std::printf("module %s: %d tutorials, %d steps\n", module_name(module), perModule[std::size_t(module)],
                        stepsPerModule[std::size_t(module)]);
    }

    // Example files: every folder a tutorial uses must build with RUT code alone, in a scratch workspace.
    {
        std::vector<std::string> folders;
        for (auto &t : tutorials())
            for (const char *f : t.examples)
                if (f && std::find(folders.begin(), folders.end(), f) == folders.end())
                    folders.emplace_back(f);
        for (const auto &e : example_decls())
        {
            const std::string_view rel(e.relative);
            const auto slash = rel.find('/');
            const std::string folder(rel.substr(0, slash));
            if (slash == std::string_view::npos || std::find(folders.begin(), folders.end(), folder) == folders.end())
                c.fail("examples", std::string("maker for \"") + e.relative + "\" is in no folder a tutorial uses");
        }
        wchar_t temp[MAX_PATH + 1]{};
        GetTempPathW(MAX_PATH, temp);
        const fs::path scratch = fs::path(temp) / ("rut-tutorial-selftest-" + std::to_string(GetCurrentProcessId()));
        workspace_override() = scratch;
        for (const auto &folder : folders)
        {
            std::string errors;
            rebuild_folder(folder.c_str(), errors);
            std::error_code ec;
            std::size_t files = 0;
            if (fs::is_directory(scratch / folder, ec))
                for (const auto &entry : fs::recursive_directory_iterator(scratch / folder, ec))
                    files += entry.is_regular_file(ec) ? 1 : 0;
            if (!errors.empty())
            {
                std::size_t start = 0;
                while (start < errors.size())
                {
                    const auto end = errors.find('\n', start);
                    c.fail("examples", errors.substr(start, end == std::string::npos ? end : end - start));
                    start = end == std::string::npos ? errors.size() : end + 1;
                }
            }
            else if (!files)
                c.fail("examples", "folder \"" + folder + "\" has no example files");
            else
                std::printf("PASS examples %s (%zu files)\n", folder.c_str(), files);
        }
        std::error_code ec;
        fs::remove_all(scratch, ec);
        workspace_override().clear();
    }
    if (list)
        for (auto *t : ordered())
            std::printf("tutorial %s module=%s steps=%d title=%s\n", t->id, t->moduleKey, int(t->steps.size()),
                        t->title);
    std::printf("%s tutorial-self-test: %d tutorials, %d steps, %d lessons, %d declared ids, %d step ids resolved by "
                "row family at run time, %d failures\n",
                c.failures ? "FAIL" : "PASS", int(tutorials().size()), steps, int(lessons().size()),
                int(decls().size()), c.dynamic, c.failures);
    return c.failures ? 1 : 0;
}
} // namespace rsr::ui::tutorial
