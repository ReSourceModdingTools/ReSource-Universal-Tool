#pragma once
// Interactive tutorials for every module in the shell module table (ui::Module, plus Home as ui::kModuleCount).
// Contract for module code and tutorial content: research/tutorials/API.md.
//
// Module code declares what a tutorial may point at or drive with the RSR_TUT_* macros, at the place the widget is
// drawn. Ids are stable strings; there are no screen coordinates anywhere. Each macro also registers its id at program
// start (a template static), so `resource_universal.exe tutorial-self-test` can prove every id a step uses exists in
// compiled code, without drawing anything.
//
// Cost while no tutorial runs: every macro is one test of a global bool; nothing is drawn, allocated, read or blurred.
// State lives in universal-settings.json under "tutorials"; every write merges into the file so the host and the
// ReBuild process never drop each other's entries.
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

struct ImVec2;

namespace rsr::ui::tutorial
{
// ---------------------------------------------------------------------------------------------------- shell entry points
// Once per frame after all module UI. module: ui::Module id, or ui::kModuleCount for Home; negative = none.
void frame(int module);
// Help menu items: start the tutorial of module, and reset all progress.
void menu_items(int module);
// Settings controls: first-visit switch, reset.
void draw_settings();
// Starts (or resumes) the first unfinished tutorial of module, regardless of the first-visit switch.
void show(int module);
// Starts one tutorial by id; restart begins at step 1 and resets its example files.
void start(const char *tutorial_id, bool restart = false);
// Ends the running tutorial, keeps its progress and restores every value and layout change it made.
void stop();
bool running();
// True while the mouse is over the tutorial pane. A module that closes a drawer or popup of its own on "a click
// outside" excludes this, so using the pane does not close what the step is teaching.
bool pointer_on_pane();
// Clears all progress (tutorials offer themselves again on the next visit) and turns the first-visit offer on.
void reset_all();
bool enabled();
// Compact "Tutorial" button for a module header; starts or resumes that module's tutorials. True when clicked.
bool start_button(int module);
// Home: every tutorial grouped by module, with progress and Start, Continue or Restart.
void draw_home_list(float width = 0); // 0: the width left in the current window
// --ui-capture runs: nothing shows and nothing is written, unless RSR_GUI_CAPTURE_TUTORIAL names a tutorial id
// (optionally "id@step"), which then runs that tutorial at that step for the capture.
void capture_run();
// Capture runs: false while a tutorial card is still preparing its examples or travelling to its step.
bool capture_ready();
// Capture runs: scripted mouse input on the tutorial card (RSR_GUI_CAPTURE_TUTORIAL_INPUT). Call before ImGui::NewFrame.
void capture_input();
// CLI `tutorial-self-test [--list]`: 0 when every tutorial passes (ids declared by compiled code with the right kind,
// text rules, example files build). Prints one PASS or FAIL line per check.
int self_test(bool list);

// ---------------------------------------------------------------------------------------------------- example workspace
// Tutorials never touch game assets or the user's files. They work on example files made by RUT itself, inside
// <RUT root>/tutorial-workspace/<folder>. A folder is wiped and rebuilt when a tutorial that uses it starts or restarts:
// shipped sources are copied from <RUT root>/tutorials/examples/<folder>, then every RSR_TUTORIAL_EXAMPLE maker whose
// path starts with "<folder>/" runs.
std::filesystem::path workspace();
// Full path of one example file ("research/example.rpak"). It exists once a tutorial using its folder has started.
std::filesystem::path example(const char *relative);
// True when path lies inside the tutorial workspace. Modules use it to tell tutorial documents from user work.
bool in_workspace(const std::filesystem::path &path);
// Writes one example file with RUT code. Runs on a worker thread; must write only `out`; false plus a plain reason
// when it cannot (for example "needs a game install", which the step then tells the user).
using ExampleMaker = bool (*)(const std::filesystem::path &out, std::string &error);

// ---------------------------------------------------------------------------------------------------- id registry
enum class IdKind : std::uint8_t
{
    Target,  // highlight only; the tutorial watches clicks and edits on it but never operates it
    Control, // the tutorial may press it itself (must be safe: opens, selects, switches, never writes files)
    Bool,    // control bound to a bool the tutorial may set and later restore
    Int,     // control bound to an int (combo index, mode, count)
    Float,   // control bound to a float (slider, drag)
    Text,    // control bound to a text buffer or std::string
    State,   // real state reported each frame
    Event,   // something that happened once
    Request  // the tutorial asks module code to do something through its own functions
};

extern bool g_live; // true only while a tutorial runs; the one test every macro makes when tutorials are off

// Somebody else who wants to know where the marked controls are (the GUI driver). The marks reach it with or without a
// tutorial; nothing a module does depends on it.
struct Observer
{
    void (*item)(const char *id);                                        // the last item carries this id
    void (*rect)(const char *id, const ImVec2 &min, const ImVec2 &max);  // a region of the current window
    void (*value)(const char *id, IdKind kind, const void *value);       // bool, int, float or const char
    void (*state)(const char *id, bool value);
};
extern const Observer *g_observer;

namespace detail
{
template <std::size_t N> struct Lit
{
    char s[N]{};
    constexpr Lit(const char (&a)[N])
    {
        for (std::size_t i = 0; i < N; ++i)
            s[i] = a[i];
    }
};
int declare(const char *id, IdKind kind, bool family) noexcept;
/* One instantiation per (id, kind) used anywhere in compiled code; its static registers the id before main. */
template <Lit Id, IdKind Kind, bool Family> struct Declared
{
    static inline const int token = declare(Id.s, Kind, Family);
    static const char *text() noexcept
    {
        (void)&token;
        return Id.s;
    }
};
void mark_item(const char *id, IdKind kind) noexcept;
void mark_item_n(const char *prefix, const char *suffix, IdKind kind) noexcept;
void mark_rect(const char *id, const ImVec2 &min, const ImVec2 &max) noexcept;
void mark_rect_n(const char *prefix, const char *suffix, const ImVec2 &min, const ImVec2 &max) noexcept;
void mark_window(const char *id) noexcept;
// A control drawn as several items (shared kit widgets): its whole region, and whether the user changed it now.
void mark_group(const char *prefix, const char *suffix, const ImVec2 &min, const ImVec2 &max, bool edited) noexcept;
bool bind_bool(const char *id, bool *value) noexcept;
bool bind_int(const char *id, int *value) noexcept;
bool bind_float(const char *id, float *value) noexcept;
bool bind_text(const char *id, char *buffer, std::size_t capacity) noexcept;
bool bind_string(const char *id, std::string *value) noexcept;
void report_state(const char *id, bool value) noexcept;
void report_event(const char *id) noexcept;
const char *take_request(const char *id) noexcept;
const char *joined(const char *prefix, const char *suffix) noexcept; // one id text, valid until the next call
inline const char *suffix_text(const char *s) noexcept
{
    return s ? s : "";
}
inline const char *suffix_text(const std::string &s) noexcept
{
    return s.c_str();
}
} // namespace detail

/* Module code that handles a request and changes layout or a field registers how to put it back. Runs on the UI
   thread when the tutorial ends (finished, exited or the app closes), newest first. Only the first closure per
   request id in a run is kept, so the original state is what returns. */
void on_exit(std::function<void()> restore);
} // namespace rsr::ui::tutorial

#define RSR_TUT_ID_(id, kind) (::rsr::ui::tutorial::detail::Declared<id, ::rsr::ui::tutorial::IdKind::kind, false>::text())
#define RSR_TUT_FAMILY_(prefix, kind)                                                                                  \
    (::rsr::ui::tutorial::detail::Declared<prefix, ::rsr::ui::tutorial::IdKind::kind, true>::text())
#define RSR_TUT_LIVE_ (::rsr::ui::tutorial::g_live || ::rsr::ui::tutorial::g_observer)

// ---- things a step can highlight. Place the macro directly after the widget (it reads the last ImGui item).
// Highlight only. Use for anything that writes, exports, deletes, builds or installs: the user clicks those.
#define RSR_TUT_TARGET(id)                                                                                             \
    (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::mark_item(RSR_TUT_ID_(id, Target), ::rsr::ui::tutorial::IdKind::Target) \
                   : (void)RSR_TUT_ID_(id, Target))
// One id per row of a list, tree, ribbon or tab strip: id is prefix + suffix ("shell.ribbon." + module key).
#define RSR_TUT_TARGET_N(prefix, suffix)                                                                               \
    (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::mark_item_n(RSR_TUT_FAMILY_(prefix, Target),                          \
                                                              ::rsr::ui::tutorial::detail::suffix_text(suffix),         \
                                                              ::rsr::ui::tutorial::IdKind::Target)                      \
                   : (void)RSR_TUT_FAMILY_(prefix, Target))
// A region (panel, viewport, group): screen rectangle taken from layout at draw time, inside the current window.
#define RSR_TUT_TARGET_RECT(id, min, max)                                                                              \
    (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::mark_rect(RSR_TUT_ID_(id, Target), (min), (max))                       \
                   : (void)RSR_TUT_ID_(id, Target))
// One region per row (a row drawn as a group of several items).
#define RSR_TUT_TARGET_RECT_N(prefix, suffix, min, max)                                                                \
    (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::mark_rect_n(RSR_TUT_FAMILY_(prefix, Target),                          \
                                                              ::rsr::ui::tutorial::detail::suffix_text(suffix), (min),  \
                                                              (max))                                                    \
                   : (void)RSR_TUT_FAMILY_(prefix, Target))
// The whole current window (between Begin and End).
#define RSR_TUT_TARGET_WINDOW(id)                                                                                      \
    (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::mark_window(RSR_TUT_ID_(id, Target)) : (void)RSR_TUT_ID_(id, Target))

// ---- things a step can also operate ("Do it for me" and demonstrations).
// Safe to press: menus, tabs, tree nodes, navigation and view buttons, list rows. Pressed through ImGui activation.
#define RSR_TUT_CONTROL(id)                                                                                            \
    (RSR_TUT_LIVE_                                                                                                      \
         ? ::rsr::ui::tutorial::detail::mark_item(RSR_TUT_ID_(id, Control), ::rsr::ui::tutorial::IdKind::Control)       \
         : (void)RSR_TUT_ID_(id, Control))
#define RSR_TUT_CONTROL_N(prefix, suffix)                                                                              \
    (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::mark_item_n(RSR_TUT_FAMILY_(prefix, Control),                         \
                                                              ::rsr::ui::tutorial::detail::suffix_text(suffix),         \
                                                              ::rsr::ui::tutorial::IdKind::Control)                     \
                   : (void)RSR_TUT_FAMILY_(prefix, Control))
// Value controls: the last item edits *ptr. The result is true on a frame the tutorial wrote the value (also when it
// restores it on exit); OR it into the widget's own "changed" result so the same handling code runs.
#define RSR_TUT_BOOL(id, ptr) (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::bind_bool(RSR_TUT_ID_(id, Bool), (ptr)) : ((void)RSR_TUT_ID_(id, Bool), false))
#define RSR_TUT_INT(id, ptr) (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::bind_int(RSR_TUT_ID_(id, Int), (ptr)) : ((void)RSR_TUT_ID_(id, Int), false))
#define RSR_TUT_FLOAT(id, ptr) (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::bind_float(RSR_TUT_ID_(id, Float), (ptr)) : ((void)RSR_TUT_ID_(id, Float), false))
#define RSR_TUT_TEXT(id, buffer, capacity) (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::bind_text(RSR_TUT_ID_(id, Text), (buffer), (capacity)) : ((void)RSR_TUT_ID_(id, Text), false))
#define RSR_TUT_STRING(id, ptr) (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::bind_string(RSR_TUT_ID_(id, Text), (ptr)) : ((void)RSR_TUT_ID_(id, Text), false))
// The same for one control per row or per caller: the id is prefix + suffix (the shared kit widgets use these).
#define RSR_TUT_JOIN_(prefix, kind, suffix)                                                                            \
    ::rsr::ui::tutorial::detail::joined(RSR_TUT_FAMILY_(prefix, kind), ::rsr::ui::tutorial::detail::suffix_text(suffix))
#define RSR_TUT_BOOL_N(prefix, suffix, ptr) (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::bind_bool(RSR_TUT_JOIN_(prefix, Bool, suffix), (ptr)) : ((void)RSR_TUT_FAMILY_(prefix, Bool), false))
#define RSR_TUT_INT_N(prefix, suffix, ptr) (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::bind_int(RSR_TUT_JOIN_(prefix, Int, suffix), (ptr)) : ((void)RSR_TUT_FAMILY_(prefix, Int), false))
#define RSR_TUT_FLOAT_N(prefix, suffix, ptr) (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::bind_float(RSR_TUT_JOIN_(prefix, Float, suffix), (ptr)) : ((void)RSR_TUT_FAMILY_(prefix, Float), false))
#define RSR_TUT_TEXT_N(prefix, suffix, buffer, capacity) (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::bind_text(RSR_TUT_JOIN_(prefix, Text, suffix), (buffer), (capacity)) : ((void)RSR_TUT_FAMILY_(prefix, Text), false))
#define RSR_TUT_STRING_N(prefix, suffix, ptr) (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::bind_string(RSR_TUT_JOIN_(prefix, Text, suffix), (ptr)) : ((void)RSR_TUT_FAMILY_(prefix, Text), false))

// ---- what the tutorial observes and asks for. UI thread only.
// Real state, reported every frame the module draws; expr is evaluated only while a tutorial runs.
#define RSR_TUT_STATE(id, expr)                                                                                        \
    (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::report_state(RSR_TUT_ID_(id, State), bool(expr))                       \
                   : (void)RSR_TUT_ID_(id, State))
// Something that just happened (a file finished loading, an export completed).
#define RSR_TUT_EVENT(id)                                                                                              \
    (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::report_event(RSR_TUT_ID_(id, Event)) : (void)RSR_TUT_ID_(id, Event))
// Non-null exactly once when a step asks for this id; the value is the step's argument ("" when none). The module
// then does it with its own functions (open a panel, select a tab or an object, load an example file).
#define RSR_TUT_REQUEST(id)                                                                                            \
    (RSR_TUT_LIVE_ ? ::rsr::ui::tutorial::detail::take_request(RSR_TUT_ID_(id, Request))                                 \
                   : ((void)RSR_TUT_ID_(id, Request), static_cast<const char *>(nullptr)))
#define RSR_TUT_DO(id) (RSR_TUT_REQUEST(id) != nullptr)

// ====================================================================================================== tutorial content
namespace rsr::ui::tutorial
{
struct StepData;
struct TutorialData;

/* One step. Every method takes string literals (kept by pointer) and returns the step for chaining. */
class Step
{
  public:
    explicit Step(StepData *data) : d_(data) {}

    // ---- what is shown
    Step &target(const char *id);    // highlighted; the pane sits beside it and never covers it
    Step &focus(const char *id);     // further regions kept sharp (any number); everything else is blurred and dimmed
    Step &action(const char *text);  // the one thing to do now, shown emphasised ("Click File.")
    Step &missing(const char *text); // plain words for where the target is when it is not on screen
    Step &path(const char *example); // shows the full path of an example file with a Copy button
    Step &module(const char *key);   // this step happens in another module (the tutorial opens it)
    Step &sharp();                   // no blur for this step (dim only), for steps where the whole window matters

    // ---- when it advances (default: the Next button). The pane always also has Back, Skip step, Exit and Restart.
    Step &on_click(const char *id = nullptr); // the target (or id) was clicked or activated by the user
    Step &on_edit(const char *id = nullptr);  // the target (or id) had its value edited
    Step &on_state(const char *id);           // a RSR_TUT_STATE id is true, or a RSR_TUT_EVENT id fired

    // ---- prerequisite: when state is false the lesson registered for it (RSR_TUTORIAL_LESSON) runs first;
    // without a lesson, text is shown as a plain message. Several need() calls are all checked, in call order.
    Step &need(const char *state, const char *text);

    // ---- brought on screen automatically when the step becomes current (panel, tab, tree branch, selection).
    // Several open() calls run in call order, each after the one before was taken. They run again whenever the
    // target leaves the screen (a drawer or popup closed by a click elsewhere comes back).
    Step &open(const char *request, const char *argument = "");

    // ---- script, run in order by "Do it for me", or by the tutorial itself for a demo() step
    Step &press(const char *control);                   // RSR_TUT_CONTROL only
    Step &context(const char *control);                 // opens its right-click menu (BeginPopupContextItem default id)
    Step &type(const char *text_id, const char *text);  // typed visibly, character by character
    Step &set_bool(const char *id, bool value);
    Step &set_int(const char *id, int value);
    Step &set_float(const char *id, float value);       // moves there smoothly
    Step &request(const char *request, const char *argument = "");
    Step &wait(float seconds);
    Step &wait_state(const char *state);
    Step &demo(); // the tutorial performs the script itself while the user watches

  private:
    StepData *d_;
};

class Tutorial
{
  public:
    explicit Tutorial(TutorialData *data) : d_(data) {}
    Step step(const char *title, const char *body);
    // Example folder under the tutorial workspace this tutorial works in (any number).
    Tutorial &examples(const char *folder);
    // State id that is true while the module holds unsaved user work outside the workspace. While true the tutorial
    // changes nothing by itself and tells the user to save first.
    Tutorial &unsaved(const char *state);

  private:
    TutorialData *d_;
};

using Builder = void (*)(Tutorial &);
namespace detail
{
int register_tutorial(const char *id, const char *module_key, const char *title, const char *summary, Builder build,
                      const char *file) noexcept;
int register_lesson(const char *state, const char *title, Builder build) noexcept;
int register_example(const char *relative, ExampleMaker make) noexcept;
} // namespace detail
} // namespace rsr::ui::tutorial

#define RSR_TUT_CAT2_(a, b) a##b
#define RSR_TUT_CAT_(a, b) RSR_TUT_CAT2_(a, b)

// RSR_TUTORIAL("research.basics", "research", "ReSearch basics", "Open a package, look at an asset, export it.")
// {
//     t.examples("research");
//     t.step("Title", "Body.").target("research.menu.file").on_click().press("research.menu.file");
// }
// Tutorials of one module run in the order they appear in the file.
#define RSR_TUTORIAL(id, module_key, title, summary)                                                                   \
    static void RSR_TUT_CAT_(rsr_tut_build_, __LINE__)(::rsr::ui::tutorial::Tutorial &t);                               \
    static const int RSR_TUT_CAT_(rsr_tut_reg_, __LINE__) = ::rsr::ui::tutorial::detail::register_tutorial(             \
        id, module_key, title, summary, &RSR_TUT_CAT_(rsr_tut_build_, __LINE__), __FILE__);                             \
    static void RSR_TUT_CAT_(rsr_tut_build_, __LINE__)([[maybe_unused]] ::rsr::ui::tutorial::Tutorial &t)

// Steps that teach how to make `state` true (how to load a file, open a project). Any step with need(state, ...) runs
// them first when the state is false.
#define RSR_TUTORIAL_LESSON(state, title)                                                                              \
    static void RSR_TUT_CAT_(rsr_tut_build_, __LINE__)(::rsr::ui::tutorial::Tutorial &t);                               \
    static const int RSR_TUT_CAT_(rsr_tut_reg_, __LINE__) =                                                             \
        ::rsr::ui::tutorial::detail::register_lesson(state, title, &RSR_TUT_CAT_(rsr_tut_build_, __LINE__));            \
    static void RSR_TUT_CAT_(rsr_tut_build_, __LINE__)([[maybe_unused]] ::rsr::ui::tutorial::Tutorial &t)

// An example file written by RUT code: RSR_TUTORIAL_EXAMPLE("remdl/crate/crate.smd", make_crate_smd);
#define RSR_TUTORIAL_EXAMPLE(relative, maker)                                                                          \
    static const int RSR_TUT_CAT_(rsr_tut_example_, __LINE__) = ::rsr::ui::tutorial::detail::register_example(relative, maker)
